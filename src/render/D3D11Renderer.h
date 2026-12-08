#pragma once

#include <d3d11.h>
#include <dxgi1_2.h>
#include <cstdint>
#include <memory>
#include <mutex>
#include <vector>

namespace vysorix::render {

class D3D11Renderer {
public:
    D3D11Renderer();
    ~D3D11Renderer();

    // Initializes Direct3D 11 device, context, and swapchain attached to HWND
    bool initialize(HWND hwnd, uint32_t width, uint32_t height);

    // Resizes swapchain buffers when viewport window resizes
    void resize(uint32_t width, uint32_t height);

    // Updates GPU frame texture directly with RGBA/BGRA video frame data
    bool updateFrameRGBA(const uint8_t* data, uint32_t width, uint32_t height, uint32_t pitch = 0);

    // Updates GPU frame from raw NV12 data (Y + interleaved UV planes).
    // Performs BT.601 YUV→RGB conversion entirely on the GPU — no CPU colour math.
    bool updateFrameNV12(const uint8_t* nv12, uint32_t width, uint32_t height);

    // Presents current backbuffer with SyncInterval = 0 (immediate).
    // Tearing is prevented without blocking the caller by using the DXGI
    // frame-latency waitable object: the waitable flag forces DWM to composite
    // the swap chain (disabling Independent Flip / MPO bypass) so page flips
    // always occur at the vertical blank without stalling the calling thread.
    void render();

    // Returns a human-readable string describing the presentation mode,
    // e.g. "Waitable V-Sync (Tear-Free)" or "Immediate". For the HUD.
    [[nodiscard]] const char* presentationMode() const noexcept {
        return m_frameLatencyWaitable ? "Waitable V-Sync (Tear-Free)" : "Immediate";
    }

    // Releases all Direct3D resources
    void cleanup();

    [[nodiscard]] bool isInitialized() const noexcept {
        return m_initialized;
    }

    [[nodiscard]] uint32_t videoWidth() const noexcept {
        return m_videoWidth;
    }

    [[nodiscard]] uint32_t videoHeight() const noexcept {
        return m_videoHeight;
    }

private:
    bool m_initialized{false};
    bool m_tearingSupported{false};
    HANDLE m_frameLatencyWaitable{nullptr}; // DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT handle
    HWND m_hwnd{nullptr};
    uint32_t m_windowWidth{0};
    uint32_t m_windowHeight{0};

    uint32_t m_videoWidth{0};
    uint32_t m_videoHeight{0};

    ID3D11Device* m_device{nullptr};
    ID3D11DeviceContext* m_context{nullptr};
    IDXGISwapChain1* m_swapChain{nullptr};
    ID3D11RenderTargetView* m_renderTargetView{nullptr};
    ID3D11Texture2D* m_videoTexture{nullptr};
    ID3D11Texture2D* m_videoCopyTexture{nullptr};
    ID3D11ShaderResourceView* m_videoSRV{nullptr};
    ID3D11VertexShader*       m_vertexShader{nullptr};
    ID3D11PixelShader*        m_pixelShader{nullptr};     // BGRA passthrough shader
    ID3D11PixelShader*        m_nv12PixelShader{nullptr}; // NV12 BT.601 shader
    ID3D11SamplerState*       m_samplerState{nullptr};

    // NV12 GPU path: separate Y (R8) and UV (R8G8) textures
    ID3D11Texture2D*          m_yTexture{nullptr};
    ID3D11Texture2D*          m_uvTexture{nullptr};
    ID3D11ShaderResourceView* m_ySRV{nullptr};
    ID3D11ShaderResourceView* m_uvSRV{nullptr};

    std::mutex m_renderLock;

    // Set to true whenever updateFrameNV12/RGBA uploads a new frame.
    // Cleared after each Present. render() uses Present(0, DO_NOT_WAIT) when
    // false (no new frame since last vsync) to avoid blocking the Qt GUI thread.
    bool m_hasNewFrame{false};

    bool initShaders();
    bool createVideoTexture(uint32_t width, uint32_t height);  // BGRA path
    bool createNv12Textures(uint32_t width, uint32_t height);  // NV12 path
    void setupViewport(uint32_t width, uint32_t height);
};

} // namespace vysorix::render
