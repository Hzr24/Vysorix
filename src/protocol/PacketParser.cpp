#include "PacketParser.h"
#include <algorithm>
#include <cstring>

namespace vysorix::protocol {

namespace {
constexpr size_t HEADER_SIZE = sizeof(PacketHeader);
constexpr uint32_t MAX_PAYLOAD_SIZE = 16 * 1024 * 1024; // 16 MB sanity limit
// Compact buffer when readPos exceeds this fraction of the allocated capacity
constexpr size_t COMPACT_THRESHOLD = 64 * 1024; // compact after 64 KB of dead space
} // namespace

PacketParser::PacketParser() {
    m_buffer.reserve(256 * 1024); // Reserve 256 KB upfront to avoid early reallocations
}

void PacketParser::reset() {
    m_buffer.clear();
    m_readPos = 0;
}

void PacketParser::maybeCompact() {
    if (m_readPos == 0) return;
    if (m_readPos < COMPACT_THRESHOLD && m_readPos < m_buffer.size() / 2) return;

    // Shift unread bytes to the front — O(n) but happens rarely
    const size_t unread = m_buffer.size() - m_readPos;
    if (unread > 0) {
        std::memmove(m_buffer.data(), m_buffer.data() + m_readPos, unread);
    }
    m_buffer.resize(unread);
    m_readPos = 0;
}

std::optional<size_t> PacketParser::findMagic(size_t startIndex) const {
    // startIndex is relative to m_readPos
    const size_t absStart = m_readPos + startIndex;
    if (m_buffer.size() < absStart + 4) {
        return std::nullopt;
    }

    const uint8_t m0 = static_cast<uint8_t>(PROTOCOL_MAGIC & 0xFF);
    const uint8_t m1 = static_cast<uint8_t>((PROTOCOL_MAGIC >> 8)  & 0xFF);
    const uint8_t m2 = static_cast<uint8_t>((PROTOCOL_MAGIC >> 16) & 0xFF);
    const uint8_t m3 = static_cast<uint8_t>((PROTOCOL_MAGIC >> 24) & 0xFF);

    for (size_t i = absStart; i + 3 < m_buffer.size(); ++i) {
        if (m_buffer[i] == m0 && m_buffer[i+1] == m1 &&
            m_buffer[i+2] == m2 && m_buffer[i+3] == m3) {
            // Return offset relative to current m_readPos
            return i - m_readPos;
        }
    }
    return std::nullopt;
}

void PacketParser::feedData(
    const uint8_t* data,
    size_t size,
    const std::function<void(Packet&&)>& packetCallback
) {
    if (!data || size == 0) {
        return;
    }

    // Compact if needed before appending new data to keep memory footprint bounded
    maybeCompact();

    m_buffer.insert(m_buffer.end(), data, data + size);

    while (available() >= HEADER_SIZE) {
        const uint8_t* head = m_buffer.data() + m_readPos;

        // Verify 4-byte Magic at read head
        uint32_t magic = 0;
        std::memcpy(&magic, head, sizeof(uint32_t));

        if (magic != PROTOCOL_MAGIC) {
            // Out of sync: scan forward for the next magic sequence
            auto magicOff = findMagic(1); // search starting 1 byte past current head
            if (magicOff.has_value()) {
                m_totalDroppedBytes += *magicOff;
                consume(*magicOff);
            } else {
                // Keep the last 3 bytes in case magic is split across chunks
                size_t dropCount = (available() >= 3) ? available() - 3 : 0;
                m_totalDroppedBytes += dropCount;
                consume(dropCount);
                break;
            }
            continue;
        }

        if (available() < HEADER_SIZE) {
            break;
        }

        PacketHeader header;
        std::memcpy(&header, m_buffer.data() + m_readPos, HEADER_SIZE);

        // Sanity checks on header fields
        if (header.version != PROTOCOL_VERSION || header.payloadSize > MAX_PAYLOAD_SIZE) {
            // Drop 1 byte to attempt re-synchronisation
            m_totalDroppedBytes++;
            consume(1);
            continue;
        }

        const size_t totalPacketSize = HEADER_SIZE + header.payloadSize;
        if (available() < totalPacketSize) {
            // Incomplete packet — wait for more data
            break;
        }

        // Full packet assembled — extract without any byte copies of the header
        Packet packet;
        packet.header = header;
        if (header.payloadSize > 0) {
            packet.payload.resize(header.payloadSize);
            std::memcpy(
                packet.payload.data(),
                m_buffer.data() + m_readPos + HEADER_SIZE,
                header.payloadSize
            );
        }

        consume(totalPacketSize);
        m_totalPacketsParsed++;

        if (packetCallback) {
            packetCallback(std::move(packet));
        }
    }

    // Final compaction pass after processing
    maybeCompact();
}

} // namespace vysorix::protocol
