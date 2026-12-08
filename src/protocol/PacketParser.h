#pragma once

#include "Protocol.h"
#include <vector>
#include <cstdint>
#include <optional>
#include <functional>

namespace vysorix::protocol {

class PacketParser {
public:
    PacketParser();
    ~PacketParser() = default;

    // Resets internal parser buffers
    void reset();

    // Feeds incoming raw stream bytes and extracts all complete packets
    void feedData(const uint8_t* data, size_t size, const std::function<void(Packet&&)>& packetCallback);

    // Convenience feed for vector/span
    void feedData(const std::vector<uint8_t>& data, const std::function<void(Packet&&)>& packetCallback) {
        feedData(data.data(), data.size(), packetCallback);
    }

    // Number of bytes currently buffered (unread)
    [[nodiscard]] size_t bufferSize() const noexcept {
        return m_buffer.size() - m_readPos;
    }

    [[nodiscard]] uint64_t totalPacketsParsed() const noexcept {
        return m_totalPacketsParsed;
    }

    [[nodiscard]] uint64_t totalDroppedBytes() const noexcept {
        return m_totalDroppedBytes;
    }

private:
    std::vector<uint8_t> m_buffer;
    // m_readPos tracks current read head — avoids O(n) erase-at-front.
    // Buffer is compacted when readPos > half the allocation.
    size_t m_readPos{0};

    uint64_t m_totalPacketsParsed{0};
    uint64_t m_totalDroppedBytes{0};

    // Returns the number of unread bytes currently in the buffer
    [[nodiscard]] size_t available() const noexcept {
        return m_buffer.size() - m_readPos;
    }

    // Advances read position by n, accumulating dropped bytes
    void consume(size_t n) noexcept {
        m_readPos += n;
    }

    // Compacts the buffer (copies unread tail to front) if >50% is dead space
    void maybeCompact();

    // Searches buffer[startIndex..] for the 4-byte magic signature
    [[nodiscard]] std::optional<size_t> findMagic(size_t startIndex = 0) const;
};

} // namespace vysorix::protocol
