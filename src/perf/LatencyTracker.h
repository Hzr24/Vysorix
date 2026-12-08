#pragma once

#include <cstdint>
#include <chrono>
#include <atomic>
#include <deque>
#include <mutex>

namespace vysorix::perf {

struct LatencySample {
    double transportMs{0.0};
    double decodeMs{0.0};
    double renderMs{0.0};
    double totalMs{0.0};
};

class LatencyTracker {
public:
    LatencyTracker();
    ~LatencyTracker() = default;

    // Records a completed pipeline frame
    void recordFrame(
        uint64_t encoderTimestampNs,
        uint64_t transportTimestampNs,
        uint64_t decodeTimestampNs,
        uint64_t renderTimestampNs,
        size_t packetBytes
    );

    // Records dropped frame
    void recordDroppedFrame();

    // Returns calculated moving metrics
    [[nodiscard]] double currentFps();
    [[nodiscard]] double currentBitrateMbps();
    [[nodiscard]] LatencySample currentLatency();
    [[nodiscard]] uint64_t totalFramesRendered() const noexcept {
        return m_totalFramesRendered.load(std::memory_order_relaxed);
    }
    [[nodiscard]] uint64_t totalFramesDropped() const noexcept {
        return m_totalFramesDropped.load(std::memory_order_relaxed);
    }

private:
    std::mutex m_mutex;
    std::deque<std::chrono::steady_clock::time_point> m_frameTimestamps;
    std::deque<std::pair<std::chrono::steady_clock::time_point, size_t>> m_byteSamples;
    std::deque<LatencySample> m_latencyHistory;

    std::atomic<uint64_t> m_totalFramesRendered{0};
    std::atomic<uint64_t> m_totalFramesDropped{0};
};

} // namespace vysorix::perf
