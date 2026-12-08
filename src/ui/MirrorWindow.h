#pragma once

#include "audio/AudioPlayer.h"
#include "decoder/VideoDecoder.h"
#include "input/InputShellSession.h"
#include "perf/LatencyTracker.h"
#include "protocol/PacketParser.h"
#include "protocol/Protocol.h"
#include "render/D3D11Widget.h"
#include "transport/AdbTransport.h"
#include <QMainWindow>
#include <QPushButton>
#include <QBoxLayout>
#include <QMenu>
#include <QSettings>
#include <QTimer>
#include <memory>
#include <string>

namespace vysorix::ui {

class MirrorWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MirrorWindow(
        std::shared_ptr<adb::AdbClient> adbClient,
        std::string serial,
        std::string deviceName,
        std::string targetIp = {},  // optional: direct Wi-Fi LAN IP (bypasses ADB proxy)
        QWidget* parent = nullptr
    );
    ~MirrorWindow() override;

    // Starts mirroring pipeline
    void startStreaming();

    // Stops mirroring pipeline
    void stopStreaming();

signals:
    void transportConnectedChanged(bool connected);

protected:
    void closeEvent(QCloseEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;

private slots:
    void onTransportConnected();
    void onTransportDisconnected();
    void onConnectionTypeChanged(bool isDirectLan);
    void onDataReceived(const QByteArray& chunk);
    void onFrameReady(const vysorix::decoder::DecodedVideoFrame& frame);
    void onResolutionChanged(uint32_t width, uint32_t height);
    void onInputAction(int action, int deviceX, int deviceY, int button);
    void onKeyEventTriggered(int action, int qtKey, int nativeScanCode);
    void onDiagnosticsTimer();
    void onRenderHeartbeat();
    // Sends a RequestKeyFrame control packet to the Android device
    void sendKeyFrameRequest();

    // Quick-action phone controls
    void onBackClicked();
    void onHomeClicked();
    void onRecentsClicked();
    void onPowerClicked();
    void onVolumeUpClicked();
    void onVolumeDownClicked();
    void onScreenshotClicked();
    void onRotateClicked();
    void onToggleAlwaysOnTop();
    void onToggleFullscreen();
    void onToggleHud();
    // Sends a SetBitrate control packet to the Android device at the given bps.
    // Persists the selection in QSettings and updates the toolbar button label.
    void onBitratePresetSelected(uint32_t bitrateBps);

private:
    std::shared_ptr<adb::AdbClient> m_adbClient;
    std::string m_serial;
    std::string m_deviceName;
    std::string m_targetIp;  // optional direct LAN IP; empty = ADB tunnel only

    std::unique_ptr<transport::AdbTransport> m_transport;
    protocol::PacketParser m_parser;
    std::unique_ptr<decoder::VideoDecoder> m_decoder;
    std::unique_ptr<audio::AudioPlayer>    m_audioPlayer;
    std::unique_ptr<input::InputShellSession> m_inputSession;
    perf::LatencyTracker m_latencyTracker;

    render::D3D11Widget* m_d3dWidget{nullptr};
    QWidget* m_toolBar{nullptr};
    QPushButton* m_pinButton{nullptr};
    QPushButton* m_hudButton{nullptr};
    QPushButton* m_bitrateButton{nullptr};
    QTimer* m_diagnosticsTimer{nullptr};
    // 60Hz heartbeat that drives D3D11 Present independently of frame delivery rate.
    // This ensures the display refreshes at the monitor's native rate even when the
    // stream runs at 144fps (extra frames are silently discarded at the texture level).
    QTimer* m_renderTimer{nullptr};
    QLabel* m_connectingLabel{nullptr};

    bool m_alwaysOnTop{false};
    uint32_t m_lastVideoWidth{0};
    uint32_t m_lastVideoHeight{0};
    // Active streaming bitrate. Loaded from QSettings on construction, sent to
    // Android on every transport connect, and updated by the bitrate toolbar menu.
    uint32_t m_activeBitrateBps{16'000'000};

    void setupUi();
    void setupToolbar(QBoxLayout* parentLayout);
    // Serialises makeSetBitratePacket and fires it over the active transport.
    void sendSetBitratePacket(uint32_t bitrateBps);
};

} // namespace vysorix::ui
