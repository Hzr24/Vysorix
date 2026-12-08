#include "decoder/VideoDecoder.h"
#include "perf/LatencyTracker.h"
#include "protocol/Protocol.h"
#include <cassert>
#include <chrono>
#include <iostream>
#include <thread>
#include <vector>

using namespace vysorix;

void testLatencyTrackerCalculations() {
    std::cout << "[TEST] testLatencyTrackerCalculations..." << std::endl;

    perf::LatencyTracker tracker;

    // Simulate 30 frames arriving at 60 FPS (16.6ms intervals)
    uint64_t baseNs = 1'000'000'000ULL;
    for (int i = 0; i < 30; ++i) {
        uint64_t encoderNs = baseNs + (i * 16'666'666ULL);
        uint64_t transportNs = encoderNs + 2'000'000ULL; // 2ms transport
        uint64_t decodeNs = transportNs + 3'000'000ULL;   // 3ms decode
        uint64_t renderNs = decodeNs + 1'000'000ULL;      // 1ms render

        tracker.recordFrame(encoderNs, transportNs, decodeNs, renderNs, 16384);
        std::this_thread::sleep_for(std::chrono::milliseconds(5));
    }

    assert(tracker.totalFramesRendered() == 30);
    assert(tracker.totalFramesDropped() == 0);

    auto latency = tracker.currentLatency();
    std::cout << "  Calculated Latency: Transport=" << latency.transportMs 
              << "ms, Decode=" << latency.decodeMs 
              << "ms, Render=" << latency.renderMs 
              << "ms, Total=" << latency.totalMs << "ms" << std::endl;

    assert(latency.transportMs >= 1.9 && latency.transportMs <= 2.1);
    assert(latency.decodeMs >= 2.9 && latency.decodeMs <= 3.1);
    assert(latency.renderMs >= 0.9 && latency.renderMs <= 1.1);
    assert(latency.totalMs >= 5.9 && latency.totalMs <= 6.1);

    tracker.recordDroppedFrame();
    assert(tracker.totalFramesDropped() == 1);

    std::cout << "  -> PASSED" << std::endl;
}

void testVideoDecoderQueuePolicy() {
    std::cout << "[TEST] testVideoDecoderQueuePolicy..." << std::endl;

    decoder::VideoDecoder decoder;
    decoder.configure(720, 1280, 60);

    // Enqueue 5 frames without starting thread yet to test queue pruning policy
    for (int i = 1; i <= 5; ++i) {
        protocol::Packet pkt;
        pkt.header.magic = protocol::PROTOCOL_MAGIC;
        pkt.header.version = protocol::PROTOCOL_VERSION;
        pkt.header.frameId = i;
        pkt.header.type = static_cast<uint16_t>(protocol::PacketType::VideoFrame);
        pkt.header.flags = protocol::PacketFlag::None;
        pkt.header.timestampNs = i * 16000000ULL;
        pkt.header.payloadSize = 100;
        pkt.payload.resize(100, 0xAA);

        decoder.enqueuePacket(std::move(pkt), i * 16000000ULL + 1000000);
    }

    // Since queue max threshold is 2, 3 older non-keyframes must be dropped: NEW FRAME > OLD FRAME
    assert(decoder.totalFramesDropped() >= 3);
    std::cout << "  Verified NEW FRAME > OLD FRAME: dropped " << decoder.totalFramesDropped() << " stale frames." << std::endl;

    std::cout << "  -> PASSED" << std::endl;
}

int main() {
    std::cout << "=== Running Pipeline & Latency Tests ===" << std::endl;
    testLatencyTrackerCalculations();
    testVideoDecoderQueuePolicy();
    std::cout << "=== All Pipeline Tests Passed! ===" << std::endl;
    return 0;
}
