#pragma once

#include "core/Device.h"
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace vysorix::adb {

class AdbClient {
public:
    static constexpr int DEFAULT_ADB_PORT = 5037;
    static constexpr const char* DEFAULT_ADB_HOST = "127.0.0.1";

    explicit AdbClient(std::string adbPath = "");
    ~AdbClient() = default;

    // Checks if the ADB daemon is currently accepting connections on the specified port
    [[nodiscard]] bool isServerRunning(int port = DEFAULT_ADB_PORT) const;

    // Starts the ADB server (executes 'adb start-server')
    [[nodiscard]] bool startServer() const;

    // Restarts the ADB server ('adb kill-server' then 'adb start-server')
    [[nodiscard]] bool restartServer() const;

    // Fetches the current list of devices once via 'host:devices-l'
    [[nodiscard]] std::vector<core::Device> listDevices(int port = DEFAULT_ADB_PORT) const;

    // Queries the ADB server protocol version (e.g. 41)
    [[nodiscard]] std::optional<int> queryServerVersion(int port = DEFAULT_ADB_PORT) const;

    // Returns the discovered or configured adb executable path
    [[nodiscard]] const std::string& adbPath() const noexcept {
        return m_adbPath;
    }

    // Sets up port forwarding: host-serial:<serial>:forward:tcp:<localPort>;tcp:<devicePort>
    [[nodiscard]] bool forwardPort(const std::string& serial, int localPort, int devicePort, int serverPort = DEFAULT_ADB_PORT) const;

    // Removes an active port forward: host-serial:<serial>:killforward:tcp:<localPort>
    [[nodiscard]] bool removeForward(const std::string& serial, int localPort, int serverPort = DEFAULT_ADB_PORT) const;

    // Switches device to TCP/IP listening mode: host-serial:<serial>:tcpip:<tcpPort>
    // Call this while the device is still on USB. After this returns, call connectWireless().
    [[nodiscard]] bool enableWirelessMode(const std::string& serial, int tcpPort = 5555, int serverPort = DEFAULT_ADB_PORT) const;

    // Asks the ADB daemon to connect to a wireless device: host:connect:<host>:<port>
    // Returns true if the daemon reports "connected" or "already connected".
    [[nodiscard]] bool connectWireless(const std::string& host, int port = 5555, int serverPort = DEFAULT_ADB_PORT) const;

    // Asks the ADB daemon to disconnect from a wireless device: host:disconnect:<host>:<port>
    [[nodiscard]] bool disconnectWireless(const std::string& host, int port = 5555, int serverPort = DEFAULT_ADB_PORT) const;

    // Queries the device's primary Wi-Fi IPv4 address via shell commands.
    // Tries "ip route get 8.8.8.8" (cross-vendor), then per-interface fallbacks.
    [[nodiscard]] std::optional<std::string> getDeviceIpAddress(const std::string& serial, int serverPort = DEFAULT_ADB_PORT) const;

    // Direct USB transport socket connection to device service port (returns raw socket descriptor or INVALID_SOCKET)
    [[nodiscard]] uintptr_t openDeviceSocket(const std::string& serial, int devicePort, int serverPort = DEFAULT_ADB_PORT) const;

    // Sends an ADB shell command to a specific device (e.g. "input tap X Y").
    // The command is run asynchronously via a host-serial shell: request.
    // Returns the shell output (may be empty for fire-and-forget commands).
    [[nodiscard]] std::optional<std::string> runShellCommand(
        const std::string& serial,
        const std::string& shellCommand,
        int port = DEFAULT_ADB_PORT
    ) const;

    // Searches common paths for adb.exe
    [[nodiscard]] static std::string locateAdbExecutable();

private:
    std::string m_adbPath;

    // Low-level helper to execute a one-shot request to ADB daemon
    [[nodiscard]] std::optional<std::string> sendCommand(std::string_view command, int port = DEFAULT_ADB_PORT) const;
};

} // namespace vysorix::adb
