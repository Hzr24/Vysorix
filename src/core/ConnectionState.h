#pragma once

#include <string_view>
#include <string>

namespace vysorix::core {

enum class ConnectionState {
    Disconnected,
    Unauthorized,
    Authorizing,
    Connecting,
    Connected,
    Streaming,
    Error
};

[[nodiscard]] constexpr std::string_view connectionStateToString(ConnectionState state) noexcept {
    switch (state) {
        case ConnectionState::Disconnected:  return "Disconnected";
        case ConnectionState::Unauthorized:  return "Unauthorized";
        case ConnectionState::Authorizing:   return "Authorizing";
        case ConnectionState::Connecting:    return "Connecting";
        case ConnectionState::Connected:     return "Connected";
        case ConnectionState::Streaming:     return "Streaming";
        case ConnectionState::Error:         return "Error";
    }
    return "Unknown";
}

[[nodiscard]] constexpr bool isValidTransition(ConnectionState from, ConnectionState to) noexcept {
    if (from == to) {
        return true;
    }

    switch (from) {
        case ConnectionState::Disconnected:
            return to == ConnectionState::Unauthorized || 
                   to == ConnectionState::Connecting || 
                   to == ConnectionState::Connected ||
                   to == ConnectionState::Error;

        case ConnectionState::Unauthorized:
            return to == ConnectionState::Disconnected || 
                   to == ConnectionState::Authorizing || 
                   to == ConnectionState::Connected ||
                   to == ConnectionState::Error;

        case ConnectionState::Authorizing:
            return to == ConnectionState::Disconnected || 
                   to == ConnectionState::Unauthorized || 
                   to == ConnectionState::Connecting || 
                   to == ConnectionState::Connected || 
                   to == ConnectionState::Error;

        case ConnectionState::Connecting:
            return to == ConnectionState::Disconnected || 
                   to == ConnectionState::Connected || 
                   to == ConnectionState::Error;

        case ConnectionState::Connected:
            return to == ConnectionState::Disconnected || 
                   to == ConnectionState::Streaming || 
                   to == ConnectionState::Error;

        case ConnectionState::Streaming:
            return to == ConnectionState::Connected || 
                   to == ConnectionState::Disconnected || 
                   to == ConnectionState::Error;

        case ConnectionState::Error:
            return to == ConnectionState::Disconnected || 
                   to == ConnectionState::Connecting ||
                   to == ConnectionState::Unauthorized;
    }

    return false;
}

} // namespace vysorix::core
