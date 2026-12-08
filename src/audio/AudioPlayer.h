#pragma once

#include <QThread>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <mutex>
#include <vector>

// Forward-declare WASAPI types to keep this header clean
struct IAudioClient;
struct IAudioRenderClient;

namespace vysorix::audio {

/**
 * WASAPI-based PCM audio playback thread.
 *
 * Usage:
 *   AudioPlayer player;
 *   player.configure(48000, 2, 16);  // called when AudioConfig packet arrives
 *   player.start();                  // starts WASAPI render loop
 *   player.enqueueAudio(pcm, bytes); // called per AudioFrame packet
 *   player.stop();                   // stops render loop
 *
 * Thread safety: enqueueAudio() is safe to call from any thread.
 */
class AudioPlayer : public QThread {
    Q_OBJECT

public:
    explicit AudioPlayer(QObject* parent = nullptr);
    ~AudioPlayer() override;

    // Configure PCM format — call before start() or when AudioConfig packet arrives.
    // Safe to call before WASAPI is initialized; configuration is applied on next start.
    void configure(uint32_t sampleRate, uint32_t channels, uint32_t bitsPerSample);

    // Enqueue raw PCM bytes for playback. Thread-safe, non-blocking.
    // Excess data beyond the ring buffer capacity is silently discarded to prevent
    // audio from lagging behind when the PC is temporarily slow.
    void enqueueAudio(const uint8_t* pcm, size_t bytes);

    // Stop the render thread and release WASAPI resources.
    void stop();

protected:
    void run() override;

private:
    static constexpr size_t RING_CAPACITY = 48000 * 2 * 2 * 2; // ~2 sec at 48kHz stereo 16-bit

    std::atomic<bool>  m_running{false};
    std::mutex         m_ringMtx;
    std::condition_variable m_ringCv;

    // Ring buffer
    std::vector<uint8_t> m_ring;
    size_t m_writePos{0};
    size_t m_readPos{0};
    size_t m_available{0};

    // Audio format (set by configure())
    uint32_t m_sampleRate{48000};
    uint32_t m_channels{2};
    uint32_t m_bitsPerSample{16};
    bool     m_configured{false};

    // WASAPI state (owned by run() thread)
    IAudioClient*       m_audioClient{nullptr};
    IAudioRenderClient* m_renderClient{nullptr};

    bool initWasapi();
    void shutdownWasapi();

    // Read up to 'bytes' from the ring buffer into 'dst'. Returns bytes actually read.
    size_t ringRead(uint8_t* dst, size_t bytes);
};

} // namespace vysorix::audio
