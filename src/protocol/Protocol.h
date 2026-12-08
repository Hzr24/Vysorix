#pragma once

#include <cstdint>
#include <cstring>
#include <string_view>
#include <span>
#include <vector>
#include <optional>

namespace vysorix::protocol {

// Protocol Magic: "VYSX" (0x56595358)
inline constexpr uint32_t PROTOCOL_MAGIC = 0x56595358;
inline constexpr uint16_t PROTOCOL_VERSION = 1;

enum class PacketType : uint16_t {
    Unknown       = 0x0000,
    VideoConfig   = 0x0001,
    VideoFrame    = 0x0002,
    KeyFrame      = 0x0003,
    Heartbeat     = 0x0004,
    Control       = 0x0005,
    InputEvent    = 0x0006,
    AudioConfig      = 0x0007, // Sent once at stream start and on format changes
    AudioFrame       = 0x0008, // Raw PCM audio payload
    RequestKeyFrame  = 0x0009, // PC → Android: request an immediate IDR keyframe
    SetBitrate       = 0x000A  // PC → Android: dynamically update encoder bitrate
};

namespace PacketFlag {
    inline constexpr uint32_t None      = 0x00000000;
    inline constexpr uint32_t Keyframe  = 0x00000001;
    inline constexpr uint32_t Config    = 0x00000002;
    inline constexpr uint32_t Droppable = 0x00000004;
}

#pragma pack(push, 1)
struct PacketHeader {
    uint32_t magic{PROTOCOL_MAGIC};
    uint16_t version{PROTOCOL_VERSION};
    uint16_t type{static_cast<uint16_t>(PacketType::Unknown)};
    uint32_t flags{PacketFlag::None};
    uint64_t frameId{0};
    uint32_t packetId{0};
    uint64_t timestampNs{0};
    uint32_t payloadSize{0};
};

struct VideoConfigPayload {
    uint32_t width{0};
    uint32_t height{0};
    uint32_t frameRate{60};
    uint32_t bitrate{16000000};
    uint32_t codecId{0}; // 0 = H.264, 1 = H.265
};

struct InputEventPayload {
    uint32_t action{0}; // 0 = DOWN, 1 = UP, 2 = MOVE
    int32_t x{0};
    int32_t y{0};
    uint32_t button{0};
};

// Sent PC → Android to request an immediate IDR sync keyframe.
// cmd = 0x01 means REQUEST_KEYFRAME; reserved bytes ensure 16-byte alignment.
struct ControlPayload {
    uint32_t cmd{0};
    uint32_t reserved0{0};
    uint64_t reserved1{0};
};

// Sent PC → Android to update the encoder's target bitrate without restarting the stream.
struct SetBitratePayload {
    uint32_t bitrateBps{16000000}; // new target bitrate in bits per second
    uint32_t reserved0{0};
    uint64_t reserved1{0};
};

struct AudioConfigPayload {
    uint32_t sampleRate{48000};   // e.g. 48000
    uint16_t channels{2};         // 1 = mono, 2 = stereo
    uint16_t bitsPerSample{16};   // 16 (PCM signed)
    uint64_t reserved{0};         // padding to 16 bytes
};
#pragma pack(pop)

static_assert(sizeof(PacketHeader) == 36, "PacketHeader must be strictly 36 bytes");
static_assert(sizeof(VideoConfigPayload) == 20, "VideoConfigPayload must be 20 bytes");
static_assert(sizeof(InputEventPayload) == 16, "InputEventPayload must be 16 bytes");
static_assert(sizeof(ControlPayload) == 16, "ControlPayload must be 16 bytes");
static_assert(sizeof(AudioConfigPayload) == 16, "AudioConfigPayload must be 16 bytes");
static_assert(sizeof(SetBitratePayload) == 16, "SetBitratePayload must be 16 bytes");

struct Packet {
    PacketHeader header;
    std::vector<uint8_t> payload;

    [[nodiscard]] bool isKeyframe() const noexcept {
        return (header.flags & PacketFlag::Keyframe) != 0 ||
               static_cast<PacketType>(header.type) == PacketType::KeyFrame;
    }

    [[nodiscard]] bool isConfig() const noexcept {
        return (header.flags & PacketFlag::Config) != 0 ||
               static_cast<PacketType>(header.type) == PacketType::VideoConfig;
    }

    [[nodiscard]] bool isAudioConfig() const noexcept {
        return static_cast<PacketType>(header.type) == PacketType::AudioConfig;
    }

    [[nodiscard]] bool isAudioFrame() const noexcept {
        return static_cast<PacketType>(header.type) == PacketType::AudioFrame;
    }

    [[nodiscard]] bool isRequestKeyFrame() const noexcept {
        return static_cast<PacketType>(header.type) == PacketType::RequestKeyFrame;
    }

    [[nodiscard]] bool isSetBitrate() const noexcept {
        return static_cast<PacketType>(header.type) == PacketType::SetBitrate;
    }
};

// Helper: build a RequestKeyFrame control packet (PC → Android).
inline Packet makeRequestKeyFramePacket() {
    Packet p;
    p.header.magic       = PROTOCOL_MAGIC;
    p.header.version     = PROTOCOL_VERSION;
    p.header.type        = static_cast<uint16_t>(PacketType::RequestKeyFrame);
    p.header.flags       = PacketFlag::None;
    p.header.frameId     = 0;
    p.header.packetId    = 0;
    p.header.timestampNs = 0;
    ControlPayload ctrl{};
    ctrl.cmd = 0x01; // REQUEST_KEYFRAME
    p.payload.resize(sizeof(ctrl));
    std::memcpy(p.payload.data(), &ctrl, sizeof(ctrl));
    p.header.payloadSize = static_cast<uint32_t>(p.payload.size());
    return p;
}

// Helper: build a SetBitrate control packet (PC → Android).
inline Packet makeSetBitratePacket(uint32_t bitrateBps) {
    Packet p;
    p.header.magic       = PROTOCOL_MAGIC;
    p.header.version     = PROTOCOL_VERSION;
    p.header.type        = static_cast<uint16_t>(PacketType::SetBitrate);
    p.header.flags       = PacketFlag::None;
    p.header.frameId     = 0;
    p.header.packetId    = 0;
    p.header.timestampNs = 0;
    SetBitratePayload payload{};
    payload.bitrateBps = bitrateBps;
    p.payload.resize(sizeof(payload));
    std::memcpy(p.payload.data(), &payload, sizeof(payload));
    p.header.payloadSize = static_cast<uint32_t>(p.payload.size());
    return p;
}

} // namespace vysorix::protocol
