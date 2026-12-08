#pragma once

#include "ConnectionState.h"
#include <algorithm>
#include <charconv>
#include <cstdint>
#include <string>
#include <string_view>

namespace vysorix::core {

enum class DeviceState {
    Device,         // Authorized and ready
    Unauthorized,   // Needs RSA key confirmation on device
    Authorizing,    // In authorizing handshake
    Offline,        // Not responding or offline
    Unknown
};

[[nodiscard]] constexpr std::string_view deviceStateToString(DeviceState state) noexcept {
    switch (state) {
        case DeviceState::Device:       return "device";
        case DeviceState::Unauthorized: return "unauthorized";
        case DeviceState::Authorizing:  return "authorizing";
        case DeviceState::Offline:      return "offline";
        case DeviceState::Unknown:      return "unknown";
    }
    return "unknown";
}

[[nodiscard]] DeviceState parseDeviceState(std::string_view stateStr) noexcept;

struct Device {
    std::string serial;
    DeviceState state{DeviceState::Unknown};
    std::string model;
    std::string product;
    std::string device;
    uint32_t transportId{0};

    [[nodiscard]] bool isReady() const noexcept {
        return state == DeviceState::Device;
    }

    [[nodiscard]] std::string displayName() const {
        if (!model.empty()) {
            return model;
        }
        if (!device.empty()) {
            return device;
        }
        return serial;
    }

    [[nodiscard]] bool operator==(const Device& other) const = default;

    // ---------- Wireless helpers ----------

    // Returns true when the serial is an ADB-over-TCP address ("IP:PORT").
    [[nodiscard]] bool isWireless() const noexcept {
        const auto colon = serial.rfind(':');
        if (colon == std::string::npos) return false;
        const std::string_view portPart(serial.data() + colon + 1, serial.size() - colon - 1);
        return !portPart.empty() &&
               std::all_of(portPart.begin(), portPart.end(),
                           [](char c) { return c >= '0' && c <= '9'; });
    }

    // Returns the IP portion of an ADB-over-TCP serial ("192.168.1.100:5555" → "192.168.1.100").
    // Returns empty string for USB devices.
    [[nodiscard]] std::string ipAddress() const {
        if (!isWireless()) return {};
        return serial.substr(0, serial.rfind(':'));
    }

    // Returns the port portion of an ADB-over-TCP serial ("192.168.1.100:5555" → 5555).
    // Returns 5555 for USB devices (ADB default).
    [[nodiscard]] int networkPort() const noexcept {
        const auto colon = serial.rfind(':');
        if (colon == std::string::npos) return 5555;
        int p = 5555;
        const char* start = serial.data() + colon + 1;
        std::from_chars(start, serial.data() + serial.size(), p);
        return p;
    }
};

} // namespace vysorix::core
