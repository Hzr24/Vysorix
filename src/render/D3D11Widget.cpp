#include "D3D11Widget.h"
#include <QResizeEvent>
#include <QShowEvent>
#include <QWheelEvent>

namespace vysorix::render {

D3D11Widget::D3D11Widget(QWidget* parent)
    : QWidget(parent) {
    setAttribute(Qt::WA_NativeWindow, true);
    setAttribute(Qt::WA_PaintOnScreen, true);
    setAttribute(Qt::WA_NoSystemBackground, true);
    setMouseTracking(true);
    setFocusPolicy(Qt::StrongFocus);

    // Diagnostics HUD overlay label
    m_hudLabel = new QLabel(this);
    m_hudLabel->setObjectName(QStringLiteral("hudOverlay"));
    m_hudLabel->setStyleSheet(QStringLiteral(
        "background-color: rgba(11, 14, 20, 0.88); "
        "color: #e2e8f0; "
        "border: 1px solid rgba(99, 102, 241, 0.3); "
        "border-radius: 8px; "
        "padding: 8px 14px; "
        "font-family: 'Segoe UI', Consolas, sans-serif; "
        "font-size: 11px; "
    ));
    m_hudLabel->move(14, 14);
    m_hudLabel->setText(QStringLiteral(
        "<span style='color:#818cf8; font-weight:700;'>⚡ VYSORIX D3D11</span>"
        "<span style='color:#64748b;'> | Waitable V-Sync</span><br/>"
        "<span style='color:#94a3b8;'>Initializing hardware viewport...</span>"
    ));
    m_hudLabel->adjustSize();
    m_hudLabel->setVisible(true);
}

D3D11Widget::~D3D11Widget() {
    m_renderer.cleanup();
}

void D3D11Widget::showEvent(QShowEvent* event) {
    QWidget::showEvent(event);
    if (!m_renderer.isInitialized()) {
        m_renderer.initialize(reinterpret_cast<HWND>(winId()), width(), height());
        // Present the initial clear frame immediately so D3D11 owns the HWND
        // surface before Qt can paint its own background on it.
        m_renderer.render();
    }
}

void D3D11Widget::resizeEvent(QResizeEvent* event) {
    QWidget::resizeEvent(event);
    if (m_renderer.isInitialized()) {
        m_renderer.resize(width(), height());
        // Re-present after resize to keep the surface valid and prevent
        // Qt from drawing its own background into the resized area.
        m_renderer.render();
    }
}

void D3D11Widget::setHudVisible(bool visible) {
    m_hudVisible = visible;
    if (m_hudLabel) {
        m_hudLabel->setVisible(visible);
    }
}

void D3D11Widget::updateDiagnostics(
    double fps,
    uint32_t width,
    uint32_t height,
    double bitrateMbps,
    double latencyMs,
    uint64_t droppedFrames
) {
    if (!m_hudLabel || !m_hudVisible) return;

    QString fpsColor = (fps >= 55.0) ? QStringLiteral("#10b981") : ((fps >= 30.0) ? QStringLiteral("#f59e0b") : QStringLiteral("#ef4444"));
    QString latColor = (latencyMs <= 18.0) ? QStringLiteral("#38bdf8") : ((latencyMs <= 40.0) ? QStringLiteral("#f59e0b") : QStringLiteral("#ef4444"));
    QString dropColor = (droppedFrames == 0) ? QStringLiteral("#64748b") : QStringLiteral("#ef4444");

    QString hudHtml = QStringLiteral(
        "<table style='border-collapse:collapse;'>"
        "<tr><td colspan='2' style='padding-bottom:3px;'>"
        "  <span style='color:#818cf8; font-weight:700; letter-spacing:0.5px;'>⚡ VYSORIX D3D11</span>"
        "  <span style='color:#64748b; font-size:10px;'> (%1)</span>"
        "</td></tr>"
        "<tr>"
        "  <td style='padding-right:12px; color:%2; font-weight:700;'>● %3 FPS</td>"
        "  <td style='color:%4; font-weight:600;'>⚡ %5 ms</td>"
        "</tr>"
        "<tr>"
        "  <td style='padding-right:12px; color:#cbd5e1;'>📶 %6 Mbps</td>"
        "  <td style='color:#94a3b8;'>%7×%8</td>"
        "</tr>"
        "<tr>"
        "  <td style='color:%9; font-size:10px;'>Drops: %10</td>"
        "  <td style='color:#475569; font-size:10px; text-align:right;'>[F3 HUD]</td>"
        "</tr>"
        "</table>"
    ).arg(QLatin1String(m_renderer.presentationMode()))
     .arg(fpsColor)
     .arg(fps, 0, 'f', 1)
     .arg(latColor)
     .arg(latencyMs, 0, 'f', 1)
     .arg(bitrateMbps, 0, 'f', 2)
     .arg(width)
     .arg(height)
     .arg(dropColor)
     .arg(droppedFrames);

    m_hudLabel->setText(hudHtml);
    m_hudLabel->adjustSize();
}

std::pair<int, int> D3D11Widget::mapToDeviceCoordinates(int widgetX, int widgetY) const {
    uint32_t vw = m_renderer.videoWidth();
    uint32_t vh = m_renderer.videoHeight();
    if (vw == 0 || vh == 0 || width() == 0 || height() == 0) {
        return {-1, -1};
    }

    double aspect = static_cast<double>(vw) / static_cast<double>(vh);
    uint32_t drawW = width();
    uint32_t drawH = static_cast<uint32_t>(drawW / aspect);
    if (drawH > static_cast<uint32_t>(height())) {
        drawH = height();
        drawW = static_cast<uint32_t>(drawH * aspect);
    }

    int dstX = (width() > static_cast<int>(drawW)) ? (width() - static_cast<int>(drawW)) / 2 : 0;
    int dstY = (height() > static_cast<int>(drawH)) ? (height() - static_cast<int>(drawH)) / 2 : 0;

    int relX = widgetX - dstX;
    int relY = widgetY - dstY;

    if (relX < 0 || relY < 0 || relX >= static_cast<int>(drawW) || relY >= static_cast<int>(drawH)) {
        return {-1, -1};
    }

    int devX = static_cast<int>((static_cast<double>(relX) / drawW) * vw);
    int devY = static_cast<int>((static_cast<double>(relY) / drawH) * vh);

    return {devX, devY};
}

void D3D11Widget::mousePressEvent(QMouseEvent* event) {
    if (event->button() == Qt::RightButton) {
        // Right-click = Android Back key
        emit inputActionTriggered(4 /* ACTION_BACK */, -1, -1, 0);
        event->accept();
        return;
    }
    auto [dx, dy] = mapToDeviceCoordinates(event->pos().x(), event->pos().y());
    if (dx >= 0 && dy >= 0) {
        emit inputActionTriggered(0 /* ACTION_DOWN */, dx, dy, static_cast<int>(event->button()));
    }
}

void D3D11Widget::mouseReleaseEvent(QMouseEvent* event) {
    if (event->button() == Qt::RightButton) {
        event->accept();
        return; // Back already sent on press
    }
    auto [dx, dy] = mapToDeviceCoordinates(event->pos().x(), event->pos().y());
    if (dx >= 0 && dy >= 0) {
        emit inputActionTriggered(1 /* ACTION_UP */, dx, dy, static_cast<int>(event->button()));
    }
}

void D3D11Widget::mouseMoveEvent(QMouseEvent* event) {
    if (event->buttons() != Qt::NoButton) {
        auto [dx, dy] = mapToDeviceCoordinates(event->pos().x(), event->pos().y());
        if (dx >= 0 && dy >= 0) {
            emit inputActionTriggered(2 /* ACTION_MOVE */, dx, dy, static_cast<int>(event->buttons()));
        }
    }
}

void D3D11Widget::wheelEvent(QWheelEvent* event) {
    const QPoint angleDelta = event->angleDelta();
    if (angleDelta.isNull()) return;
    auto [dx, dy] = mapToDeviceCoordinates(
        static_cast<int>(event->position().x()),
        static_cast<int>(event->position().y())
    );
    if (dx >= 0 && dy >= 0) {
        // Encode scroll as ACTION_MOVE with button = wheel delta (notches * 120)
        const int delta = angleDelta.y();
        emit inputActionTriggered(3 /* ACTION_SCROLL */, dx, dy, delta);
    }
    event->accept();
}

void D3D11Widget::keyPressEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_F3) {
        setHudVisible(!m_hudVisible);
        event->accept();
        return;
    }
    emit keyEventTriggered(0 /* press */, event->key(), event->nativeScanCode());
    event->accept();
}

void D3D11Widget::keyReleaseEvent(QKeyEvent* event) {
    if (event->key() == Qt::Key_F3) {
        event->accept();
        return;
    }
    emit keyEventTriggered(1 /* release */, event->key(), event->nativeScanCode());
    event->accept();
}

} // namespace vysorix::render
