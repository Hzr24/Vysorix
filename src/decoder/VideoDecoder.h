#pragma once

#include "protocol/Protocol.h"
#include <QThread>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <condition_variable>
#include <vector>

// Forward-declare MFT types to avoid pulling Windows headers into every TU
struct IMFTransform;
struct IMFSample;

namespace vysorix::decoder {

enum class PixelFormat { NV12, BGRA };

struct DecodedVideoFrame {
    std::vector<uint8_t> data; // Raw pixel data: NV12 (Y plane then interleaved UV plane)
    PixelFormat           format{PixelFormat::NV12};
    uint32_t width{0};
    uint32_t height{0};
    uint64_t frameId{0};
    size_t packetBytes{0};
    uint64_t encoderTimestampNs{0};
    uint64_t transportTimestampNs{0};
    uint64_t decodeTimestampNs{0};
};

class VideoDecoder : public QThread {
    Q_OBJECT

public:
    explicit VideoDecoder(QObject* parent = nullptr);
    ~VideoDecoder() override;

    // Configures video dimensions and codec; re-initialises MFT if dimensions changed
    void configure(uint32_t width, uint32_t height, uint32_t frameRate);

    // Enqueues an incoming protocol packet (enforces NEW FRAME > OLD FRAME)
    void enqueuePacket(protocol::Packet&& packet, uint64_t transportTimestampNs);

    // Stops decoder worker thread
    void stop();

    [[nodiscard]] uint64_t totalFramesDecoded() const noexcept { return m_totalDecoded; }
    [[nodiscard]] uint64_t totalFramesDropped() const noexcept { return m_totalDropped; }

signals:
    void frameReady(const vysorix::decoder::DecodedVideoFrame& frame);
    void resolutionChanged(uint32_t width, uint32_t height);
    // Emitted when the decoder detects persistent queue backlog.
    // MirrorWindow connects this to send a RequestKeyFrame packet to the phone,
    // so the Android encoder emits a fresh IDR instantly and decoder can resync.
    void requestRemoteKeyFrame();

protected:
    void run() override;

private:
    struct QueuedPacket {
        protocol::Packet packet;
        uint64_t transportTimestampNs{0};
    };

    std::atomic<bool> m_running{false};
    std::mutex m_queueLock;
    std::condition_variable m_cv;
    std::deque<QueuedPacket> m_queue;

    uint32_t m_width{0};
    uint32_t m_height{0};
    uint32_t m_frameRate{60};

    uint64_t m_totalDecoded{0};
    uint64_t m_totalDropped{0};

    // MFT H.264 decoder state (owned by the decoder thread)
    IMFTransform* m_mft{nullptr};
    bool          m_mftReady{false};
    bool          m_usingHardwareMft{false}; // true = AMD VCE / Intel QSV / NVIDIA NVDEC
    uint32_t      m_outputFourCC{0}; // Data1 of chosen output subtype GUID (0x3231564e=NV12)

    // Throttle requestRemoteKeyFrame to at most once per second
    std::chrono::steady_clock::time_point m_lastKeyFrameRequestTime{};

    // Initialise / reinitialise the MFT for the current m_width/m_height.
    // Returns true on success. Tries hardware VCE first, falls back to software.
    bool initMft();
    bool tryInitHardwareMft();  // AMD VCE / platform hardware decoder
    bool tryInitSoftwareMft();  // CLSID_CMSH264DecoderMFT (software fallback)
    bool finishMftInit(IMFTransform* mft, bool isHardware);
    void shutdownMft();

    // Submit one NAL-unit payload and drain all output frames
    void processPacket(QueuedPacket& item);
    bool drainMftOutputs(uint64_t frameId,
                         size_t packetBytes,
                         uint64_t encoderTs,
                         uint64_t transportTs,
                         uint64_t decodeTs);

    // Extract raw NV12 bytes from an MF sample into a contiguous buffer
    bool extractNv12(IMFSample* sample,
                     uint32_t width, uint32_t height,
                     std::vector<uint8_t>& out);
};

} // namespace vysorix::decoder
