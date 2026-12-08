#pragma once

#include "core/Device.h"
#include <optional>
#include <string>
#include <string_view>
#include <vector>

namespace vysorix::adb {

class AdbParser {
public:
    // Parses a single line from 'adb devices -l' or 'host:devices-l'
    [[nodiscard]] static std::optional<core::Device> parseDeviceLine(std::string_view line);

    // Parses complete multiline output from 'adb devices -l' or ADB server response
    [[nodiscard]] static std::vector<core::Device> parseDeviceList(std::string_view output);

    // Formats a 4-character hex length prefix required by ADB protocol (e.g. 12 -> "000c")
    [[nodiscard]] static std::string formatAdbLength(size_t length);

    // Parses a 4-character hex length prefix (e.g. "002B" -> 43). Returns std::nullopt if invalid hex.
    [[nodiscard]] static std::optional<size_t> parseAdbLength(std::string_view hex4);

    // Extracts the next complete packet from an ADB stream buffer.
    // If buffer contains a full packet (4-byte hex header + payload), extracts payload and consumes bytes from buffer.
    // Returns std::nullopt if buffer does not yet contain a complete packet.
    [[nodiscard]] static std::optional<std::string> extractNextStreamPacket(std::string& streamBuffer);
};

} // namespace vysorix::adb
