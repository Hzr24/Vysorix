#include "AdbClient.h"
#include "AdbParser.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>

#include <array>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <iostream>
#include <span>

#pragma comment(lib, "ws2_32.lib")

namespace vysorix::adb {

namespace {

struct WinSockInit {
    WinSockInit() {
        WSADATA data;
        WSAStartup(MAKEWORD(2, 2), &data);
    }
    ~WinSockInit() {
        WSACleanup();
    }
};

void ensureWinSock() {
    static WinSockInit s_init;
}

class SocketGuard {
public:
    explicit SocketGuard(SOCKET sock) : m_sock(sock) {}
    ~SocketGuard() {
        if (m_sock != INVALID_SOCKET) {
            closesocket(m_sock);
        }
    }
    [[nodiscard]] SOCKET get() const noexcept { return m_sock; }
private:
    SOCKET m_sock{INVALID_SOCKET};
};

bool executeProcess(const std::string& commandLine) {
    STARTUPINFOA si;
    PROCESS_INFORMATION pi;
    ZeroMemory(&si, sizeof(si));
    si.cb = sizeof(si);
    si.dwFlags |= STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    ZeroMemory(&pi, sizeof(pi));

    std::string cmd = commandLine;
    if (!CreateProcessA(nullptr, cmd.data(), nullptr, nullptr, FALSE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi)) {
        return false;
    }

    WaitForSingleObject(pi.hProcess, 5000);
    DWORD exitCode = 0;
    GetExitCodeProcess(pi.hProcess, &exitCode);
    CloseHandle(pi.hProcess);
    CloseHandle(pi.hThread);

    return exitCode == 0;
}

SOCKET connectToAdb(int port, DWORD timeoutMs = 4000) {
    ensureWinSock();
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) return INVALID_SOCKET;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, AdbClient::DEFAULT_ADB_HOST, &addr.sin_addr);

    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    if (connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        closesocket(sock);
        return INVALID_SOCKET;
    }
    return sock;
}

bool sendAdbRequestAndCheckOkay(SOCKET sock, std::string_view reqStr) {
    std::string req = AdbParser::formatAdbLength(reqStr.size()) + std::string(reqStr);
    if (send(sock, req.data(), static_cast<int>(req.size()), 0) <= 0) {
        return false;
    }
    char status[4];
    int total = 0;
    while (total < 4) {
        int r = recv(sock, status + total, 4 - total, 0);
        if (r <= 0) return false;
        total += r;
    }
    return std::string_view(status, 4) == "OKAY";
}

} // namespace

AdbClient::AdbClient(std::string adbPath)
    : m_adbPath(std::move(adbPath)) {
    if (m_adbPath.empty()) {
        m_adbPath = locateAdbExecutable();
    }
}

std::string AdbClient::locateAdbExecutable() {
    // 1. Check environment variables
    const char* androidHome = std::getenv("ANDROID_HOME");
    if (androidHome) {
        std::filesystem::path p = std::filesystem::path(androidHome) / "platform-tools" / "adb.exe";
        if (std::filesystem::exists(p)) {
            return p.string();
        }
    }

    const char* androidSdkRoot = std::getenv("ANDROID_SDK_ROOT");
    if (androidSdkRoot) {
        std::filesystem::path p = std::filesystem::path(androidSdkRoot) / "platform-tools" / "adb.exe";
        if (std::filesystem::exists(p)) {
            return p.string();
        }
    }

    // 2. Check well-known local paths on Windows
    const std::vector<std::string> knownPaths = {
        "C:\\AndroidStudio\\platform-tools\\adb.exe",
        "C:\\Android\\Sdk\\platform-tools\\adb.exe",
        "C:\\Program Files\\Android\\platform-tools\\adb.exe"
    };

    for (const auto& pathStr : knownPaths) {
        if (std::filesystem::exists(pathStr)) {
            return pathStr;
        }
    }

    // 3. Check user profile directory
    const char* userProfile = std::getenv("USERPROFILE");
    if (userProfile) {
        std::filesystem::path p1 = std::filesystem::path(userProfile) / "AppData" / "Local" / "Android" / "Sdk" / "platform-tools" / "adb.exe";
        if (std::filesystem::exists(p1)) {
            return p1.string();
        }
        std::filesystem::path p2 = std::filesystem::path(userProfile) / "Downloads" / "scrcpy-win64-v3.3.1" / "scrcpy-win64-v3.3.1" / "adb.exe";
        if (std::filesystem::exists(p2)) {
            return p2.string();
        }
    }

    // Default fallback to "adb" in PATH
    return "adb";
}

bool AdbClient::isServerRunning(int port) const {
    ensureWinSock();

    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) {
        return false;
    }
    SocketGuard guard(sock);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, DEFAULT_ADB_HOST, &addr.sin_addr);

    // Short timeout for server check
    DWORD timeoutMs = 800;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    if (connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        return false;
    }

    return true;
}

bool AdbClient::startServer() const {
    const std::string exe = m_adbPath.empty() ? locateAdbExecutable() : m_adbPath;
    std::string cmd = "\"" + exe + "\" start-server";
    return executeProcess(cmd);
}

bool AdbClient::restartServer() const {
    const std::string exe = m_adbPath.empty() ? locateAdbExecutable() : m_adbPath;
    std::string killCmd = "\"" + exe + "\" kill-server";
    executeProcess(killCmd);
    std::string startCmd = "\"" + exe + "\" start-server";
    return executeProcess(startCmd);
}

std::optional<std::string> AdbClient::sendCommand(std::string_view command, int port) const {
    ensureWinSock();

    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) {
        return std::nullopt;
    }
    SocketGuard guard(sock);

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(port));
    inet_pton(AF_INET, DEFAULT_ADB_HOST, &addr.sin_addr);

    DWORD timeoutMs = 3000;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

    if (connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        return std::nullopt;
    }

    // ADB request format: <4-hex-length><command>
    std::string request = AdbParser::formatAdbLength(command.size()) + std::string(command);
    if (send(sock, request.data(), static_cast<int>(request.size()), 0) <= 0) {
        return std::nullopt;
    }

    // Read 4-byte status (OKAY or FAIL)
    char statusBuf[4];
    int totalRead = 0;
    while (totalRead < 4) {
        int r = recv(sock, statusBuf + totalRead, 4 - totalRead, 0);
        if (r <= 0) {
            return std::nullopt;
        }
        totalRead += r;
    }

    std::string_view status(statusBuf, 4);
    if (status != "OKAY") {
        return std::nullopt;
    }

    // Read 4-byte hex payload length
    char lenBuf[4];
    totalRead = 0;
    while (totalRead < 4) {
        int r = recv(sock, lenBuf + totalRead, 4 - totalRead, 0);
        if (r <= 0) {
            return std::nullopt;
        }
        totalRead += r;
    }

    auto payloadLenOpt = AdbParser::parseAdbLength(std::string_view(lenBuf, 4));
    if (!payloadLenOpt) {
        return std::nullopt;
    }

    size_t payloadLen = *payloadLenOpt;
    std::string payload(payloadLen, '\0');
    size_t bytesRead = 0;
    while (bytesRead < payloadLen) {
        int r = recv(sock, payload.data() + bytesRead, static_cast<int>(payloadLen - bytesRead), 0);
        if (r <= 0) {
            break;
        }
        bytesRead += static_cast<size_t>(r);
    }

    payload.resize(bytesRead);
    return payload;
}

std::vector<core::Device> AdbClient::listDevices(int port) const {
    auto response = sendCommand("host:devices-l", port);
    if (!response) {
        return {};
    }
    return AdbParser::parseDeviceList(*response);
}

std::optional<int> AdbClient::queryServerVersion(int port) const {
    auto response = sendCommand("host:version", port);
    if (!response || response->size() < 4) {
        return std::nullopt;
    }

    int version = 0;
    auto [ptr, ec] = std::from_chars(response->data(), response->data() + 4, version, 16);
    if (ec != std::errc()) {
        return std::nullopt;
    }
    return version;
}

bool AdbClient::forwardPort(const std::string& serial, int localPort, int devicePort, int serverPort) const {
    std::string cmd = "host-serial:" + serial + ":forward:tcp:" + std::to_string(localPort) + ";tcp:" + std::to_string(devicePort);
    auto response = sendCommand(cmd, serverPort);
    return response.has_value();
}

bool AdbClient::removeForward(const std::string& serial, int localPort, int serverPort) const {
    std::string cmd = "host-serial:" + serial + ":killforward:tcp:" + std::to_string(localPort);
    auto response = sendCommand(cmd, serverPort);
    return response.has_value();
}

bool AdbClient::enableWirelessMode(const std::string& serial, int tcpPort, int serverPort) const {
    // To switch a device to TCP/IP mode, the ADB protocol requires:
    //   1. host:transport:<serial> -> OKAY
    //   2. tcpip:<port>            -> OKAY (followed by text output "restarting in TCP mode...")
    SOCKET sock = connectToAdb(serverPort, 4000);
    if (sock == INVALID_SOCKET) return false;
    SocketGuard guard(sock);

    if (!sendAdbRequestAndCheckOkay(sock, "host:transport:" + serial)) {
        return false;
    }

    if (!sendAdbRequestAndCheckOkay(sock, "tcpip:" + std::to_string(tcpPort))) {
        return false;
    }

    std::cout << "[AdbClient] enableWirelessMode: " << serial
              << " → TCP/IP port " << tcpPort << "\n";
    return true;
}

bool AdbClient::connectWireless(const std::string& host, int port, int serverPort) const {
    // HOST-level service — no device serial needed.
    std::string cmd = "host:connect:" + host + ":" + std::to_string(port);
    auto response = sendCommand(cmd, serverPort);
    if (!response.has_value()) return false;
    // ADB daemon returns "connected to X:Y" or "already connected to X:Y"
    const auto& msg = response.value();
    const bool ok = msg.find("connected to") != std::string::npos;
    std::cout << "[AdbClient] connectWireless " << host << ":" << port
              << " → " << msg << "\n";
    return ok;
}

bool AdbClient::disconnectWireless(const std::string& host, int port, int serverPort) const {
    std::string cmd = "host:disconnect:" + host + ":" + std::to_string(port);
    auto response = sendCommand(cmd, serverPort);
    if (response.has_value()) {
        std::cout << "[AdbClient] disconnectWireless " << host << ":" << port
                  << " → " << response.value() << "\n";
    }
    return response.has_value();
}

std::optional<std::string> AdbClient::getDeviceIpAddress(const std::string& serial, int serverPort) const {
    // Helper: trim trailing whitespace/CR/LF from a string in-place.
    auto trimRight = [](std::string& s) {
        while (!s.empty() && (s.back() == ' ' || s.back() == '\r' || s.back() == '\n'))
            s.pop_back();
    };

    // Method 1: "ip route get 8.8.8.8"
    // Output: "8.8.8.8 via 192.168.1.1 dev wlan0 src 192.168.1.105 uid 0"
    // Works regardless of which interface is used (wlan0 / wlan1 / swlan0 etc.)
    auto routeOut = runShellCommand(serial, "ip route get 8.8.8.8 2>/dev/null", serverPort);
    if (routeOut.has_value()) {
        const std::string& out = routeOut.value();
        const std::string srcTag = " src ";
        auto srcPos = out.find(srcTag);
        if (srcPos != std::string::npos) {
            srcPos += srcTag.size();
            auto endPos = out.find(' ', srcPos);
            if (endPos == std::string::npos) endPos = out.find('\n', srcPos);
            if (endPos == std::string::npos) endPos = out.size();
            std::string ip = out.substr(srcPos, endPos - srcPos);
            trimRight(ip);
            if (!ip.empty() && ip != "0.0.0.0") {
                std::cout << "[AdbClient] Wi-Fi IP via route: " << ip << "\n";
                return ip;
            }
        }
    }

    // Method 2: per-interface fallback (wlan0, wlan1, swlan0)
    for (const char* iface : {"wlan0", "wlan1", "swlan0"}) {
        auto addrOut = runShellCommand(
            serial,
            std::string("ip -f inet addr show ") + iface + " 2>/dev/null",
            serverPort
        );
        if (!addrOut.has_value()) continue;
        const std::string& out = addrOut.value();
        const std::string inetTag = "inet ";
        auto inetPos = out.find(inetTag);
        if (inetPos == std::string::npos) continue;
        inetPos += inetTag.size();
        auto slashPos = out.find('/', inetPos);
        if (slashPos == std::string::npos) continue;
        std::string ip = out.substr(inetPos, slashPos - inetPos);
        trimRight(ip);
        if (!ip.empty()) {
            std::cout << "[AdbClient] Wi-Fi IP via " << iface << ": " << ip << "\n";
            return ip;
        }
    }

    std::cerr << "[AdbClient] Could not determine Wi-Fi IP address for " << serial << "\n";
    return std::nullopt;
}

uintptr_t AdbClient::openDeviceSocket(const std::string& serial, int devicePort, int serverPort) const {
    SOCKET sock = connectToAdb(serverPort, 3000);
    if (sock == INVALID_SOCKET) {
        return static_cast<uintptr_t>(INVALID_SOCKET);
    }

    // 1. Select transport for device serial
    if (!sendAdbRequestAndCheckOkay(sock, "host:transport:" + serial)) {
        closesocket(sock);
        return static_cast<uintptr_t>(INVALID_SOCKET);
    }

    // 2. Open TCP stream to service port on device
    if (!sendAdbRequestAndCheckOkay(sock, "tcp:" + std::to_string(devicePort))) {
        closesocket(sock);
        return static_cast<uintptr_t>(INVALID_SOCKET);
    }

    // Handshake complete — clear socket timeouts so the streaming recv() loop blocks indefinitely.
    DWORD noTimeout = 0;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&noTimeout), sizeof(noTimeout));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&noTimeout), sizeof(noTimeout));

    // Enable TCP_NODELAY for ultra-low latency
    BOOL nodelay = TRUE;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

    return static_cast<uintptr_t>(sock);
}

std::optional<std::string> AdbClient::runShellCommand(
    const std::string& serial,
    const std::string& shellCommand,
    int port
) const {
    // To execute a shell command on a specific device, the ADB protocol requires:
    //   1. host:transport:<serial> -> OKAY
    //   2. shell:<command>         -> OKAY
    //   3. Read raw stream until EOF (socket closed by daemon)
    SOCKET sock = connectToAdb(port, 4000);
    if (sock == INVALID_SOCKET) return std::nullopt;
    SocketGuard guard(sock);

    if (!sendAdbRequestAndCheckOkay(sock, "host:transport:" + serial)) {
        return std::nullopt;
    }

    if (!sendAdbRequestAndCheckOkay(sock, "shell:" + shellCommand)) {
        return std::nullopt;
    }

    std::string output;
    char buffer[1024];
    while (true) {
        int r = recv(sock, buffer, sizeof(buffer), 0);
        if (r <= 0) break;
        output.append(buffer, static_cast<size_t>(r));
    }

    return output;
}

} // namespace vysorix::adb
