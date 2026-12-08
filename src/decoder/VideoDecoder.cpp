#include "VideoDecoder.h"

#include <windows.h>
#include <ole2.h>
#include <mfapi.h>
#include <mfidl.h>
#include <mftransform.h>
#include <mferror.h>
#include <mfreadwrite.h>
#include <wmcodecdsp.h>
#include <codecapi.h>
#include <algorithm>
#include <chrono>
#include <cstring>
#include <iomanip>
#include <iostream>

// Libraries are linked via CMakeLists.txt (mfplat, mf, mfuuid, wmcodecdspuuid, ole32)

namespace vysorix::decoder {

// ---------------------------------------------------------------------------
// RAII helper for IMFSample / IMFMediaBuffer
// ---------------------------------------------------------------------------
template<typename T>
struct MFRelease {
    void operator()(T* p) const { if (p) p->Release(); }
};
template<typename T>
using MFPtr = std::unique_ptr<T, MFRelease<T>>;

// ---------------------------------------------------------------------------
// Construction / destruction
// ---------------------------------------------------------------------------

VideoDecoder::VideoDecoder(QObject* parent)
    : QThread(parent) {
}

VideoDecoder::~VideoDecoder() {
    stop();
    wait();
    shutdownMft();
}

// ---------------------------------------------------------------------------
// Configuration — called from the network thread when VideoConfig arrives
// ---------------------------------------------------------------------------

void VideoDecoder::configure(uint32_t width, uint32_t height, uint32_t frameRate) {
    if (width == 0 || height == 0) return;

    protocol::Packet packet;
    packet.header.magic = protocol::PROTOCOL_MAGIC;
    packet.header.type = static_cast<uint16_t>(protocol::PacketType::VideoConfig);
    packet.header.flags = protocol::PacketFlag::Config;
    packet.header.payloadSize = sizeof(protocol::VideoConfigPayload);

    protocol::VideoConfigPayload cfg{};
    cfg.width = width;
    cfg.height = height;
    cfg.frameRate = frameRate;
    cfg.codecId = 0;

    packet.payload.resize(sizeof(cfg));
    std::memcpy(packet.payload.data(), &cfg, sizeof(cfg));

    enqueuePacket(std::move(packet), 0);
}

// ---------------------------------------------------------------------------
// Packet queue
// ---------------------------------------------------------------------------

void VideoDecoder::enqueuePacket(protocol::Packet&& packet, uint64_t transportTimestampNs) {
    std::unique_lock<std::mutex> lock(m_queueLock);

    if (packet.isConfig()) {
        // A new VideoConfig arrived (e.g. orientation change).
        // Drop any stale queued video frames from the previous orientation/resolution,
        // since they cannot be decoded with the new MFT configuration.
        m_totalDropped += m_queue.size();
        m_queue.clear();
        m_queue.push_back({std::move(packet), transportTimestampNs});
        lock.unlock();
        m_cv.notify_one();
        return;
    }

    // -------------------------------------------------------------------------
    // Phase 1: Drop stale GOPs when queue is building up faster than we can
    // decode. Emit requestRemoteKeyFrame if queue depth exceeds ~100 ms so the
    // phone sends a fresh IDR immediately (avoiding the 1-second iFrameInterval
    // freeze). NEVER drop isolated P-frames — doing so corrupts temporal
    // reference frames until the next IDR keyframe.
    // -------------------------------------------------------------------------
    //
    // At 60fps the high-watermark is 6 packets (~100ms). At 144fps the phone
    // can burst frames that stack up faster — we give ourselves a little more
    // headroom (10 packets, ~69ms@144fps / 167ms@60fps) before cutting.
    constexpr size_t QUEUE_HIGH_WATERMARK = 10;
    while (m_queue.size() >= QUEUE_HIGH_WATERMARK) {
        // Find the start of the next GOP (second keyframe in the queue)
        size_t nextKeyIdx = m_queue.size(); // sentinel: no second keyframe found
        for (size_t i = 1; i < m_queue.size(); ++i) {
            if (m_queue[i].packet.isKeyframe()) {
                nextKeyIdx = i;
                break;
            }
        }

        if (nextKeyIdx == m_queue.size()) {
            // Only one GOP — cannot safely drop any P-frames.
            // If we haven't requested a keyframe recently, ask the phone
            // to send one so we get a clean resync point within ~1 frame time.
            auto now = std::chrono::steady_clock::now();
            auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                now - m_lastKeyFrameRequestTime).count();
            if (elapsed > 800) { // throttle: at most once every 800 ms
                m_lastKeyFrameRequestTime = now;
                emit requestRemoteKeyFrame();
                std::cout << "[VideoDecoder] Queue depth=" << m_queue.size()
                          << " — requesting remote keyframe\n";
            }
            break;
        } else {
            // Drop everything up to (but not including) the next keyframe.
            m_totalDropped += nextKeyIdx;
            m_queue.erase(m_queue.begin(),
                          m_queue.begin() + static_cast<std::ptrdiff_t>(nextKeyIdx));
        }
    }

    m_queue.push_back({std::move(packet), transportTimestampNs});
    lock.unlock();
    m_cv.notify_one();
}

void VideoDecoder::stop() {
    m_running.store(false, std::memory_order_release);
    m_cv.notify_all();
}

// ---------------------------------------------------------------------------
// Decoder thread main loop
// ---------------------------------------------------------------------------

void VideoDecoder::run() {
    m_running.store(true, std::memory_order_release);

    // Explicitly initialize COM on this thread in MTA mode.
    // MFSTARTUP_LITE may skip CoInitializeEx on some SDK versions,
    // and without it CMSH264DecoderMFT can silently fail inside
    // its D3D / DXVA2 internal paths.
    HRESULT comHr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(comHr) && comHr != RPC_E_CHANGED_MODE) {
        std::cerr << "[VideoDecoder] CoInitializeEx failed: 0x"
                  << std::hex << static_cast<unsigned>(comHr) << std::dec << "\n";
        // Non-fatal — attempt to continue
    }

    // Media Foundation must be initialised per-thread (full init, not LITE)
    HRESULT hr = MFStartup(MF_VERSION, 0);
    if (FAILED(hr)) {
        std::cerr << "[VideoDecoder] MFStartup failed: 0x"
                  << std::hex << static_cast<unsigned>(hr) << std::dec << "\n";
        CoUninitialize();
        return;
    }
    std::cout << "[VideoDecoder] MF+COM initialized on decoder thread\n";

    while (m_running.load(std::memory_order_acquire)) {
        QueuedPacket item;
        {
            std::unique_lock<std::mutex> lock(m_queueLock);
            m_cv.wait_for(lock, std::chrono::milliseconds(50), [&]() {
                return !m_queue.empty() || !m_running.load(std::memory_order_acquire);
            });

            if (!m_running.load(std::memory_order_acquire)) break;
            if (m_queue.empty()) continue;

            item = std::move(m_queue.front());
            m_queue.pop_front();
        }

        processPacket(item);
    }

    MFShutdown();
    CoUninitialize();
}

// ---------------------------------------------------------------------------
// MFT initialisation
// ---------------------------------------------------------------------------

// ---------------------------------------------------------------------------
// MFT initialisation — hardware (AMD VCE / Intel QSV) first, software fallback
// ---------------------------------------------------------------------------

bool VideoDecoder::initMft() {
    if (m_mftReady) return true;
    if (m_width == 0 || m_height == 0) return false;

    shutdownMft();

    // Attempt hardware-accelerated decoder first (AMD VCE, Intel QSV, NVIDIA NVDEC)
    if (tryInitHardwareMft()) return true;

    // Fall back to Windows software decoder
    std::cout << "[VideoDecoder] Hardware MFT unavailable — using software decoder\n";
    return tryInitSoftwareMft();
}

// ---------------------------------------------------------------------------
// Try to obtain an AMD VCE / platform hardware H.264 MFT via MFTEnumEx.
// On an RX 580 (D3D11 driver) this returns the AMD hardware video decoder.
// On Intel, it returns Quick Sync Video. On NVIDIA, NVDEC.
// ---------------------------------------------------------------------------
bool VideoDecoder::tryInitHardwareMft() {
    MFT_REGISTER_TYPE_INFO inType{ MFMediaType_Video, MFVideoFormat_H264 };
    MFT_REGISTER_TYPE_INFO outType{ MFMediaType_Video, MFVideoFormat_NV12 };

    IMFActivate** ppActivate = nullptr;
    UINT32 count = 0;

    HRESULT hr = MFTEnumEx(
        MFT_CATEGORY_VIDEO_DECODER,
        // Hardware flag: only enumerate hardware-accelerated decoders
        MFT_ENUM_FLAG_HARDWARE | MFT_ENUM_FLAG_SORTANDFILTER,
        &inType,
        &outType,
        &ppActivate,
        &count
    );

    if (FAILED(hr) || count == 0 || !ppActivate) {
        if (ppActivate) CoTaskMemFree(ppActivate);
        return false;
    }

    // Pick the first hardware decoder (AMD VCE on RX 580, QSV on Intel, etc.)
    IMFTransform* pMft = nullptr;
    bool activated = false;
    for (UINT32 i = 0; i < count; ++i) {
        if (!activated) {
            // Log friendly name for diagnostics
            WCHAR nameBuf[256] = {};
            UINT32 nameLen = 0;
            if (SUCCEEDED(ppActivate[i]->GetString(MFT_FRIENDLY_NAME_Attribute,
                                                    nameBuf, 256, &nameLen))) {
                char narrow[256] = {};
                WideCharToMultiByte(CP_UTF8, 0, nameBuf, -1, narrow, 255, nullptr, nullptr);
                std::cout << "[VideoDecoder] Hardware MFT candidate: " << narrow << "\n";
            }
            hr = ppActivate[i]->ActivateObject(IID_IMFTransform,
                                               reinterpret_cast<void**>(&pMft));
            if (SUCCEEDED(hr) && pMft) {
                activated = true;
            }
        }
        ppActivate[i]->Release();
    }
    CoTaskMemFree(ppActivate);

    if (!activated || !pMft) return false;

    if (!finishMftInit(pMft, /*isHardware=*/true)) {
        pMft->Release();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Fall back to the Windows built-in software H.264 decoder (CMSH264DecoderMFT).
// Always synchronous CPU decode — safe on all Windows 10/11 systems.
// ---------------------------------------------------------------------------
bool VideoDecoder::tryInitSoftwareMft() {
    IMFTransform* pMft = nullptr;
    HRESULT hr = CoCreateInstance(
        CLSID_CMSH264DecoderMFT,
        nullptr,
        CLSCTX_ALL,
        IID_IMFTransform,
        reinterpret_cast<void**>(&pMft)
    );
    if (FAILED(hr) || !pMft) {
        std::cerr << "[VideoDecoder] CoCreateInstance(CMSH264DecoderMFT) failed: "
                  << std::hex << hr << "\n";
        return false;
    }
    std::cout << "[VideoDecoder] Using Windows software H.264 MFT (CMSH264DecoderMFT)\n";
    if (!finishMftInit(pMft, /*isHardware=*/false)) {
        pMft->Release();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Common MFT configuration: set I/O media types, low-latency attributes, and
// begin streaming.  Called by both tryInitHardwareMft and tryInitSoftwareMft.
// ---------------------------------------------------------------------------
bool VideoDecoder::finishMftInit(IMFTransform* pMft, bool isHardware) {
    m_mft = pMft;
    m_usingHardwareMft = isHardware;

    // ---------- Set input media type (H.264) ----------
    IMFMediaType* pInputType = nullptr;
    MFCreateMediaType(&pInputType);
    pInputType->SetGUID(MF_MT_MAJOR_TYPE, MFMediaType_Video);
    pInputType->SetGUID(MF_MT_SUBTYPE,    MFVideoFormat_H264);
    MFSetAttributeSize(pInputType, MF_MT_FRAME_SIZE, m_width, m_height);
    MFSetAttributeRatio(pInputType, MF_MT_FRAME_RATE, m_frameRate, 1);
    pInputType->SetUINT32(MF_MT_INTERLACE_MODE, MFVideoInterlace_Progressive);

    HRESULT hr = m_mft->SetInputType(0, pInputType, 0);
    pInputType->Release();
    if (FAILED(hr)) {
        std::cerr << "[VideoDecoder] SetInputType failed: 0x" << std::hex << hr << "\n";
        m_mft = nullptr;
        return false;
    }

    // ---------- Enumerate output types, strongly prefer NV12 ----------
    const GUID preferred[] = {
        MFVideoFormat_NV12,
        MFVideoFormat_I420,
        MFVideoFormat_YV12,
        MFVideoFormat_IYUV,
    };

    bool outputSet = false;
    GUID chosenSubtype = GUID_NULL;

    for (const GUID& want : preferred) {
        for (DWORD i = 0; ; ++i) {
            IMFMediaType* pAvailable = nullptr;
            HRESULT enumHr = m_mft->GetOutputAvailableType(0, i, &pAvailable);
            if (FAILED(enumHr) || enumHr == MF_E_NO_MORE_TYPES) break;

            GUID subtype = GUID_NULL;
            pAvailable->GetGUID(MF_MT_SUBTYPE, &subtype);
            bool match = (subtype == want);
            HRESULT setHr = match ? m_mft->SetOutputType(0, pAvailable, 0) : E_FAIL;
            pAvailable->Release();

            if (SUCCEEDED(setHr)) {
                chosenSubtype = want;
                outputSet = true;
                break;
            }
        }
        if (outputSet) break;
    }

    if (!outputSet) {
        // Second pass: accept any format the MFT offers
        for (DWORD i = 0; ; ++i) {
            IMFMediaType* pAvailable = nullptr;
            HRESULT enumHr = m_mft->GetOutputAvailableType(0, i, &pAvailable);
            if (FAILED(enumHr) || enumHr == MF_E_NO_MORE_TYPES) break;
            GUID subtype = GUID_NULL;
            pAvailable->GetGUID(MF_MT_SUBTYPE, &subtype);
            HRESULT setHr = m_mft->SetOutputType(0, pAvailable, 0);
            pAvailable->Release();
            if (SUCCEEDED(setHr)) {
                chosenSubtype = subtype;
                outputSet = true;
                break;
            }
        }
    }

    if (!outputSet) {
        std::cerr << "[VideoDecoder] SetOutputType: no usable output format found\n";
        m_mft = nullptr;
        return false;
    }

    m_outputFourCC = chosenSubtype.Data1;
    std::cout << "[VideoDecoder] Output format: GUID data1=0x"
              << std::hex << chosenSubtype.Data1 << std::dec
              << (chosenSubtype == MFVideoFormat_NV12 ? " (NV12)" :
                  chosenSubtype == MFVideoFormat_I420 ? " (I420)" :
                  chosenSubtype == MFVideoFormat_YV12 ? " (YV12)" :
                  chosenSubtype == MFVideoFormat_YUY2 ? " (YUY2)" : " (other)") << "\n";
    std::cout << "[VideoDecoder] Decoder path: "
              << (isHardware ? "HARDWARE (AMD VCE/QSV/NVDEC)" : "SOFTWARE (CMSH264DecoderMFT)") << "\n";

    // ---------- Low-latency attributes ----------
    {
        IMFAttributes* pAttrs = nullptr;
        if (SUCCEEDED(m_mft->GetAttributes(&pAttrs)) && pAttrs) {
            hr = pAttrs->SetUINT32(MF_LOW_LATENCY, TRUE);
            if (FAILED(hr))
                std::cerr << "[VideoDecoder] MF_LOW_LATENCY set failed (non-fatal): 0x"
                          << std::hex << static_cast<unsigned>(hr) << std::dec << "\n";
            else
                std::cout << "[VideoDecoder] MF_LOW_LATENCY enabled\n";
            pAttrs->Release();
        }
    }

    // CODECAPI_AVLowLatencyMode: disable B-frame look-ahead (software decoder only).
    // Hardware decoders may not expose ICodecAPI; failure is non-fatal.
    {
        static constexpr GUID IID_ICodecAPI_MinGW =
            {0x901db4c7, 0x31ce, 0x41a2, {0x85, 0xdc, 0x8f, 0xa0, 0xbf, 0x41, 0xb8, 0xda}};
        ICodecAPI* pCodecApi = nullptr;
        if (SUCCEEDED(m_mft->QueryInterface(IID_ICodecAPI_MinGW,
                                             reinterpret_cast<void**>(&pCodecApi))) && pCodecApi) {
            VARIANT var{};
            var.vt      = VT_BOOL;
            var.boolVal = VARIANT_TRUE;
            hr = pCodecApi->SetValue(&CODECAPI_AVLowLatencyMode, &var);
            if (SUCCEEDED(hr))
                std::cout << "[VideoDecoder] CODECAPI_AVLowLatencyMode enabled (B-frame buffer disabled)\n";
            pCodecApi->Release();
        }
    }

    hr = m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_BEGIN_STREAMING, 0);
    if (FAILED(hr)) {
        std::cerr << "[VideoDecoder] BEGIN_STREAMING failed: 0x"
                  << std::hex << static_cast<unsigned>(hr) << std::dec << "\n";
        m_mft = nullptr;
        return false;
    }

    hr = m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_START_OF_STREAM, 0);
    if (FAILED(hr)) {
        std::cerr << "[VideoDecoder] START_OF_STREAM failed: 0x"
                  << std::hex << static_cast<unsigned>(hr) << std::dec << "\n";
        m_mft = nullptr;
        return false;
    }

    m_mftReady = true;
    std::cout << "[VideoDecoder] MFT H.264 decoder ready ("
              << m_width << "x" << m_height << " @ " << m_frameRate << " fps)\n";
    return true;
}


void VideoDecoder::shutdownMft() {
    if (m_mft) {
        m_mft->ProcessMessage(MFT_MESSAGE_NOTIFY_END_STREAMING, 0);
        m_mft->Release();
        m_mft = nullptr;
    }
    m_mftReady = false;
}

// ---------------------------------------------------------------------------
// Per-packet processing
// ---------------------------------------------------------------------------

void VideoDecoder::processPacket(QueuedPacket& item) {
    if (item.packet.isConfig()) {
        if (item.packet.payload.size() >= sizeof(protocol::VideoConfigPayload)) {
            protocol::VideoConfigPayload cfg;
            std::memcpy(&cfg, item.packet.payload.data(), sizeof(cfg));

            if (cfg.width > 0 && cfg.height > 0) {
                const bool changed = (m_width != cfg.width || m_height != cfg.height);
                m_width     = cfg.width;
                m_height    = cfg.height;
                if (cfg.frameRate > 0) m_frameRate = cfg.frameRate;

                if (changed) {
                    std::cout << "[VideoDecoder] Reconfiguring decoder to "
                              << m_width << "x" << m_height << " @ " << m_frameRate << " fps\n";
                    shutdownMft();
                    m_mftReady = false;
                    emit resolutionChanged(m_width, m_height);
                }
            }
        }
        return;
    }

    if (m_width == 0 || m_height == 0) return;

    if (!m_mftReady && !initMft()) {
        return;
    }

    const auto nowNs = static_cast<uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(
            std::chrono::steady_clock::now().time_since_epoch()
        ).count()
    );

    const auto& payload = item.packet.payload;
    if (payload.empty()) return;

    // Periodic diagnostic: confirm packets are flowing to the decoder
    {
        static uint64_t pktCount = 0;
        ++pktCount;
        if (pktCount == 1 || pktCount % 60 == 0)
            std::cout << "[VideoDecoder] processPacket #" << pktCount
                      << " payloadBytes=" << payload.size()
                      << " keyframe=" << item.packet.isKeyframe() << "\n";

        // On the first keyframe, dump first 16 bytes to verify Annex B start codes
        if (pktCount == 1 && item.packet.isKeyframe() && payload.size() >= 16) {
            std::cout << "[VideoDecoder] First 16 bytes: ";
            for (int i = 0; i < 16; ++i)
                std::cout << std::hex << std::setw(2) << std::setfill('0')
                          << (static_cast<unsigned>(payload[i]) & 0xFF) << " ";
            std::cout << std::dec << "\n";
            // Annex B should start with 00 00 00 01 (4-byte start code)
            bool hasStartCode = payload.size() >= 4 &&
                                payload[0] == 0 && payload[1] == 0 &&
                                payload[2] == 0 && payload[3] == 1;
            bool hasShortSC = payload.size() >= 3 &&
                              payload[0] == 0 && payload[1] == 0 && payload[2] == 1;
            std::cout << "[VideoDecoder] Start code: "
                      << (hasStartCode ? "4-byte (OK)" :
                          hasShortSC   ? "3-byte (OK)" : "MISSING - not Annex B!") << "\n";
        }
    }


    // ---------- Wrap payload in IMFSample ----------
    IMFSample*      pSample  = nullptr;
    IMFMediaBuffer* pBuffer  = nullptr;

    HRESULT hr = MFCreateMemoryBuffer(static_cast<DWORD>(payload.size()), &pBuffer);
    if (FAILED(hr)) return;

    BYTE* pData = nullptr;
    pBuffer->Lock(&pData, nullptr, nullptr);
    std::memcpy(pData, payload.data(), payload.size());
    pBuffer->Unlock();
    pBuffer->SetCurrentLength(static_cast<DWORD>(payload.size()));

    MFCreateSample(&pSample);
    pSample->AddBuffer(pBuffer);
    pBuffer->Release();

    // Timestamp: use encoder timestamp if available, else 0
    const LONGLONG hnsTimestamp =
        (item.packet.header.timestampNs > 0)
        ? static_cast<LONGLONG>(item.packet.header.timestampNs / 100) // ns → 100ns units
        : 0;
    pSample->SetSampleTime(hnsTimestamp);

    // ---------- Submit to MFT ----------
    hr = m_mft->ProcessInput(0, pSample, 0);
    pSample->Release();

    {
        static bool logged = false;
        if (!logged) {
            logged = true;
            std::cout << "[VideoDecoder] ProcessInput #1: hr=0x"
                      << std::hex << static_cast<unsigned>(hr) << std::dec << "\n";
        }
    }

    if (hr == MF_E_NOTACCEPTING) {
        // MFT is full — drain first, then retry is implicit on next packet
        drainMftOutputs(item.packet.header.frameId,
                        item.packet.payload.size(),
                        item.packet.header.timestampNs,
                        item.transportTimestampNs,
                        nowNs);
        return;
    }

    if (FAILED(hr)) {
        std::cerr << "[VideoDecoder] ProcessInput failed: 0x" << std::hex << static_cast<unsigned>(hr) << std::dec << "\n";
        shutdownMft();
        return;
    }

    drainMftOutputs(item.packet.header.frameId,
                    item.packet.payload.size(),
                    item.packet.header.timestampNs,
                    item.transportTimestampNs,
                    nowNs);
}

// ---------------------------------------------------------------------------
// Drain all available output frames from the MFT
// ---------------------------------------------------------------------------

bool VideoDecoder::drainMftOutputs(uint64_t frameId,
                                    size_t packetBytes,
                                    uint64_t encoderTs,
                                    uint64_t transportTs,
                                    uint64_t decodeTs) {
    int streamChangeRetries = 0;
    while (true) {
        MFT_OUTPUT_STREAM_INFO streamInfo{};
        m_mft->GetOutputStreamInfo(0, &streamInfo);

        MFT_OUTPUT_DATA_BUFFER outputBuffer{};
        outputBuffer.dwStreamID = 0;

        IMFSample*      pOutSample = nullptr;
        IMFMediaBuffer* pOutBuf    = nullptr;

        const bool mftAllocates =
            (streamInfo.dwFlags & MFT_OUTPUT_STREAM_PROVIDES_SAMPLES) ||
            (streamInfo.dwFlags & MFT_OUTPUT_STREAM_CAN_PROVIDE_SAMPLES);

        if (!mftAllocates) {
            // cbSize may be 0 before the MFT has decoded the SPS and knows the
            // frame dimensions. Guard against MFCreateMemoryBuffer(0) = E_INVALIDARG.
            const DWORD nv12Size = m_width * m_height * 3 / 2; // Y plane + UV half-plane
            const DWORD bufSize  = (streamInfo.cbSize > 0) ? streamInfo.cbSize : nv12Size;
            HRESULT bufHr = MFCreateMemoryBuffer(bufSize, &pOutBuf);
            if (FAILED(bufHr) || !pOutBuf) {
                std::cerr << "[VideoDecoder] MFCreateMemoryBuffer(" << bufSize << ") failed: 0x"
                          << std::hex << bufHr << "\n";
                return false;
            }
            MFCreateSample(&pOutSample);
            pOutSample->AddBuffer(pOutBuf);
            pOutBuf->Release();
            outputBuffer.pSample = pOutSample;
        }

        DWORD status = 0;
        HRESULT hr = m_mft->ProcessOutput(0, 1, &outputBuffer, &status);

        {
            static int poLog = 0;
            if (poLog < 5) {
                ++poLog;
                std::cout << "[VideoDecoder] ProcessOutput[" << poLog << "] hr=0x"
                          << std::hex << static_cast<unsigned>(hr) << std::dec
                          << " cbSize=" << streamInfo.cbSize
                          << " flags=0x" << std::hex << streamInfo.dwFlags << std::dec
                          << " mftAlloc=" << mftAllocates << "\n";
            }
        }


        if (hr == MF_E_TRANSFORM_NEED_MORE_INPUT) {
            if (pOutSample) pOutSample->Release();
            return true;
        }

        if (hr == MF_E_TRANSFORM_STREAM_CHANGE) {
            // The decoder parsed the SPS and now knows the exact output format.
            // Do NOT reinitialize the MFT — that would destroy the buffered IDR frame.
            // Just re-enumerate output types, set the new type, then retry ProcessOutput.
            if (pOutSample) { pOutSample->Release(); pOutSample = nullptr; }
            if (outputBuffer.pSample && outputBuffer.pSample != pOutSample)
                outputBuffer.pSample->Release();
            outputBuffer.pSample = nullptr;

            std::cout << "[VideoDecoder] Stream type changed — re-setting output type only\n";

            // Re-enumerate preferred NV12/planar types
            const GUID preferred[] = {
                MFVideoFormat_NV12, MFVideoFormat_I420,
                MFVideoFormat_YV12, MFVideoFormat_IYUV,
            };
            bool typeSet = false;
            for (const GUID& want : preferred) {
                for (DWORD i = 0; ; ++i) {
                    IMFMediaType* pAvail = nullptr;
                    if (FAILED(m_mft->GetOutputAvailableType(0, i, &pAvail)) || !pAvail) break;
                    GUID sub = GUID_NULL;
                    pAvail->GetGUID(MF_MT_SUBTYPE, &sub);
                    bool match = (sub == want);
                    HRESULT setHr = match ? m_mft->SetOutputType(0, pAvail, 0) : E_FAIL;
                    pAvail->Release();
                    if (SUCCEEDED(setHr)) {
                        m_outputFourCC = want.Data1;
                        typeSet = true;
                        break;
                    }
                }
                if (typeSet) break;
            }
            if (!typeSet || ++streamChangeRetries > 3) {
                std::cerr << "[VideoDecoder] STREAM_CHANGE: could not re-set output type\n";
                shutdownMft();
                return false;
            }
            // Loop continues: allocate a fresh buffer and retry ProcessOutput
            continue;
        }


        if (FAILED(hr)) {
            if (pOutSample) pOutSample->Release();
            if (outputBuffer.pSample && outputBuffer.pSample != pOutSample)
                outputBuffer.pSample->Release();
            std::cerr << "[VideoDecoder] ProcessOutput failed: 0x" << std::hex << hr
                      << " (cbSize=" << std::dec << streamInfo.cbSize
                      << " mftAllocates=" << mftAllocates << ")\n";
            shutdownMft();
            return false;
        }


        IMFSample* pResult = outputBuffer.pSample
                             ? outputBuffer.pSample
                             : pOutSample;

        if (pResult) {
            DecodedVideoFrame frame;
            frame.frameId            = frameId;
            frame.packetBytes        = packetBytes;
            frame.width              = m_width;
            frame.height             = m_height;
            frame.encoderTimestampNs = encoderTs;
            frame.transportTimestampNs = transportTs;
            frame.decodeTimestampNs  = decodeTs;
            frame.format             = PixelFormat::NV12;

            if (extractNv12(pResult, m_width, m_height, frame.data)) {
                m_totalDecoded++;
                if (m_totalDecoded == 1)
                    std::cout << "[VideoDecoder] First frame decoded and emitted!\n";
                emit frameReady(frame);
            } else {
                std::cerr << "[VideoDecoder] extractNv12 failed (frame " << m_totalDecoded << ")\n";
            }

            pResult->Release();
        }

        if (pOutSample && pOutSample != outputBuffer.pSample)
            pOutSample->Release();
    }
}

// ---------------------------------------------------------------------------
// Extract raw NV12 bytes from an MF output sample
// ---------------------------------------------------------------------------
// NV12 layout: Y plane (width*height bytes) followed by interleaved UV plane
// (width * height/2 bytes). The GPU pixel shader performs BT.601 YUV→RGB
// conversion, so no CPU colour math is needed here — just a contiguous copy.

bool VideoDecoder::extractNv12(IMFSample* sample,
                                uint32_t width, uint32_t height,
                                std::vector<uint8_t>& out) {
    IMFMediaBuffer* pBuf = nullptr;
    HRESULT hr = sample->ConvertToContiguousBuffer(&pBuf);
    if (FAILED(hr) || !pBuf) {
        std::cerr << "[VideoDecoder] ConvertToContiguousBuffer failed: 0x"
                  << std::hex << hr << "\n";
        return false;
    }

    BYTE*  pData  = nullptr;
    DWORD  curLen = 0;
    hr = pBuf->Lock(&pData, nullptr, &curLen);
    if (FAILED(hr)) {
        std::cerr << "[VideoDecoder] IMFMediaBuffer::Lock failed: 0x"
                  << std::hex << hr << "\n";
        pBuf->Release();
        return false;
    }

    // Expected NV12 size: Y plane + UV half-plane = width * height * 3/2
    const size_t expectedSize = static_cast<size_t>(width) * height * 3 / 2;
    const size_t copySize     = std::min(static_cast<size_t>(curLen), expectedSize);

    out.resize(expectedSize);
    std::memcpy(out.data(), pData, copySize);
    // Zero-fill any trailing bytes if the buffer was smaller than expected
    if (copySize < expectedSize) {
        std::memset(out.data() + copySize, 128, expectedSize - copySize);
    }

    pBuf->Unlock();
    pBuf->Release();
    return true;
}

} // namespace vysorix::decoder
