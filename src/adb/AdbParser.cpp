#include "AdbParser.h"
#include <algorithm>
#include <charconv>
#include <cstdio>
#include <sstream>

namespace vysorix::adb {

namespace {

std::string_view trim(std::string_view str) noexcept {
    const auto start = str.find_first_not_of(" \t\r\n");
    if (start == std::string_view::npos) {
        return {};
    }
    const auto end = str.find_last_not_of(" \t\r\n");
    return str.substr(start, end - start + 1);
}

std::vector<std::string_view> splitWhitespace(std::string_view str) {
    std::vector<std::string_view> tokens;
    size_t i = 0;
    while (i < str.size()) {
        while (i < str.size() && (str[i] == ' ' || str[i] == '\t' || str[i] == '\r' || str[i] == '\n')) {
            ++i;
        }
        if (i >= str.size()) {
            break;
        }
        const size_t start = i;
        while (i < str.size() && str[i] != ' ' && str[i] != '\t' && str[i] != '\r' && str[i] != '\n') {
            ++i;
        }
        tokens.emplace_back(str.substr(start, i - start));
    }
    return tokens;
}

std::string sanitizeModelName(std::string_view raw) {
    std::string result(raw);
    std::replace(result.begin(), result.end(), '_', ' ');
    return result;
}

} // namespace

std::optional<core::Device> AdbParser::parseDeviceLine(std::string_view line) {
    const auto trimmed = trim(line);
    if (trimmed.empty() || trimmed.starts_with("*") || trimmed.starts_with("List of devices")) {
        return std::nullopt;
    }

    const auto tokens = splitWhitespace(trimmed);
    if (tokens.size() < 2) {
        return std::nullopt;
    }

    core::Device device;
    device.serial = std::string(tokens[0]);
    device.state = core::parseDeviceState(tokens[1]);

    for (size_t i = 2; i < tokens.size(); ++i) {
        const auto token = tokens[i];
        const auto colon = token.find(':');
        if (colon == std::string_view::npos) {
            continue;
        }

        const auto key = token.substr(0, colon);
        const auto val = token.substr(colon + 1);

        if (key == "product") {
            device.product = std::string(val);
        } else if (key == "model") {
            device.model = sanitizeModelName(val);
        } else if (key == "device") {
            device.device = std::string(val);
        } else if (key == "transport_id") {
            uint32_t tid = 0;
            auto [ptr, ec] = std::from_chars(val.data(), val.data() + val.size(), tid);
            if (ec == std::errc()) {
                device.transportId = tid;
            }
        }
    }

    return device;
}

std::vector<core::Device> AdbParser::parseDeviceList(std::string_view output) {
    std::vector<core::Device> devices;
    size_t start = 0;
    while (start < output.size()) {
        size_t end = output.find('\n', start);
        if (end == std::string_view::npos) {
            end = output.size();
        }

        std::string_view line = output.substr(start, end - start);
        if (auto dev = parseDeviceLine(line)) {
            devices.push_back(std::move(*dev));
        }

        start = end + 1;
    }
    return devices;
}

std::string AdbParser::formatAdbLength(size_t length) {
    char buf[5];
    std::snprintf(buf, sizeof(buf), "%04x", static_cast<unsigned int>(length));
    return std::string(buf, 4);
}

std::optional<size_t> AdbParser::parseAdbLength(std::string_view hex4) {
    if (hex4.size() != 4) {
        return std::nullopt;
    }

    size_t length = 0;
    auto [ptr, ec] = std::from_chars(hex4.data(), hex4.data() + 4, length, 16);
    if (ec != std::errc() || ptr != hex4.data() + 4) {
        return std::nullopt;
    }

    return length;
}

std::optional<std::string> AdbParser::extractNextStreamPacket(std::string& streamBuffer) {
    if (streamBuffer.size() < 4) {
        return std::nullopt;
    }

    const auto lenOpt = parseAdbLength(std::string_view(streamBuffer.data(), 4));
    if (!lenOpt) {
        // Corrupted header; drop first byte to attempt resynchronization
        streamBuffer.erase(0, 1);
        return std::nullopt;
    }

    const size_t payloadLen = *lenOpt;
    if (payloadLen > 65536) {
        // Exceeds sensible ADB text payload size; treat as out-of-sync corruption
        streamBuffer.erase(0, 1);
        return std::nullopt;
    }

    if (streamBuffer.size() < 4 + payloadLen) {
        // Need more data
        return std::nullopt;
    }

    std::string payload = streamBuffer.substr(4, payloadLen);
    streamBuffer.erase(0, 4 + payloadLen);
    return payload;
}

} // namespace vysorix::adb
