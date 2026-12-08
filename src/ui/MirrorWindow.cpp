#include "MirrorWindow.h"
#include <QBoxLayout>
#include <QClipboard>
#include <QCloseEvent>
#include <QDateTime>
#include <QDir>
#include <QFrame>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QMenu>
#include <QPushButton>
#include <QResizeEvent>
#include <QScreen>
#include <QSettings>
#include <QStandardPaths>
#include <QStatusBar>
#include <QStyle>
#include <QWindow>
#include <chrono>
#include <cstring>
#include <iostream>
#include <thread>

namespace vysorix::ui {

MirrorWindow::MirrorWindow(
    std::shared_ptr<adb::AdbClient> adbClient,
    std::string serial,
    std::string deviceName,
    std::string targetIp,
    QWidget* parent
)
    : QMainWindow(parent)
    , m_adbClient(std::move(adbClient))
    , m_serial(std::move(serial))
    , m_deviceName(std::move(deviceName))
    , m_targetIp(std::move(targetIp)) {
    // Restore user's previously chosen bitrate (default 16 Mbps on first run)
    QSettings settings(QStringLiteral("Vysorix"), QStringLiteral("Vysorix"));
    m_activeBitrateBps = static_cast<uint32_t>(
        settings.value(QStringLiteral("streaming/bitrate"), 16'000'000).toUInt()
    );
    setupUi();
}

MirrorWindow::~MirrorWindow() {
    stopStreaming();
}

void MirrorWindow::setupUi() {
    setWindowTitle(QStringLiteral("Vysorix Mirror — %1 (%2)").arg(
        QString::fromStdString(m_deviceName),
        QString::fromStdString(m_serial)
    ));

    resize(464, 840);
    setStyleSheet(QStringLiteral(
        "QMainWindow { background-color: #0b0e14; }"
        "QStatusBar { "
        "   background-color: #0e121b; "
        "   color: #94a3b8; "
        "   font-size: 11px; "
        "   border-top: 1px solid #1e2536; "
        "   padding: 2px 8px; "
        "}"
    ));

    auto* centralWidget = new QWidget(this);
    auto* rootLayout = new QHBoxLayout(centralWidget);
    rootLayout->setContentsMargins(0, 0, 0, 0);
    rootLayout->setSpacing(0);

    // Viewport container
    auto* viewportContainer = new QWidget(centralWidget);
    auto* viewportLayout = new QVBoxLayout(viewportContainer);
    viewportLayout->setContentsMargins(0, 0, 0, 0);
    viewportLayout->setSpacing(0);

    m_d3dWidget = new render::D3D11Widget(viewportContainer);
    viewportLayout->addWidget(m_d3dWidget);

    rootLayout->addWidget(viewportContainer, 1);

    // Side control toolbar
    setupToolbar(rootLayout);

    setCentralWidget(centralWidget);

    m_diagnosticsTimer = new QTimer(this);
    m_diagnosticsTimer->setInterval(250); // 4 Hz update rate
    connect(m_diagnosticsTimer, &QTimer::timeout, this, &MirrorWindow::onDiagnosticsTimer);

    // 60Hz render heartbeat: drives D3D11 Present at the monitor's native rate.
    // Because D3D11Renderer::render() now uses Present(0,DO_NOT_WAIT) when no new
    // frame was uploaded, this timer never blocks the Qt event loop — it simply
    // triggers a VSync-aligned composite when a new decoded frame is waiting.
    m_renderTimer = new QTimer(this);
    m_renderTimer->setTimerType(Qt::PreciseTimer); // Use high-resolution OS timer
    m_renderTimer->setInterval(16); // ~60Hz (16ms); Present(1,0) inside render() self-paces
    connect(m_renderTimer, &QTimer::timeout, this, &MirrorWindow::onRenderHeartbeat);

    // "Connecting..." overlay inside viewportContainer
    m_connectingLabel = new QLabel(viewportContainer);
    m_connectingLabel->setAlignment(Qt::AlignCenter);
    m_connectingLabel->setStyleSheet(QStringLiteral(
        "background-color: rgba(11, 14, 20, 0.94); "
        "color: #e2e8f0; "
        "font-family: 'Segoe UI', -apple-system, sans-serif; "
        "padding: 24px; "
    ));
    m_connectingLabel->setText(QStringLiteral(
        "<div style='text-align:center;'>"
        "  <div style='font-size:28px; color:#818cf8; margin-bottom:8px;'>⚡</div>"
        "  <div style='font-size:16px; font-weight:700; color:#f1f5f9; margin-bottom:6px;'>Connecting to Device...</div>"
        "  <div style='font-size:12px; color:#94a3b8; margin-bottom:12px;'>Establishing ultra-low latency Direct3D 11 stream</div>"
        "  <div style='font-size:11px; color:#64748b; background-color:#161b26; border:1px solid #262f40; border-radius:6px; padding:8px 12px; display:inline-block;'>"
        "    Keep the Vysorix app active on your phone screen."
        "  </div>"
        "</div>"
    ));
    m_connectingLabel->setGeometry(0, 0, 420, 840);
    m_connectingLabel->raise();
    m_connectingLabel->setVisible(true);
}

void MirrorWindow::startStreaming() {
    // 1. Start Decoder Thread
    m_decoder = std::make_unique<decoder::VideoDecoder>(this);
    connect(m_decoder.get(), &decoder::VideoDecoder::frameReady,
            this, &MirrorWindow::onFrameReady, Qt::QueuedConnection);
    connect(m_decoder.get(), &decoder::VideoDecoder::resolutionChanged,
            this, &MirrorWindow::onResolutionChanged, Qt::QueuedConnection);
    // When the decoder detects queue buildup (stream faster than decode), send a
    // RequestKeyFrame packet to the phone so it emits a fresh IDR immediately.
    // The connection is Qt::QueuedConnection so it safely crosses the decoder thread
    // boundary and executes sendKeyFrameRequest() on the Qt main thread.
    connect(m_decoder.get(), &decoder::VideoDecoder::requestRemoteKeyFrame,
            this, &MirrorWindow::sendKeyFrameRequest, Qt::QueuedConnection);
    m_decoder->start();

    // 2. Start Audio Player
    m_audioPlayer = std::make_unique<audio::AudioPlayer>(this);
    m_audioPlayer->configure(48000, 2, 16); // defaults; overridden by AudioConfig packet
    m_audioPlayer->start();

    // 3. Start Input Shell Session
    m_inputSession = std::make_unique<input::InputShellSession>(
        m_adbClient->adbPath(), m_serial
    );

    // Query physical display resolution to enable accurate touch coordinate scaling.
    // `adb shell wm size` returns: "Physical size: WxH"
    if (m_adbClient) {
        auto wmSize = m_adbClient->runShellCommand(m_serial, "wm size");
        if (wmSize.has_value()) {
            // Parse "Physical size: 1220x2712" (may be preceded by "Override size:" line)
            const std::string& out = wmSize.value();
            auto physPos = out.find("Physical size:");
            if (physPos != std::string::npos) {
                int dw = 0, dh = 0;
                if (std::sscanf(out.c_str() + physPos, "Physical size: %dx%d", &dw, &dh) == 2 &&
                    dw > 0 && dh > 0) {
                    m_inputSession->setDisplayResolution(dw, dh);
                    std::cout << "[MirrorWindow] Display resolution: " << dw << "x" << dh << "\n";
                }
            }
        }
    }

    // 4. Connect input widget signals
    connect(m_d3dWidget, &render::D3D11Widget::inputActionTriggered,
            this, &MirrorWindow::onInputAction);
    connect(m_d3dWidget, &render::D3D11Widget::keyEventTriggered,
            this, &MirrorWindow::onKeyEventTriggered);

    // 5. Start Transport Thread
    m_transport = std::make_unique<transport::AdbTransport>(
        m_adbClient,
        m_serial,
        transport::AdbTransport::DEFAULT_DEVICE_PORT,
        m_targetIp,   // direct LAN IP if available; empty falls back to ADB tunnel
        this
    );
    connect(m_transport.get(), &transport::AdbTransport::connected,
            this, &MirrorWindow::onTransportConnected);
    connect(m_transport.get(), &transport::AdbTransport::disconnected,
            this, &MirrorWindow::onTransportDisconnected);
    connect(m_transport.get(), &transport::AdbTransport::dataReceived,
            this, &MirrorWindow::onDataReceived);
    connect(m_transport.get(), &transport::AdbTransport::connectionTypeChanged,
            this, &MirrorWindow::onConnectionTypeChanged);

    m_transport->start();
    m_diagnosticsTimer->start();
    m_renderTimer->start();
}


void MirrorWindow::stopStreaming() {
    if (m_renderTimer) {
        m_renderTimer->stop();
    }
    if (m_diagnosticsTimer) {
        m_diagnosticsTimer->stop();
    }
    if (m_transport) {
        m_transport->stop();
        m_transport->wait();
        m_transport.reset();
    }
    if (m_decoder) {
        m_decoder->stop();
        m_decoder->wait();
        m_decoder.reset();
    }
    if (m_audioPlayer) {
        m_audioPlayer->stop();
        m_audioPlayer->wait();
        m_audioPlayer.reset();
    }
    m_inputSession.reset();
    m_parser.reset();
}

void MirrorWindow::closeEvent(QCloseEvent* event) {
    stopStreaming();
    event->accept();
}

void MirrorWindow::onTransportConnected() {
    const bool lan = m_transport && m_transport->isDirectLan();
    const QString pathStr = lan
        ? QStringLiteral("📶 Direct Wi-Fi LAN")
        : QStringLiteral("🔌 ADB Tunnel");
    statusBar()->showMessage(
        QStringLiteral("Connected to %1 via %2")
            .arg(QString::fromStdString(m_serial), pathStr),
        4000
    );
    if (m_connectingLabel) {
        m_connectingLabel->setVisible(false);
    }
    // Re-send the user's saved bitrate preference every time a transport connects.
    // This ensures Android always uses the right bitrate, even after a reconnect.
    sendSetBitratePacket(m_activeBitrateBps);
    emit transportConnectedChanged(true);
}

void MirrorWindow::onTransportDisconnected() {
    statusBar()->showMessage(QStringLiteral("Device disconnected: Reconnecting..."), 3000);
    if (m_connectingLabel) {
        m_connectingLabel->setText(QStringLiteral(
            "Connection lost — reconnecting...\n\n"
            "Keep the Vysorix app open on your device."
        ));
        m_connectingLabel->setVisible(true);
    }
    emit transportConnectedChanged(false);
}

void MirrorWindow::onConnectionTypeChanged(bool isDirectLan) {
    const QString pathStr = isDirectLan
        ? QStringLiteral("📶 Direct Wi-Fi LAN")
        : QStringLiteral("🔌 ADB Tunnel");
    setWindowTitle(QStringLiteral("Vysorix Mirror — %1 [%2]")
        .arg(QString::fromStdString(m_deviceName), pathStr));
}

void MirrorWindow::onDataReceived(const QByteArray& chunk) {
    auto nowNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()
    ).count();

    m_parser.feedData(
        reinterpret_cast<const uint8_t*>(chunk.constData()),
        static_cast<size_t>(chunk.size()),
        [this, transportNs = static_cast<uint64_t>(nowNs)](protocol::Packet&& packet) {
            if (packet.isAudioConfig()) {
                // Parse AudioConfigPayload and reconfigure the player
                if (packet.payload.size() >= sizeof(protocol::AudioConfigPayload)) {
                    protocol::AudioConfigPayload cfg;
                    std::memcpy(&cfg, packet.payload.data(), sizeof(cfg));
                    if (m_audioPlayer) {
                        m_audioPlayer->configure(cfg.sampleRate, cfg.channels, cfg.bitsPerSample);
                    }
                }
            } else if (packet.isAudioFrame()) {
                if (m_audioPlayer && !packet.payload.empty()) {
                    m_audioPlayer->enqueueAudio(packet.payload.data(), packet.payload.size());
                }
            } else if (m_decoder) {
                m_decoder->enqueuePacket(std::move(packet), transportNs);
            }
        }
    );
}

void MirrorWindow::onFrameReady(const vysorix::decoder::DecodedVideoFrame& frame) {
    if (!m_d3dWidget || frame.width == 0 || frame.height == 0 || frame.data.empty()) return;

    // Upload frame data to GPU texture. Do NOT call render() here — the 60Hz
    // render heartbeat timer (onRenderHeartbeat) drives all D3D11 Present calls
    // so the Qt GUI thread is never stalled by VSync waiting.
    if (frame.format == vysorix::decoder::PixelFormat::NV12) {
        m_d3dWidget->renderer().updateFrameNV12(frame.data.data(), frame.width, frame.height);
    } else {
        m_d3dWidget->renderer().updateFrameRGBA(frame.data.data(), frame.width, frame.height);
    }

    auto renderNs = std::chrono::duration_cast<std::chrono::nanoseconds>(
        std::chrono::steady_clock::now().time_since_epoch()
    ).count();

    m_latencyTracker.recordFrame(
        frame.encoderTimestampNs,
        frame.transportTimestampNs,
        frame.decodeTimestampNs,
        static_cast<uint64_t>(renderNs),
        frame.packetBytes > 0 ? frame.packetBytes : frame.data.size() * 2 / 3
    );
}

void MirrorWindow::onRenderHeartbeat() {
    // Called every ~16ms by the render heartbeat timer.
    // Drives D3D11 Present at 60Hz independently of the decoder's frame rate.
    // D3D11Renderer::render() uses Present(1,0) when a new frame was uploaded
    // (waitable VSync, tear-free), or Present(0,DO_NOT_WAIT) when no new data.
    if (m_d3dWidget && m_d3dWidget->renderer().isInitialized()) {
        m_d3dWidget->renderer().render();
    }
}

void MirrorWindow::sendKeyFrameRequest() {
    // Send a RequestKeyFrame control packet back to the Android device.
    // Triggered by VideoDecoder when it detects queue buildup (incoming stream
    // is faster than the MFT decoder thread can process). The phone's encoder
    // will emit a fresh IDR keyframe on the next frame boundary, allowing the
    // decoder to resync without waiting for the 1-second iFrame interval.
    if (!m_transport || !m_transport->isConnected()) return;

    auto pkt = protocol::makeRequestKeyFramePacket();

    // Serialize: 36-byte header followed by 16-byte ControlPayload
    const size_t totalSize = sizeof(protocol::PacketHeader) + pkt.payload.size();
    QByteArray bytes(static_cast<int>(totalSize), Qt::Uninitialized);
    std::memcpy(bytes.data(), &pkt.header, sizeof(protocol::PacketHeader));
    if (!pkt.payload.empty()) {
        std::memcpy(bytes.data() + sizeof(protocol::PacketHeader),
                    pkt.payload.data(), pkt.payload.size());
    }

    if (m_transport->sendBytes(bytes)) {
        std::cout << "[MirrorWindow] RequestKeyFrame sent to device\n";
    } else {
        std::cout << "[MirrorWindow] RequestKeyFrame send failed (transport busy or disconnected)\n";
    }
}

void MirrorWindow::onResolutionChanged(uint32_t width, uint32_t height) {
    if (width == 0 || height == 0) return;

    // Only resize the window if this is a genuine dimension change (not a reconnect
    // with the same config). Avoids snapping the user's resized window back.
    if (m_lastVideoWidth == width && m_lastVideoHeight == height) return;

    m_lastVideoWidth  = width;
    m_lastVideoHeight = height;

    // Keep InputShellSession informed so it can scale touch coordinates correctly
    if (m_inputSession) {
        m_inputSession->setVideoResolution(static_cast<int>(width), static_cast<int>(height));
    }

    // If maximized or full screen, don't resize the window; D3D11Renderer adjusts viewport automatically
    if (isMaximized() || isFullScreen()) return;

    double aspect = static_cast<double>(width) / static_cast<double>(height);

    // Fit the video within 85% of the available screen area, preserving aspect ratio.
    // We compute the target size two ways (constrained by width, constrained by height)
    // and pick whichever is smaller so neither dimension overflows the screen.
    int maxW = 1280, maxH = 800; // fallback if screen query fails
    QScreen* screen = QGuiApplication::primaryScreen();
    if (screen) {
        QRect avail = screen->availableGeometry();
        maxW = static_cast<int>(avail.width()  * 0.85);
        maxH = static_cast<int>(avail.height() * 0.85);
    }

    // Try fitting by width, then check if height overflows
    int targetW = maxW;
    int targetH = static_cast<int>(targetW / aspect);
    if (targetH > maxH) {
        // Height is the binding constraint — fit by height instead
        targetH = maxH;
        targetW = static_cast<int>(targetH * aspect);
    }

    // Enforce a sensible minimum window size
    targetW = std::max(targetW, 240);
    targetH = std::max(targetH, 180);

    int tbW = (m_toolBar && m_toolBar->isVisible()) ? m_toolBar->width() : 0;
    resize(targetW + tbW, targetH);
}

void MirrorWindow::resizeEvent(QResizeEvent* event) {
    QMainWindow::resizeEvent(event);
    if (m_connectingLabel && m_d3dWidget) {
        m_connectingLabel->setGeometry(m_d3dWidget->geometry());
    }
}

void MirrorWindow::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_F11) {
        onToggleFullscreen();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F3) {
        onToggleHud();
        event->accept();
        return;
    }
    if (event->key() == Qt::Key_F4 || ((event->modifiers() & Qt::ControlModifier) && event->key() == Qt::Key_T)) {
        onToggleAlwaysOnTop();
        event->accept();
        return;
    }
    if (event->modifiers() & Qt::ControlModifier) {
        if (event->key() == Qt::Key_S) {
            onScreenshotClicked();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_P) {
            onPowerClicked();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Up) {
            onVolumeUpClicked();
            event->accept();
            return;
        }
        if (event->key() == Qt::Key_Down) {
            onVolumeDownClicked();
            event->accept();
            return;
        }
    }
    QMainWindow::keyPressEvent(event);
}

void MirrorWindow::setupToolbar(QBoxLayout* parentLayout) {
    m_toolBar = new QWidget(this);
    m_toolBar->setObjectName(QStringLiteral("mirrorToolBar"));
    m_toolBar->setFixedWidth(44);
    m_toolBar->setStyleSheet(QStringLiteral(
        "#mirrorToolBar { "
        "   background-color: #0d1117; "
        "   border-left: 1px solid #1e2536; "
        "} "
        "QPushButton { "
        "   background-color: transparent; "
        "   color: #94a3b8; "
        "   border: 1px solid transparent; "
        "   border-radius: 6px; "
        "   padding: 4px; "
        "   font-size: 13px; "
        "   min-height: 28px; "
        "   max-height: 28px; "
        "   min-width: 28px; "
        "   max-width: 28px; "
        "} "
        "QPushButton:hover { "
        "   background-color: #1e2536; "
        "   color: #f1f5f9; "
        "   border-color: #334155; "
        "} "
        "QPushButton:pressed { "
        "   background-color: #312e81; "
        "   color: #c7d2fe; "
        "} "
        "QPushButton[active=\"true\"] { "
        "   background-color: rgba(99, 102, 241, 0.2); "
        "   color: #818cf8; "
        "   border: 1px solid rgba(99, 102, 241, 0.4); "
        "} "
        "#toolSep { "
        "   background-color: #1e2536; "
        "   max-height: 1px; "
        "   min-height: 1px; "
        "   margin: 4px 4px; "
        "}"
    ));

    auto* tbLayout = new QVBoxLayout(m_toolBar);
    tbLayout->setContentsMargins(4, 8, 4, 8);
    tbLayout->setSpacing(4);
    tbLayout->setAlignment(Qt::AlignTop | Qt::AlignHCenter);

    auto addBtn = [this, tbLayout](const QString& icon, const QString& tooltip, auto slot) -> QPushButton* {
        auto* btn = new QPushButton(icon, m_toolBar);
        btn->setToolTip(tooltip);
        connect(btn, &QPushButton::clicked, this, slot);
        tbLayout->addWidget(btn);
        return btn;
    };

    auto addSep = [this, tbLayout]() {
        auto* sep = new QFrame(m_toolBar);
        sep->setObjectName(QStringLiteral("toolSep"));
        tbLayout->addWidget(sep);
    };

    // Navigation buttons
    addBtn(QStringLiteral("◀"), QStringLiteral("Back (Esc / Right-Click)"), &MirrorWindow::onBackClicked);
    addBtn(QStringLiteral("⌂"), QStringLiteral("Home (Home Key)"), &MirrorWindow::onHomeClicked);
    addBtn(QStringLiteral("▢"), QStringLiteral("App Switcher / Recents (Meta/Win Key)"), &MirrorWindow::onRecentsClicked);

    addSep();

    // Hardware buttons
    addBtn(QStringLiteral("⏻"), QStringLiteral("Power / Screen Off (Ctrl+P)"), &MirrorWindow::onPowerClicked);
    addBtn(QStringLiteral("🔊"), QStringLiteral("Volume Up (Ctrl+Up)"), &MirrorWindow::onVolumeUpClicked);
    addBtn(QStringLiteral("🔉"), QStringLiteral("Volume Down (Ctrl+Down)"), &MirrorWindow::onVolumeDownClicked);

    addSep();

    // Tools & Utilities
    addBtn(QStringLiteral("📸"), QStringLiteral("Screenshot (Ctrl+S — copies to clipboard & saves to Pictures)"), &MirrorWindow::onScreenshotClicked);
    addBtn(QStringLiteral("🔄"), QStringLiteral("Rotate Screen"), &MirrorWindow::onRotateClicked);
    m_pinButton = addBtn(QStringLiteral("📌"), QStringLiteral("Always on Top (F4 / Ctrl+T)"), &MirrorWindow::onToggleAlwaysOnTop);
    m_hudButton = addBtn(QStringLiteral("📊"), QStringLiteral("Toggle HUD Stats (F3)"), &MirrorWindow::onToggleHud);
    m_hudButton->setProperty("active", true);

    addSep();

    // Bitrate selector — quick-toggle popup menu for live encoder bitrate adjustment
    {
        const int curMbps = static_cast<int>(m_activeBitrateBps / 1'000'000);
        m_bitrateButton = new QPushButton(
            QString::number(curMbps) + QStringLiteral("M"), m_toolBar
        );
        m_bitrateButton->setToolTip(QStringLiteral("Streaming Bitrate (live — takes effect instantly on device)"));
        m_bitrateButton->setStyleSheet(QStringLiteral(
            "font-size: 9px; font-weight: 700; letter-spacing: -0.5px;"
        ));
        auto* bitrateMenu = new QMenu(m_bitrateButton);
        bitrateMenu->setStyleSheet(QStringLiteral(
            "QMenu { background-color: #0d1117; color: #e2e8f0; border: 1px solid #334155; "
            "        border-radius: 6px; padding: 4px; font-size: 12px; } "
            "QMenu::item { padding: 6px 16px 6px 12px; border-radius: 4px; } "
            "QMenu::item:selected { background-color: #1e3a5f; color: #93c5fd; } "
            "QMenu::item:checked { color: #818cf8; font-weight: 700; } "
            "QMenu::separator { height: 1px; background: #1e2536; margin: 3px 8px; }"
        ));
        struct Preset { const char* label; uint32_t bps; };
        static constexpr Preset kPresets[] = {
            { "8 Mbps  — Low Bandwidth",    8'000'000  },
            { "12 Mbps — Standard",         12'000'000 },
            { "16 Mbps — High Quality ★",   16'000'000 },
            { "20 Mbps — Ultra Quality",    20'000'000 },
            { "28 Mbps — Extreme",          28'000'000 },
        };
        for (const auto& p : kPresets) {
            auto* act = bitrateMenu->addAction(QLatin1String(p.label));
            act->setCheckable(true);
            act->setChecked(m_activeBitrateBps == p.bps);
            const uint32_t bps = p.bps;
            connect(act, &QAction::triggered, this, [this, bps, bitrateMenu]() {
                // Update checkmarks
                for (auto* a : bitrateMenu->actions()) a->setChecked(false);
                qobject_cast<QAction*>(sender())->setChecked(true);
                onBitratePresetSelected(bps);
            });
        }
        connect(m_bitrateButton, &QPushButton::clicked, this, [this]() {
            if (m_bitrateButton) {
                m_bitrateButton->setMenu(nullptr); // reset so popup shows fresh
            }
        });
        m_bitrateButton->setMenu(bitrateMenu);
        tbLayout->addWidget(m_bitrateButton);
    }

    addSep();

    addBtn(QStringLiteral("\u26f6"), QStringLiteral("Fullscreen (F11)"), &MirrorWindow::onToggleFullscreen);

    tbLayout->addStretch();

    parentLayout->addWidget(m_toolBar);
}

void MirrorWindow::sendSetBitratePacket(uint32_t bitrateBps) {
    if (!m_transport || !m_transport->isConnected()) return;
    auto pkt = protocol::makeSetBitratePacket(bitrateBps);
    const size_t totalSize = sizeof(protocol::PacketHeader) + pkt.payload.size();
    QByteArray bytes(static_cast<int>(totalSize), Qt::Uninitialized);
    std::memcpy(bytes.data(), &pkt.header, sizeof(protocol::PacketHeader));
    if (!pkt.payload.empty()) {
        std::memcpy(bytes.data() + sizeof(protocol::PacketHeader),
                    pkt.payload.data(), pkt.payload.size());
    }
    m_transport->sendBytes(bytes);
}

void MirrorWindow::onBitratePresetSelected(uint32_t bitrateBps) {
    m_activeBitrateBps = bitrateBps;
    // Persist the user's choice
    QSettings settings(QStringLiteral("Vysorix"), QStringLiteral("Vysorix"));
    settings.setValue(QStringLiteral("streaming/bitrate"), bitrateBps);
    // Update the toolbar button label
    if (m_bitrateButton) {
        const double mbps = bitrateBps / 1'000'000.0;
        m_bitrateButton->setText(
            QString::number(static_cast<int>(mbps)) + QStringLiteral("M")
        );
    }
    sendSetBitratePacket(bitrateBps);
    statusBar()->showMessage(
        QStringLiteral("📶 Bitrate set to %1 Mbps — applied on device")
            .arg(bitrateBps / 1'000'000.0, 0, 'f', 0),
        3000
    );
}

void MirrorWindow::onBackClicked() {
    if (m_inputSession) m_inputSession->sendBackKey();
}

void MirrorWindow::onHomeClicked() {
    if (m_inputSession) m_inputSession->sendHomeKey();
}

void MirrorWindow::onRecentsClicked() {
    if (m_inputSession) m_inputSession->sendAppSwitchKey();
}

void MirrorWindow::onPowerClicked() {
    if (m_inputSession) m_inputSession->sendPowerKey();
}

void MirrorWindow::onVolumeUpClicked() {
    if (m_inputSession) m_inputSession->sendVolumeUp();
}

void MirrorWindow::onVolumeDownClicked() {
    if (m_inputSession) m_inputSession->sendVolumeDown();
}

void MirrorWindow::onScreenshotClicked() {
    if (!m_d3dWidget) return;

    QPixmap pixmap;
    QScreen* screen = windowHandle() ? windowHandle()->screen() : QGuiApplication::primaryScreen();
    if (screen) {
        pixmap = screen->grabWindow(m_d3dWidget->winId());
    }
    if (pixmap.isNull()) {
        pixmap = m_d3dWidget->grab();
    }

    if (!pixmap.isNull()) {
        QGuiApplication::clipboard()->setPixmap(pixmap);

        QString picturesPath = QStandardPaths::writableLocation(QStandardPaths::PicturesLocation);
        QDir dir(picturesPath);
        dir.mkpath(QStringLiteral("Vysorix"));

        QString timestamp = QDateTime::currentDateTime().toString(QStringLiteral("yyyyMMdd_hhmmss"));
        QString filePath = dir.filePath(QStringLiteral("Vysorix/Screenshot_%1.png").arg(timestamp));
        pixmap.save(filePath, "PNG");

        statusBar()->showMessage(QStringLiteral("📸 Screenshot copied to clipboard and saved to Pictures/Vysorix"), 4000);
    }
}

void MirrorWindow::onRotateClicked() {
    if (!m_adbClient) return;
    std::thread([this, serial = m_serial]() {
        auto out = m_adbClient->runShellCommand(serial, "settings get system user_rotation");
        int currentRot = 0;
        if (out.has_value()) {
            currentRot = std::atoi(out.value().c_str());
        }
        int nextRot = (currentRot == 0) ? 1 : 0;
        (void)m_adbClient->runShellCommand(serial, "settings put system accelerometer_rotation 0");
        (void)m_adbClient->runShellCommand(serial, "settings put system user_rotation " + std::to_string(nextRot));
    }).detach();
    statusBar()->showMessage(QStringLiteral("Toggled screen orientation"), 2000);
}

void MirrorWindow::onToggleAlwaysOnTop() {
    m_alwaysOnTop = !m_alwaysOnTop;
    setWindowFlag(Qt::WindowStaysOnTopHint, m_alwaysOnTop);
    show();
    if (m_pinButton) {
        m_pinButton->setProperty("active", m_alwaysOnTop);
        m_pinButton->style()->unpolish(m_pinButton);
        m_pinButton->style()->polish(m_pinButton);
    }
    statusBar()->showMessage(m_alwaysOnTop ? QStringLiteral("📌 Always on Top: ON") : QStringLiteral("Always on Top: OFF"), 2500);
}

void MirrorWindow::onToggleFullscreen() {
    if (isFullScreen()) {
        showNormal();
        if (m_toolBar) m_toolBar->setVisible(true);
        statusBar()->setVisible(true);
    } else {
        showFullScreen();
        statusBar()->setVisible(false);
    }
}

void MirrorWindow::onToggleHud() {
    if (m_d3dWidget) {
        bool hud = !m_d3dWidget->isHudVisible();
        m_d3dWidget->setHudVisible(hud);
        if (m_hudButton) {
            m_hudButton->setProperty("active", hud);
            m_hudButton->style()->unpolish(m_hudButton);
            m_hudButton->style()->polish(m_hudButton);
        }
    }
}

void MirrorWindow::onInputAction(int action, int deviceX, int deviceY, int button) {
    if (!m_inputSession) return;

    if (action == 4 /* BACK from right-click */) {
        m_inputSession->sendBackKey();
        return;
    }

    if (deviceX < 0 || deviceY < 0) return;

    if (action == 0 /* DOWN */) {
        m_inputSession->sendTouchDown(deviceX, deviceY);
    } else if (action == 1 /* UP */) {
        m_inputSession->sendTouchUp(deviceX, deviceY);
    } else if (action == 2 /* MOVE */) {
        m_inputSession->sendTouchMove(deviceX, deviceY);
    } else if (action == 3 /* SCROLL */) {
        // button field encodes wheel delta (positive = down)
        m_inputSession->sendScroll(deviceX, deviceY, button / 120);
    }
    static_cast<void>(button);
}

void MirrorWindow::onKeyEventTriggered(int action, int qtKey, int /*nativeScanCode*/) {
    if (!m_inputSession) return;
    // Only forward key-press events (action == 0); Android `input keyevent` already
    // sends both DOWN and UP internally, so we skip the release to avoid double-fire.
    if (action == 0) {
        m_inputSession->sendKeyEvent(qtKey);
    }
}

void MirrorWindow::onDiagnosticsTimer() {
    double fps = m_latencyTracker.currentFps();
    double bitrate = m_latencyTracker.currentBitrateMbps();
    auto latency = m_latencyTracker.currentLatency();
    uint64_t drops = (m_decoder ? m_decoder->totalFramesDropped() : 0) + m_latencyTracker.totalFramesDropped();

    uint32_t w = m_d3dWidget ? m_d3dWidget->renderer().videoWidth() : 0;
    uint32_t h = m_d3dWidget ? m_d3dWidget->renderer().videoHeight() : 0;

    m_d3dWidget->updateDiagnostics(
        fps,
        w,
        h,
        bitrate,
        latency.totalMs,
        drops
    );
}

} // namespace vysorix::ui
