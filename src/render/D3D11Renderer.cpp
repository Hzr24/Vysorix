#include "D3D11Renderer.h"
#include <d3dcompiler.h>
#include <dxgi1_3.h>   // IDXGISwapChain2 for frame-latency waitable object
#include <dxgi1_5.h>   // IDXGIFactory5 for CheckFeatureSupport (VRR tearing query)
#include <algorithm>
#include <cstring>
#include <iostream>

namespace vysorix::render {

D3D11Renderer::D3D11Renderer() = default;

D3D11Renderer::~D3D11Renderer() {
    cleanup();
}

bool D3D11Renderer::initialize(HWND hwnd, uint32_t width, uint32_t height) {
    std::lock_guard<std::mutex> lock(m_renderLock);

    cleanup();

    if (!hwnd) {
        return false;
    }

    m_hwnd = hwnd;
    m_windowWidth = (width > 0) ? width : 640;
    m_windowHeight = (height > 0) ? height : 480;

    D3D_FEATURE_LEVEL featureLevels[] = {
        D3D_FEATURE_LEVEL_11_1,
        D3D_FEATURE_LEVEL_11_0,
        D3D_FEATURE_LEVEL_10_1,
        D3D_FEATURE_LEVEL_10_0
    };
    D3D_FEATURE_LEVEL chosenLevel;

    UINT flags = D3D11_CREATE_DEVICE_BGRA_SUPPORT;

    // Try hardware GPU acceleration first (device + context only, swap chain created separately)
    HRESULT hr = D3D11CreateDevice(
        nullptr,
        D3D_DRIVER_TYPE_HARDWARE,
        nullptr,
        flags,
        featureLevels,
        static_cast<UINT>(std::size(featureLevels)),
        D3D11_SDK_VERSION,
        &m_device,
        &chosenLevel,
        &m_context
    );

    // Fallback to WARP software rasterizer if running on virtual GPU
    if (FAILED(hr)) {
        hr = D3D11CreateDevice(
            nullptr,
            D3D_DRIVER_TYPE_WARP,
            nullptr,
            flags,
            featureLevels,
            static_cast<UINT>(std::size(featureLevels)),
            D3D11_SDK_VERSION,
            &m_device,
            &chosenLevel,
            &m_context
        );
    }

    if (FAILED(hr) || !m_device) {
        cleanup();
        return false;
    }

    // Obtain the DXGI factory that created the device so we can use
    // CreateSwapChainForHwnd (required for the FLIP_DISCARD swap effect).
    IDXGIDevice* dxgiDevice = nullptr;
    IDXGIAdapter* adapter   = nullptr;
    IDXGIFactory2* factory  = nullptr;
    hr = m_device->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dxgiDevice));
    if (SUCCEEDED(hr)) hr = dxgiDevice->GetAdapter(&adapter);
    if (SUCCEEDED(hr)) hr = adapter->GetParent(__uuidof(IDXGIFactory2), reinterpret_cast<void**>(&factory));
    if (adapter)    adapter->Release();
    if (dxgiDevice) {
        // Clamp DXGI's internal frame queue to 1 frame.
        // Without this, DXGI can pre-queue up to 3 frames even with SyncInterval=1,
        // adding up to 2 extra frame intervals of latency (~33ms at 60Hz).
        IDXGIDevice1* dxgiDevice1 = nullptr;
        if (SUCCEEDED(dxgiDevice->QueryInterface(__uuidof(IDXGIDevice1),
                                                 reinterpret_cast<void**>(&dxgiDevice1)))) {
            dxgiDevice1->SetMaximumFrameLatency(1);
            dxgiDevice1->Release();
        }
        dxgiDevice->Release();
    }
    if (FAILED(hr) || !factory) {
        if (factory) factory->Release();
        cleanup();
        return false;
    }

    // Check for variable-refresh / tearing support (DXGI 1.5)
    m_tearingSupported = false;
    IDXGIFactory5* factory5 = nullptr;
    if (SUCCEEDED(factory->QueryInterface(__uuidof(IDXGIFactory5),
                                          reinterpret_cast<void**>(&factory5)))) {
        BOOL allowTearing = FALSE;
        if (SUCCEEDED(factory5->CheckFeatureSupport(
                DXGI_FEATURE_PRESENT_ALLOW_TEARING, &allowTearing, sizeof(allowTearing)))) {
            m_tearingSupported = (allowTearing == TRUE);
        }
        factory5->Release();
    }
    std::cout << "[D3D11Renderer] Tearing support: " << (m_tearingSupported ? "yes" : "no") << "\n";

    // Build flip-model swap chain descriptor
    DXGI_SWAP_CHAIN_DESC1 scd{};
    scd.Width              = m_windowWidth;
    scd.Height             = m_windowHeight;
    scd.Format             = DXGI_FORMAT_B8G8R8A8_UNORM;
    scd.Stereo             = FALSE;
    scd.SampleDesc.Count   = 1;
    scd.SampleDesc.Quality = 0;
    scd.BufferUsage        = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    scd.BufferCount        = 3;   // Triple-buffered flip: scanout holds 1, DWM queues 1, renderer writes 1
    scd.Scaling            = DXGI_SCALING_STRETCH;
    scd.SwapEffect         = DXGI_SWAP_EFFECT_FLIP_DISCARD;
    scd.AlphaMode          = DXGI_ALPHA_MODE_IGNORE;
    // FRAME_LATENCY_WAITABLE_OBJECT: forces DWM to always composite this swap chain
    // (disables Independent Flip / MPO bypass). This is the mechanism that
    // guarantees page flips land at the vertical blank without the caller ever
    // blocking on Present() — making it safe to call from the decoder callback thread.
    scd.Flags              = DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT;

    hr = factory->CreateSwapChainForHwnd(
        m_device, m_hwnd, &scd,
        nullptr, // no fullscreen desc
        nullptr, // no output restriction
        &m_swapChain
    );
    factory->Release();

    if (FAILED(hr) || !m_swapChain) {
        std::cerr << "[D3D11Renderer] CreateSwapChainForHwnd failed: 0x"
                  << std::hex << static_cast<unsigned>(hr) << std::dec << "\n";
        cleanup();
        return false;
    }

    // Obtain the frame-latency waitable object handle.
    // The swap chain was created with FRAME_LATENCY_WAITABLE_OBJECT, so IDXGISwapChain2 must exist.
    // We also call SetMaximumFrameLatency(1) on the swap chain itself (not IDXGIDevice1) because
    // when the waitable flag is set, the per-swap-chain latency setting takes precedence.
    {
        IDXGISwapChain2* sc2 = nullptr;
        if (SUCCEEDED(m_swapChain->QueryInterface(__uuidof(IDXGISwapChain2),
                                                  reinterpret_cast<void**>(&sc2)))) {
            sc2->SetMaximumFrameLatency(1);
            m_frameLatencyWaitable = sc2->GetFrameLatencyWaitableObject();
            sc2->Release();
            std::cout << "[D3D11Renderer] Frame-latency waitable object acquired (MPO/iFlip disabled)\n";
        } else {
            std::cerr << "[D3D11Renderer] IDXGISwapChain2 unavailable — falling back to unconstrained present\n";
        }
    }

    // Create BackBuffer Render Target
    ID3D11Texture2D* backBuffer = nullptr;
    hr = m_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer));
    if (FAILED(hr) || !backBuffer) {
        cleanup();
        return false;
    }

    hr = m_device->CreateRenderTargetView(backBuffer, nullptr, &m_renderTargetView);
    backBuffer->Release();

    if (FAILED(hr)) {
        cleanup();
        return false;
    }

    if (!initShaders()) {
        std::cerr << "[D3D11Renderer] Failed to initialize display shaders\n";
        cleanup();
        return false;
    }

    setupViewport(m_windowWidth, m_windowHeight);
    m_initialized = true;
    return true;
}

void D3D11Renderer::setupViewport(uint32_t width, uint32_t height) {
    if (!m_context) return;
    D3D11_VIEWPORT vp{};
    vp.Width = static_cast<FLOAT>(width);
    vp.Height = static_cast<FLOAT>(height);
    vp.MinDepth = 0.0f;
    vp.MaxDepth = 1.0f;
    vp.TopLeftX = 0.0f;
    vp.TopLeftY = 0.0f;
    m_context->RSSetViewports(1, &vp);
}

void D3D11Renderer::resize(uint32_t width, uint32_t height) {
    std::lock_guard<std::mutex> lock(m_renderLock);
    if (!m_swapChain || width == 0 || height == 0) return;

    m_windowWidth = width;
    m_windowHeight = height;

    // Must unbind all pipeline references to the back buffer before resizing!
    if (m_context) {
        ID3D11RenderTargetView* nullRTV = nullptr;
        m_context->OMSetRenderTargets(1, &nullRTV, nullptr);
        ID3D11ShaderResourceView* nullSRVs[2] = { nullptr, nullptr };
        m_context->PSSetShaderResources(0, 2, nullSRVs);
        m_context->ClearState();
        m_context->Flush();
    }

    if (m_renderTargetView) {
        m_renderTargetView->Release();
        m_renderTargetView = nullptr;
    }

    // Flags must match swap chain creation — FRAME_LATENCY_WAITABLE_OBJECT must be preserved.
    HRESULT hr = m_swapChain->ResizeBuffers(
        0, width, height, DXGI_FORMAT_UNKNOWN,
        DXGI_SWAP_CHAIN_FLAG_FRAME_LATENCY_WAITABLE_OBJECT);
    if (FAILED(hr)) return;

    ID3D11Texture2D* backBuffer = nullptr;
    hr = m_swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), reinterpret_cast<void**>(&backBuffer));
    if (SUCCEEDED(hr) && backBuffer) {
        m_device->CreateRenderTargetView(backBuffer, nullptr, &m_renderTargetView);
        backBuffer->Release();
    }

    setupViewport(width, height);
}

bool D3D11Renderer::createVideoTexture(uint32_t width, uint32_t height) {
    if (!m_device || width == 0 || height == 0) return false;

    if (m_videoTexture) {
        m_videoTexture->Release();
        m_videoTexture = nullptr;
    }
    if (m_videoSRV) {
        m_videoSRV->Release();
        m_videoSRV = nullptr;
    }
    if (m_videoCopyTexture) {
        m_videoCopyTexture->Release();
        m_videoCopyTexture = nullptr;
    }

    // DYNAMIC texture: CPU writes frame data here each frame (Map/Unmap)
    D3D11_TEXTURE2D_DESC desc{};
    desc.Width = width;
    desc.Height = height;
    desc.MipLevels = 1;
    desc.ArraySize = 1;
    desc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    desc.SampleDesc.Count = 1;
    desc.SampleDesc.Quality = 0;
    desc.Usage = D3D11_USAGE_DYNAMIC;
    desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
    desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;

    HRESULT hr = m_device->CreateTexture2D(&desc, nullptr, &m_videoTexture);
    if (FAILED(hr)) return false;

    // Create SRV so the texture can be sampled in shader passes
    D3D11_SHADER_RESOURCE_VIEW_DESC srvDesc{};
    srvDesc.Format = DXGI_FORMAT_B8G8R8A8_UNORM;
    srvDesc.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    srvDesc.Texture2D.MipLevels = 1;
    srvDesc.Texture2D.MostDetailedMip = 0;
    hr = m_device->CreateShaderResourceView(m_videoTexture, &srvDesc, &m_videoSRV);
    if (FAILED(hr)) {
        m_videoTexture->Release();
        m_videoTexture = nullptr;
        return false;
    }

    // DEFAULT copy target: DYNAMIC→DEFAULT copy is valid; DEFAULT→RENDER_TARGET copy is valid.
    // This intermediate texture enables the letterbox scaled-blit path.
    D3D11_TEXTURE2D_DESC copyDesc = desc;
    copyDesc.Usage = D3D11_USAGE_DEFAULT;
    copyDesc.BindFlags = D3D11_BIND_SHADER_RESOURCE | D3D11_BIND_RENDER_TARGET;
    copyDesc.CPUAccessFlags = 0;
    hr = m_device->CreateTexture2D(&copyDesc, nullptr, &m_videoCopyTexture);
    if (FAILED(hr)) {
        // Non-fatal: fallback will use direct CopyResource only
        m_videoCopyTexture = nullptr;
    }

    m_videoWidth = width;
    m_videoHeight = height;
    return true;
}

bool D3D11Renderer::updateFrameRGBA(const uint8_t* data, uint32_t width, uint32_t height, uint32_t pitch) {
    std::lock_guard<std::mutex> lock(m_renderLock);
    if (!m_context || !m_device || !data || width == 0 || height == 0) {
        return false;
    }

    if (!m_videoTexture || m_videoWidth != width || m_videoHeight != height) {
        if (!createVideoTexture(width, height)) {
            return false;
        }
    }

    D3D11_MAPPED_SUBRESOURCE mapped{};
    HRESULT hr = m_context->Map(m_videoTexture, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped);
    if (FAILED(hr)) {
        return false;
    }

    const uint32_t srcPitch = (pitch > 0) ? pitch : (width * 4);
    const uint32_t copyBytesPerRow = std::min(srcPitch, static_cast<uint32_t>(mapped.RowPitch));

    for (uint32_t y = 0; y < height; ++y) {
        std::memcpy(
            static_cast<uint8_t*>(mapped.pData) + (y * mapped.RowPitch),
            data + (y * srcPitch),
            copyBytesPerRow
        );
    }

    m_context->Unmap(m_videoTexture, 0);
    m_hasNewFrame = true;
    return true;
}

bool D3D11Renderer::initShaders() {
    if (!m_device) return false;

    // Vertex shader: generates a full-screen triangle from SV_VertexID (no VB needed)
    const char* vsSource = R"(
        struct VSOutput {
            float4 pos : SV_POSITION;
            float2 uv  : TEXCOORD0;
        };
        VSOutput VSMain(uint id : SV_VertexID) {
            VSOutput output;
            output.uv  = float2((id << 1) & 2, id & 2);
            output.pos = float4(output.uv * float2(2.0f, -2.0f) + float2(-1.0f, 1.0f), 0.0f, 1.0f);
            return output;
        }
    )";

    ID3DBlob* vsBlob = nullptr;
    ID3DBlob* errorBlob = nullptr;
    HRESULT hr = D3DCompile(
        vsSource, std::strlen(vsSource),
        "VysorixVS", nullptr, nullptr,
        "VSMain", "vs_4_0",
        0, 0, &vsBlob, &errorBlob
    );
    if (FAILED(hr)) {
        if (errorBlob) {
            std::cerr << "[D3D11Renderer] VS compilation error: "
                      << static_cast<char*>(errorBlob->GetBufferPointer()) << "\n";
            errorBlob->Release();
        }
        return false;
    }

    hr = m_device->CreateVertexShader(
        vsBlob->GetBufferPointer(),
        vsBlob->GetBufferSize(),
        nullptr,
        &m_vertexShader
    );
    vsBlob->Release();
    if (FAILED(hr)) return false;

    // --- BGRA passthrough pixel shader ---
    const char* bgraShader = R"(
        Texture2D g_texture : register(t0);
        SamplerState g_sampler : register(s0);
        struct VSOutput { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };
        float4 PSMain(VSOutput input) : SV_TARGET {
            return g_texture.Sample(g_sampler, input.uv);
        }
    )";

    ID3DBlob* psBlob = nullptr;
    hr = D3DCompile(
        bgraShader, std::strlen(bgraShader),
        "VysorixPS", nullptr, nullptr,
        "PSMain", "ps_4_0",
        0, 0, &psBlob, &errorBlob
    );
    if (FAILED(hr)) {
        if (errorBlob) {
            std::cerr << "[D3D11Renderer] PS compilation error: "
                      << static_cast<char*>(errorBlob->GetBufferPointer()) << "\n";
            errorBlob->Release();
        }
        return false;
    }
    hr = m_device->CreatePixelShader(
        psBlob->GetBufferPointer(), psBlob->GetBufferSize(),
        nullptr, &m_pixelShader
    );
    psBlob->Release();
    if (FAILED(hr)) return false;

    // --- NV12 BT.709 pixel shader: samples Y (R8) and UV (R8G8), outputs RGBA ---
    // Android MediaCodec uses BT.709 for HD content.
    // SV_TARGET output is always logical RGBA — DirectX swizzles to BGRA memory automatically.
    const char* nv12Shader = R"(
        Texture2D<float>  g_yPlane  : register(t0);
        Texture2D<float2> g_uvPlane : register(t1);
        SamplerState      g_sampler : register(s0);
        struct VSOutput { float4 pos : SV_POSITION; float2 uv : TEXCOORD0; };

        float4 PSMain(VSOutput input) : SV_TARGET {
            float  y  = g_yPlane.Sample(g_sampler, input.uv);
            float2 uv = g_uvPlane.Sample(g_sampler, input.uv);

            // BT.709 limited range (Y: 16-235, UV: 16-240)
            float Y = max(0.0, y  - 16.0/255.0) * (255.0/219.0);
            float U = (uv.x - 128.0/255.0) * (255.0/224.0);
            float V = (uv.y - 128.0/255.0) * (255.0/224.0);

            float r = saturate(Y + 1.5748 * V);
            float g = saturate(Y - 0.1873 * U - 0.4681 * V);
            float b = saturate(Y + 1.8556 * U);
            return float4(r, g, b, 1.0); // RGBA — DirectX handles BGRA swizzle
        }
    )";

    ID3DBlob* nv12Blob = nullptr;
    hr = D3DCompile(
        nv12Shader, std::strlen(nv12Shader),
        "VysorixNV12PS", nullptr, nullptr,
        "PSMain", "ps_4_0",
        0, 0, &nv12Blob, &errorBlob
    );
    if (FAILED(hr)) {
        if (errorBlob) {
            std::cerr << "[D3D11Renderer] NV12 PS compilation error: "
                      << static_cast<char*>(errorBlob->GetBufferPointer()) << "\n";
            errorBlob->Release();
        }
        return false;
    }
    hr = m_device->CreatePixelShader(
        nv12Blob->GetBufferPointer(), nv12Blob->GetBufferSize(),
        nullptr, &m_nv12PixelShader
    );
    nv12Blob->Release();
    if (FAILED(hr)) return false;

    // Shared sampler for both shader paths
    D3D11_SAMPLER_DESC sampDesc{};
    sampDesc.Filter         = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sampDesc.AddressU = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressV = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sampDesc.ComparisonFunc = D3D11_COMPARISON_NEVER;
    sampDesc.MinLOD = 0.0f;
    sampDesc.MaxLOD = D3D11_FLOAT32_MAX;

    hr = m_device->CreateSamplerState(&sampDesc, &m_samplerState);
    if (FAILED(hr)) return false;

    return true;
}

// ---------------------------------------------------------------------------
// NV12 texture pair (Y: R8, UV: R8G8) — both DYNAMIC for CPU upload
// ---------------------------------------------------------------------------

bool D3D11Renderer::createNv12Textures(uint32_t width, uint32_t height) {
    if (!m_device || width == 0 || height == 0) return false;

    // Unbind SRVs from context before releasing textures to prevent pipeline hazards
    if (m_context) {
        ID3D11ShaderResourceView* nullSRVs[2] = { nullptr, nullptr };
        m_context->PSSetShaderResources(0, 2, nullSRVs);
    }

    auto releaseIfSet = [](auto*& p) { if (p) { p->Release(); p = nullptr; } };
    releaseIfSet(m_ySRV);
    releaseIfSet(m_uvSRV);
    releaseIfSet(m_yTexture);
    releaseIfSet(m_uvTexture);

    // Y plane: full resolution, single-channel R8
    D3D11_TEXTURE2D_DESC yDesc{};
    yDesc.Width            = width;
    yDesc.Height           = height;
    yDesc.MipLevels        = 1;
    yDesc.ArraySize        = 1;
    yDesc.Format           = DXGI_FORMAT_R8_UNORM;
    yDesc.SampleDesc.Count = 1;
    yDesc.Usage            = D3D11_USAGE_DYNAMIC;
    yDesc.BindFlags        = D3D11_BIND_SHADER_RESOURCE;
    yDesc.CPUAccessFlags   = D3D11_CPU_ACCESS_WRITE;

    if (FAILED(m_device->CreateTexture2D(&yDesc, nullptr, &m_yTexture))) return false;

    D3D11_SHADER_RESOURCE_VIEW_DESC ySRVDesc{};
    ySRVDesc.Format                    = DXGI_FORMAT_R8_UNORM;
    ySRVDesc.ViewDimension             = D3D11_SRV_DIMENSION_TEXTURE2D;
    ySRVDesc.Texture2D.MipLevels       = 1;
    ySRVDesc.Texture2D.MostDetailedMip = 0;
    if (FAILED(m_device->CreateShaderResourceView(m_yTexture, &ySRVDesc, &m_ySRV))) {
        m_yTexture->Release(); m_yTexture = nullptr;
        return false;
    }

    // UV plane: half width & height, two-channel R8G8 (U=R, V=G)
    D3D11_TEXTURE2D_DESC uvDesc = yDesc;
    uvDesc.Width  = width  / 2;
    uvDesc.Height = height / 2;
    uvDesc.Format = DXGI_FORMAT_R8G8_UNORM;
    if (FAILED(m_device->CreateTexture2D(&uvDesc, nullptr, &m_uvTexture))) {
        m_ySRV->Release();     m_ySRV     = nullptr;
        m_yTexture->Release(); m_yTexture = nullptr;
        return false;
    }

    D3D11_SHADER_RESOURCE_VIEW_DESC uvSRVDesc = ySRVDesc;
    uvSRVDesc.Format = DXGI_FORMAT_R8G8_UNORM;
    if (FAILED(m_device->CreateShaderResourceView(m_uvTexture, &uvSRVDesc, &m_uvSRV))) {
        m_uvTexture->Release(); m_uvTexture = nullptr;
        m_ySRV->Release();      m_ySRV      = nullptr;
        m_yTexture->Release();  m_yTexture  = nullptr;
        return false;
    }

    return true;
}

// ---------------------------------------------------------------------------
// Upload a raw NV12 frame to the Y and UV GPU textures
// ---------------------------------------------------------------------------

bool D3D11Renderer::updateFrameNV12(const uint8_t* nv12, uint32_t width, uint32_t height) {
    std::lock_guard<std::mutex> lock(m_renderLock);
    if (!m_context || !m_device || !nv12 || width == 0 || height == 0) return false;

    if (!m_yTexture || m_videoWidth != width || m_videoHeight != height) {
        if (!createNv12Textures(width, height)) return false;
        m_videoWidth  = width;
        m_videoHeight = height;
    }

    // Upload Y plane: width * height bytes starting at nv12[0]
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_context->Map(m_yTexture, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return false;

        const uint8_t* src = nv12;
        uint8_t*       dst = static_cast<uint8_t*>(mapped.pData);
        for (uint32_t row = 0; row < height; ++row) {
            std::memcpy(dst + row * mapped.RowPitch, src + row * width, width);
        }
        m_context->Unmap(m_yTexture, 0);
    }

    // Upload UV plane: starts at nv12[width*height], interleaved U,V pairs
    // UV texture is (width/2) * (height/2) texels, 2 bytes per texel (R8G8)
    {
        D3D11_MAPPED_SUBRESOURCE mapped{};
        if (FAILED(m_context->Map(m_uvTexture, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
            return false;

        const uint8_t* src      = nv12 + static_cast<size_t>(width) * height;
        uint8_t*       dst      = static_cast<uint8_t*>(mapped.pData);
        const uint32_t uvRows   = height / 2;
        const uint32_t uvRowBytes = width; // (width/2) texels × 2 bytes = width bytes
        for (uint32_t row = 0; row < uvRows; ++row) {
            std::memcpy(dst + row * mapped.RowPitch, src + row * uvRowBytes, uvRowBytes);
        }
        m_context->Unmap(m_uvTexture, 0);
    }

    m_hasNewFrame = true;
    return true;
}

void D3D11Renderer::render() {
    std::lock_guard<std::mutex> lock(m_renderLock);
    if (!m_context || !m_renderTargetView || !m_swapChain) return;

    m_context->OMSetRenderTargets(1, &m_renderTargetView, nullptr);

    // Sleek dark modern background
    const FLOAT clearColor[4] = {0.05f, 0.07f, 0.10f, 1.0f};
    m_context->ClearRenderTargetView(m_renderTargetView, clearColor);

    // Prefer the NV12 GPU-decode path; fall back to BGRA if only that texture is populated
    const bool useNv12 = (m_ySRV && m_uvSRV && m_nv12PixelShader &&
                          m_videoWidth > 0 && m_videoHeight > 0);
    const bool useBgra = (!useNv12 && m_videoSRV && m_pixelShader &&
                          m_videoWidth > 0 && m_videoHeight > 0);

    if (useNv12 || useBgra) {
        double aspect = static_cast<double>(m_videoWidth) / static_cast<double>(m_videoHeight);
        uint32_t drawW = m_windowWidth;
        uint32_t drawH = static_cast<uint32_t>(drawW / aspect);
        if (drawH > m_windowHeight) {
            drawH = m_windowHeight;
            drawW = static_cast<uint32_t>(drawH * aspect);
        }

        uint32_t dstX = (m_windowWidth  > drawW) ? (m_windowWidth  - drawW) / 2 : 0;
        uint32_t dstY = (m_windowHeight > drawH) ? (m_windowHeight - drawH) / 2 : 0;

        D3D11_VIEWPORT vp{};
        vp.TopLeftX = static_cast<FLOAT>(dstX);
        vp.TopLeftY = static_cast<FLOAT>(dstY);
        vp.Width    = static_cast<FLOAT>(drawW);
        vp.Height   = static_cast<FLOAT>(drawH);
        vp.MinDepth = 0.0f;
        vp.MaxDepth = 1.0f;
        m_context->RSSetViewports(1, &vp);

        m_context->IASetInputLayout(nullptr);
        m_context->IASetVertexBuffers(0, 0, nullptr, nullptr, nullptr);
        m_context->IASetIndexBuffer(nullptr, DXGI_FORMAT_UNKNOWN, 0);
        m_context->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
        m_context->VSSetShader(m_vertexShader, nullptr, 0);
        m_context->PSSetSamplers(0, 1, &m_samplerState);

        if (useNv12) {
            // Bind Y and UV textures to t0 and t1
            ID3D11ShaderResourceView* srvs[2] = { m_ySRV, m_uvSRV };
            m_context->PSSetShader(m_nv12PixelShader, nullptr, 0);
            m_context->PSSetShaderResources(0, 2, srvs);
        } else {
            m_context->PSSetShader(m_pixelShader, nullptr, 0);
            m_context->PSSetShaderResources(0, 1, &m_videoSRV);
        }

        m_context->Draw(3, 0);

        // Unbind SRVs so mapping the textures for the next frame is hazard-free
        ID3D11ShaderResourceView* nullSRVs[2] = { nullptr, nullptr };
        m_context->PSSetShaderResources(0, 2, nullSRVs);
    }

    // Present strategy:
    //   - When a new frame was uploaded (m_hasNewFrame): wait on the frame-latency waitable so
    //     the flip lands at the next vertical blank (tear-free), then Present(1,0).
    //   - When no new frame arrived (VSync heartbeat or repeated present): skip the waitable wait
    //     and use Present(0, DO_NOT_WAIT) so the Qt GUI thread is never stalled.
    //
    // This means: if the phone sends 144 frames/sec but the PC monitor is 60Hz, the Qt thread
    // never blocks more than once per 16.6ms regardless of incoming frame rate.
    if (m_hasNewFrame) {
        m_hasNewFrame = false;
        if (m_frameLatencyWaitable) {
            // 17ms timeout = one 60Hz vblank + 0.4ms slack; prevents indefinite stall.
            WaitForSingleObjectEx(m_frameLatencyWaitable, 17, FALSE);
        }
        // SyncInterval=1: flip at next vblank (tear-free on 60Hz monitor)
        m_swapChain->Present(1, 0);
    } else {
        // No new frame — present immediately without waiting (keeps window alive, suppresses DWM timeout)
        m_swapChain->Present(0, DXGI_PRESENT_DO_NOT_WAIT);
    }
}

void D3D11Renderer::cleanup() {
    m_initialized = false;
    if (m_frameLatencyWaitable) { CloseHandle(m_frameLatencyWaitable); m_frameLatencyWaitable = nullptr; }
    if (m_samplerState)     { m_samplerState->Release();     m_samplerState     = nullptr; }
    if (m_nv12PixelShader)  { m_nv12PixelShader->Release();  m_nv12PixelShader  = nullptr; }
    if (m_pixelShader)      { m_pixelShader->Release();      m_pixelShader      = nullptr; }
    if (m_vertexShader)     { m_vertexShader->Release();     m_vertexShader     = nullptr; }
    if (m_uvSRV)            { m_uvSRV->Release();            m_uvSRV            = nullptr; }
    if (m_ySRV)             { m_ySRV->Release();             m_ySRV             = nullptr; }
    if (m_uvTexture)        { m_uvTexture->Release();        m_uvTexture        = nullptr; }
    if (m_yTexture)         { m_yTexture->Release();         m_yTexture         = nullptr; }
    if (m_videoSRV)         { m_videoSRV->Release();         m_videoSRV         = nullptr; }
    if (m_videoCopyTexture) { m_videoCopyTexture->Release(); m_videoCopyTexture = nullptr; }
    if (m_videoTexture)     { m_videoTexture->Release();     m_videoTexture     = nullptr; }
    if (m_renderTargetView) { m_renderTargetView->Release(); m_renderTargetView = nullptr; }
    if (m_swapChain)        { m_swapChain->Release();        m_swapChain        = nullptr; }
    if (m_context)          { m_context->Release();          m_context          = nullptr; }
    if (m_device)           { m_device->Release();           m_device           = nullptr; }
}

} // namespace vysorix::render
