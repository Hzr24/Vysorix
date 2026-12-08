#pragma once

#include "D3D11Renderer.h"
#include <QWidget>
#include <QLabel>
#include <QMouseEvent>
#include <QKeyEvent>
#include <memory>
#include <atomic>

namespace vysorix::render {

class D3D11Widget : public QWidget {
    Q_OBJECT

public:
    explicit D3D11Widget(QWidget* parent = nullptr);
    ~D3D11Widget() override;

    D3D11Renderer& renderer() noexcept {
        return m_renderer;
    }

    // Updates diagnostic stats overlay
    void updateDiagnostics(
        double fps,
        uint32_t width,
        uint32_t height,
        double bitrateMbps,
        double latencyMs,
        uint64_t droppedFrames
    );

    void setHudVisible(bool visible);
    [[nodiscard]] bool isHudVisible() const noexcept {
        return m_hudVisible;
    }

signals:
    // Touch input forwarding: action (0=DOWN, 1=UP, 2=MOVE), device coords, button mask
    void inputActionTriggered(int action, int deviceX, int deviceY, int button);
    // Keyboard forwarding: action (0=press, 1=release), Qt key code, native scan code
    void keyEventTriggered(int action, int qtKey, int nativeScanCode);

protected:
    void showEvent(QShowEvent* event) override;
    void resizeEvent(QResizeEvent* event) override;
    QPaintEngine* paintEngine() const override {
        // Direct3D 11 handles all rendering directly on the native HWND
        return nullptr;
    }

    void mousePressEvent(QMouseEvent* event) override;
    void mouseReleaseEvent(QMouseEvent* event) override;
    void mouseMoveEvent(QMouseEvent* event) override;
    void wheelEvent(QWheelEvent* event) override;
    void keyPressEvent(QKeyEvent* event) override;
    void keyReleaseEvent(QKeyEvent* event) override;

private:
    D3D11Renderer m_renderer;
    QLabel* m_hudLabel{nullptr};
    bool m_hudVisible{true};

    // Maps viewport widget coordinates into Android screen coordinates
    [[nodiscard]] std::pair<int, int> mapToDeviceCoordinates(int widgetX, int widgetY) const;
};

} // namespace vysorix::render
