#include "protocol/PacketParser.h"
#include "protocol/Protocol.h"
#include <cassert>
#include <iostream>
#include <vector>

using namespace vysorix::protocol;

void testSinglePacketParsing() {
    std::cout << "[TEST] testSinglePacketParsing..." << std::endl;

    PacketParser parser;
    std::vector<Packet> received;

    // Construct valid packet
    std::vector<uint8_t> payload = {0x00, 0x00, 0x00, 0x01, 0x67, 0x42, 0x00, 0x28};
    PacketHeader hdr;
    hdr.magic = PROTOCOL_MAGIC;
    hdr.version = PROTOCOL_VERSION;
    hdr.type = static_cast<uint16_t>(PacketType::KeyFrame);
    hdr.flags = PacketFlag::Keyframe;
    hdr.frameId = 100;
    hdr.packetId = 1;
    hdr.timestampNs = 999999;
    hdr.payloadSize = static_cast<uint32_t>(payload.size());

    std::vector<uint8_t> rawPacket(sizeof(PacketHeader) + payload.size());
    std::memcpy(rawPacket.data(), &hdr, sizeof(PacketHeader));
    std::memcpy(rawPacket.data() + sizeof(PacketHeader), payload.data(), payload.size());

    parser.feedData(rawPacket.data(), rawPacket.size(), [&](Packet&& pkt) {
        received.push_back(std::move(pkt));
    });

    assert(received.size() == 1);
    assert(received[0].header.magic == PROTOCOL_MAGIC);
    assert(received[0].header.frameId == 100);
    assert(received[0].header.type == static_cast<uint16_t>(PacketType::KeyFrame));
    assert(received[0].payload == payload);
    assert(received[0].isKeyframe());

    std::cout << "  -> PASSED" << std::endl;
}

void testFragmentedStreamParsing() {
    std::cout << "[TEST] testFragmentedStreamParsing..." << std::endl;

    PacketParser parser;
    std::vector<Packet> received;

    std::vector<uint8_t> payload = {1, 2, 3, 4, 5, 6, 7, 8, 9, 10};
    PacketHeader hdr;
    hdr.magic = PROTOCOL_MAGIC;
    hdr.version = PROTOCOL_VERSION;
    hdr.type = static_cast<uint16_t>(PacketType::VideoFrame);
    hdr.flags = PacketFlag::None;
    hdr.frameId = 200;
    hdr.packetId = 0;
    hdr.timestampNs = 888888;
    hdr.payloadSize = static_cast<uint32_t>(payload.size());

    std::vector<uint8_t> rawPacket(sizeof(PacketHeader) + payload.size());
    std::memcpy(rawPacket.data(), &hdr, sizeof(PacketHeader));
    std::memcpy(rawPacket.data() + sizeof(PacketHeader), payload.data(), payload.size());

    // Feed 1 byte at a time to test fragmentation resilience
    for (uint8_t byte : rawPacket) {
        parser.feedData(&byte, 1, [&](Packet&& pkt) {
            received.push_back(std::move(pkt));
        });
    }

    assert(received.size() == 1);
    assert(received[0].header.frameId == 200);
    assert(received[0].payload == payload);

    std::cout << "  -> PASSED" << std::endl;
}

void testGarbageRecovery() {
    std::cout << "[TEST] testGarbageRecovery..." << std::endl;

    PacketParser parser;
    std::vector<Packet> received;

    std::vector<uint8_t> stream;
    // Prefix with 50 bytes of garbage noise
    for (int i = 0; i < 50; ++i) {
        stream.push_back(static_cast<uint8_t>(i ^ 0xAA));
    }

    // Append valid packet
    std::vector<uint8_t> payload = {0xDE, 0xAD, 0xBE, 0xEF};
    PacketHeader hdr;
    hdr.magic = PROTOCOL_MAGIC;
    hdr.version = PROTOCOL_VERSION;
    hdr.type = static_cast<uint16_t>(PacketType::Heartbeat);
    hdr.flags = PacketFlag::None;
    hdr.frameId = 300;
    hdr.payloadSize = static_cast<uint32_t>(payload.size());

    size_t offset = stream.size();
    stream.resize(offset + sizeof(PacketHeader) + payload.size());
    std::memcpy(stream.data() + offset, &hdr, sizeof(PacketHeader));
    std::memcpy(stream.data() + offset + sizeof(PacketHeader), payload.data(), payload.size());

    parser.feedData(stream.data(), stream.size(), [&](Packet&& pkt) {
        received.push_back(std::move(pkt));
    });

    assert(received.size() == 1);
    assert(received[0].header.frameId == 300);
    assert(received[0].payload == payload);
    assert(parser.totalDroppedBytes() >= 50);

    std::cout << "  Dropped " << parser.totalDroppedBytes() << " noise bytes and successfully recovered packet." << std::endl;
    std::cout << "  -> PASSED" << std::endl;
}

int main() {
    std::cout << "=== Running Packet Protocol Tests ===" << std::endl;
    testSinglePacketParsing();
    testFragmentedStreamParsing();
    testGarbageRecovery();
    std::cout << "=== All Packet Protocol Tests Passed! ===" << std::endl;
    return 0;
}
