#include "AudioPlayer.h"

#include <windows.h>
#include <mmdeviceapi.h>
#include <audioclient.h>
#include <iostream>
#include <cstring>
#include <thread>
#include <chrono>

// WASAPI convenience macros
#define SAFE_RELEASE(p) do { if (p) { (p)->Release(); (p) = nullptr; } } while (0)

// REFERENCE_TIME units: 100-nanosecond intervals
static constexpr REFERENCE_TIME REFTIMES_PER_SEC     = 10000000LL;
static constexpr REFERENCE_TIME BUFFER_DURATION_HNSEC = REFTIMES_PER_SEC / 50; // 20ms — minimal hardware delay
                                                                                 // (down from 100ms; saves ~80ms A/V lag)

namespace vysorix::audio {

AudioPlayer::AudioPlayer(QObject* parent)
    : QThread(parent)
    , m_ring(RING_CAPACITY, 0) {
}

AudioPlayer::~AudioPlayer() {
    stop();
    wait();
    shutdownWasapi();
}

void AudioPlayer::configure(uint32_t sampleRate, uint32_t channels, uint32_t bitsPerSample) {
    std::lock_guard<std::mutex> lk(m_ringMtx);
    m_sampleRate    = sampleRate;
    m_channels      = channels;
    m_bitsPerSample = bitsPerSample;
    m_configured    = true;
}

void AudioPlayer::enqueueAudio(const uint8_t* pcm, size_t bytes) {
    if (!pcm || bytes == 0) return;
    std::lock_guard<std::mutex> lk(m_ringMtx);

    // Latency cap: never allow more than 40 ms of audio to sit buffered.
    // At 48 kHz stereo 16-bit: 40ms = 48000 * 2ch * 2B * 40/1000 = 7680 bytes.
    // If we exceed this, drop the OLDEST samples so audio stays locked to the
    // live stream rather than playing historical data from a Wi-Fi stall.
    // scrcpy applies the same pattern: latest audio wins, old audio is discarded.
    constexpr size_t MAX_AUDIO_LATENCY_BYTES = 48000 * 2 * 2 * 40 / 1000; // 7680 bytes = 40ms
    if (m_available > MAX_AUDIO_LATENCY_BYTES) {
        const size_t excess = m_available - MAX_AUDIO_LATENCY_BYTES;
        m_readPos  = (m_readPos + excess) % RING_CAPACITY;
        m_available -= excess;
    }

    // Drop oldest data if ring is too full to avoid latency creep
    const size_t free = RING_CAPACITY - m_available;
    size_t toWrite = bytes;
    if (toWrite > free) {
        // Drop oldest bytes to make room (sacrifices old audio, not new)
        size_t toDrop = toWrite - free;
        m_readPos = (m_readPos + toDrop) % RING_CAPACITY;
        m_available = (m_available > toDrop) ? m_available - toDrop : 0;
    }
    toWrite = std::min(toWrite, RING_CAPACITY);

    // Write in one or two chunks (wrap-around)
    size_t firstChunk = std::min(toWrite, RING_CAPACITY - m_writePos);
    std::memcpy(m_ring.data() + m_writePos, pcm, firstChunk);
    if (toWrite > firstChunk) {
        std::memcpy(m_ring.data(), pcm + firstChunk, toWrite - firstChunk);
    }
    m_writePos = (m_writePos + toWrite) % RING_CAPACITY;
    m_available += toWrite;

    m_ringCv.notify_one();
}

size_t AudioPlayer::ringRead(uint8_t* dst, size_t bytes) {
    // Called with m_ringMtx held
    size_t toRead = std::min(bytes, m_available);
    if (toRead == 0) return 0;

    size_t firstChunk = std::min(toRead, RING_CAPACITY - m_readPos);
    std::memcpy(dst, m_ring.data() + m_readPos, firstChunk);
    if (toRead > firstChunk) {
        std::memcpy(dst + firstChunk, m_ring.data(), toRead - firstChunk);
    }
    m_readPos = (m_readPos + toRead) % RING_CAPACITY;
    m_available -= toRead;
    return toRead;
}

void AudioPlayer::stop() {
    m_running.store(false, std::memory_order_release);
    m_ringCv.notify_all();
}

void AudioPlayer::run() {
    m_running.store(true, std::memory_order_release);

    if (!initWasapi()) {
        std::cerr << "[AudioPlayer] WASAPI init failed — audio playback disabled\n";
        return;
    }

    HRESULT hr = m_audioClient->Start();
    if (FAILED(hr)) {
        std::cerr << "[AudioPlayer] IAudioClient::Start failed: 0x" << std::hex << hr << "\n";
        shutdownWasapi();
        return;
    }

    std::cout << "[AudioPlayer] WASAPI render loop started (" << m_sampleRate << " Hz, "
              << m_channels << " ch, " << m_bitsPerSample << "-bit)\n";

    const uint32_t frameSize = m_channels * (m_bitsPerSample / 8);
    std::vector<uint8_t> localBuf(4096 * frameSize);

    UINT32 bufFrameCount = 0;
    m_audioClient->GetBufferSize(&bufFrameCount);

    while (m_running.load(std::memory_order_acquire)) {
        UINT32 padding = 0;
        hr = m_audioClient->GetCurrentPadding(&padding);
        if (FAILED(hr)) {
            if (hr == AUDCLNT_E_DEVICE_INVALIDATED) {
                // Earphones were unplugged/replugged — reinitialise on the new default device
                std::cout << "[AudioPlayer] Device invalidated (headphone change) — reinitialising\n";
                shutdownWasapi();
                if (!initWasapi()) {
                    std::cerr << "[AudioPlayer] Reinit failed after device change\n";
                    return;
                }
                m_audioClient->Start();
                m_audioClient->GetBufferSize(&bufFrameCount);
                continue;
            }
            break;
        }

        UINT32 framesAvailable = bufFrameCount - padding;
        if (framesAvailable == 0) {
            // Buffer full — sleep for ~half the buffer duration
            std::this_thread::sleep_for(std::chrono::milliseconds(5));
            continue;
        }

        BYTE* pData = nullptr;
        hr = m_renderClient->GetBuffer(framesAvailable, &pData);
        if (FAILED(hr)) break;

        const size_t bytesNeeded = static_cast<size_t>(framesAvailable) * frameSize;
        if (localBuf.size() < bytesNeeded) localBuf.resize(bytesNeeded);

        size_t bytesRead = 0;
        {
            std::unique_lock<std::mutex> lk(m_ringMtx);
            // Wait up to 20ms for audio data; if none arrives, output silence
            m_ringCv.wait_for(lk, std::chrono::milliseconds(20), [&]{
                return m_available >= bytesNeeded || !m_running.load(std::memory_order_acquire);
            });
            bytesRead = ringRead(localBuf.data(), bytesNeeded);
        }

        if (bytesRead > 0) {
            std::memcpy(pData, localBuf.data(), bytesRead);
        }
        // Zero-fill any unwritten frames (silence)
        if (bytesRead < bytesNeeded) {
            std::memset(pData + bytesRead, 0, bytesNeeded - bytesRead);
        }

        DWORD flags = 0;
        m_renderClient->ReleaseBuffer(framesAvailable, flags);
    }

    m_audioClient->Stop();
    shutdownWasapi();
    std::cout << "[AudioPlayer] WASAPI render loop stopped\n";
}

bool AudioPlayer::initWasapi() {
    // Ensure COM is initialised on this thread
    HRESULT hr = CoInitializeEx(nullptr, COINIT_MULTITHREADED);
    if (FAILED(hr) && hr != RPC_E_CHANGED_MODE) {
        std::cerr << "[AudioPlayer] CoInitializeEx failed: 0x" << std::hex << hr << "\n";
        return false;
    }

    IMMDeviceEnumerator* pEnum = nullptr;
    hr = CoCreateInstance(
        __uuidof(MMDeviceEnumerator), nullptr, CLSCTX_ALL,
        __uuidof(IMMDeviceEnumerator), reinterpret_cast<void**>(&pEnum)
    );
    if (FAILED(hr) || !pEnum) {
        std::cerr << "[AudioPlayer] CoCreateInstance(MMDeviceEnumerator) failed: 0x" << std::hex << hr << "\n";
        CoUninitialize();
        return false;
    }

    IMMDevice* pDevice = nullptr;
    hr = pEnum->GetDefaultAudioEndpoint(eRender, eMultimedia, &pDevice);
    pEnum->Release();
    if (FAILED(hr) || !pDevice) {
        std::cerr << "[AudioPlayer] GetDefaultAudioEndpoint failed: 0x" << std::hex << hr << "\n";
        CoUninitialize();
        return false;
    }

    hr = pDevice->Activate(__uuidof(IAudioClient), CLSCTX_ALL, nullptr,
                            reinterpret_cast<void**>(&m_audioClient));
    pDevice->Release();
    if (FAILED(hr) || !m_audioClient) {
        std::cerr << "[AudioPlayer] IAudioClient activation failed: 0x" << std::hex << hr << "\n";
        CoUninitialize();
        return false;
    }

    // Build WAVEFORMATEX matching the phone's PCM stream
    WAVEFORMATEX wfx{};
    wfx.wFormatTag      = WAVE_FORMAT_PCM;
    wfx.nChannels       = static_cast<WORD>(m_channels);
    wfx.nSamplesPerSec  = m_sampleRate;
    wfx.wBitsPerSample  = static_cast<WORD>(m_bitsPerSample);
    wfx.nBlockAlign     = wfx.nChannels * (wfx.wBitsPerSample / 8);
    wfx.nAvgBytesPerSec = wfx.nSamplesPerSec * wfx.nBlockAlign;
    wfx.cbSize          = 0;

    hr = m_audioClient->Initialize(
        AUDCLNT_SHAREMODE_SHARED,
        AUDCLNT_STREAMFLAGS_AUTOCONVERTPCM | AUDCLNT_STREAMFLAGS_SRC_DEFAULT_QUALITY,
        BUFFER_DURATION_HNSEC,
        0,
        &wfx,
        nullptr
    );
    if (FAILED(hr)) {
        std::cerr << "[AudioPlayer] IAudioClient::Initialize failed: 0x" << std::hex << hr << "\n";
        SAFE_RELEASE(m_audioClient);
        CoUninitialize();
        return false;
    }

    hr = m_audioClient->GetService(__uuidof(IAudioRenderClient),
                                    reinterpret_cast<void**>(&m_renderClient));
    if (FAILED(hr) || !m_renderClient) {
        std::cerr << "[AudioPlayer] GetService(IAudioRenderClient) failed: 0x" << std::hex << hr << "\n";
        SAFE_RELEASE(m_audioClient);
        CoUninitialize();
        return false;
    }

    return true;
}

void AudioPlayer::shutdownWasapi() {
    SAFE_RELEASE(m_renderClient);
    SAFE_RELEASE(m_audioClient);
    CoUninitialize();
}

} // namespace vysorix::audio
