#include "LatencyTracker.h"
#include <numeric>

namespace vysorix::perf {

LatencyTracker::LatencyTracker() = default;

void LatencyTracker::recordFrame(
    uint64_t encoderTimestampNs,
    uint64_t transportTimestampNs,
    uint64_t decodeTimestampNs,
    uint64_t renderTimestampNs,
    size_t packetBytes
) {
    (void)encoderTimestampNs;
    auto now = std::chrono::steady_clock::now();
    std::lock_guard<std::mutex> lock(m_mutex);

    m_totalFramesRendered.fetch_add(1, std::memory_order_relaxed);

    m_frameTimestamps.push_back(now);
    m_byteSamples.emplace_back(now, packetBytes);

    // Prune entries older than 1 second
    auto oneSecondAgo = now - std::chrono::seconds(1);
    while (!m_frameTimestamps.empty() && m_frameTimestamps.front() < oneSecondAgo) {
        m_frameTimestamps.pop_front();
    }
    while (!m_byteSamples.empty() && m_byteSamples.front().first < oneSecondAgo) {
        m_byteSamples.pop_front();
    }

    LatencySample sample{};
    if (decodeTimestampNs >= transportTimestampNs) {
        sample.decodeMs = (decodeTimestampNs - transportTimestampNs) / 1'000'000.0;
    }
    if (renderTimestampNs >= decodeTimestampNs) {
        sample.renderMs = (renderTimestampNs - decodeTimestampNs) / 1'000'000.0;
    }
    // PC pipeline latency: from network packet arrival to frame presented on display
    if (renderTimestampNs >= transportTimestampNs) {
        sample.totalMs = (renderTimestampNs - transportTimestampNs) / 1'000'000.0;
    }

    m_latencyHistory.push_back(sample);
    if (m_latencyHistory.size() > 60) {
        m_latencyHistory.pop_front();
    }
}

void LatencyTracker::recordDroppedFrame() {
    m_totalFramesDropped.fetch_add(1, std::memory_order_relaxed);
}

double LatencyTracker::currentFps() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_frameTimestamps.size() < 2) {
        return static_cast<double>(m_frameTimestamps.size());
    }

    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(
        m_frameTimestamps.back() - m_frameTimestamps.front()
    ).count();

    if (duration <= 0) return 0.0;
    return (static_cast<double>(m_frameTimestamps.size() - 1) * 1000.0) / duration;
}

double LatencyTracker::currentBitrateMbps() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_byteSamples.empty()) return 0.0;

    uint64_t totalBytes = 0;
    for (const auto& sample : m_byteSamples) {
        totalBytes += sample.second;
    }

    auto duration = std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::steady_clock::now() - m_byteSamples.front().first
    ).count();

    if (duration <= 0) return 0.0;
    double seconds = duration / 1000.0;
    return (totalBytes * 8.0) / (seconds * 1'000'000.0);
}

LatencySample LatencyTracker::currentLatency() {
    std::lock_guard<std::mutex> lock(m_mutex);
    if (m_latencyHistory.empty()) {
        return LatencySample{};
    }

    LatencySample avg{};
    for (const auto& s : m_latencyHistory) {
        avg.transportMs += s.transportMs;
        avg.decodeMs += s.decodeMs;
        avg.renderMs += s.renderMs;
        avg.totalMs += s.totalMs;
    }

    double count = static_cast<double>(m_latencyHistory.size());
    avg.transportMs /= count;
    avg.decodeMs /= count;
    avg.renderMs /= count;
    avg.totalMs /= count;
    return avg;
}

} // namespace vysorix::perf
