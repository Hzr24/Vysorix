#include "AdbTransport.h"

#include <winsock2.h>
#include <ws2tcpip.h>
#include <chrono>
#include <iostream>
#include <thread>
#include <algorithm>
#include <mutex>

namespace vysorix::transport {

namespace {

constexpr uintptr_t INVALID_SOCK_VAL = static_cast<uintptr_t>(~0ULL);

// Returns true if a string looks like an ADB-over-TCP serial ("IP:PORT").
bool looksLikeIpPort(const std::string& s) {
    const auto colon = s.rfind(':');
    if (colon == std::string::npos) return false;
    const std::string_view portPart(s.data() + colon + 1, s.size() - colon - 1);
    return !portPart.empty() &&
           std::all_of(portPart.begin(), portPart.end(),
                       [](char c) { return c >= '0' && c <= '9'; });
}

} // namespace

AdbTransport::AdbTransport(
    std::shared_ptr<adb::AdbClient> adbClient,
    std::string serial,
    int devicePort,
    std::string targetIp,
    QObject* parent
)
    : QThread(parent)
    , m_adbClient(std::move(adbClient))
    , m_serial(std::move(serial))
    , m_devicePort(devicePort)
    , m_targetIp(std::move(targetIp)) {
}

AdbTransport::~AdbTransport() {
    stop();
    wait();
}

void AdbTransport::stop() {
    m_running.store(false, std::memory_order_release);
    closeCurrentSocket();
}

void AdbTransport::closeCurrentSocket() {
    std::lock_guard<std::mutex> lock(m_writeLock);
    if (m_currentSocket != INVALID_SOCK_VAL) {
        SOCKET s = static_cast<SOCKET>(m_currentSocket);
        m_currentSocket = INVALID_SOCK_VAL;
        closesocket(s);
    }
}

bool AdbTransport::sendBytes(const QByteArray& data) {
    if (!m_connected.load(std::memory_order_acquire) || data.isEmpty()) return false;

    std::lock_guard<std::mutex> lock(m_writeLock);
    if (m_currentSocket == INVALID_SOCK_VAL) return false;

    SOCKET sock = static_cast<SOCKET>(m_currentSocket);
    const char* ptr = data.constData();
    int remaining = data.size();
    while (remaining > 0) {
        int sent = ::send(sock, ptr, remaining, 0);
        if (sent <= 0) {
            std::cerr << "[AdbTransport] sendBytes failed: " << WSAGetLastError() << "\n";
            return false;
        }
        ptr += sent;
        remaining -= sent;
    }
    return true;
}

uintptr_t AdbTransport::tryDirectLanConnect(const std::string& directIp) const {
    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (sock == INVALID_SOCKET) return INVALID_SOCK_VAL;

    sockaddr_in addr{};
    addr.sin_family = AF_INET;
    addr.sin_port = htons(static_cast<u_short>(m_devicePort));
    if (inet_pton(AF_INET, directIp.c_str(), &addr.sin_addr) != 1) {
        closesocket(sock);
        return INVALID_SOCK_VAL;
    }

    // 1.5 s connect timeout — fast enough to detect AP isolation without long stalls
    DWORD connTimeout = 1500;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
               reinterpret_cast<const char*>(&connTimeout), sizeof(connTimeout));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO,
               reinterpret_cast<const char*>(&connTimeout), sizeof(connTimeout));

    if (::connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) != 0) {
        closesocket(sock);
        return INVALID_SOCK_VAL;
    }

    // Connected — tune socket for streaming
    DWORD noTimeout = 0;
    setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
               reinterpret_cast<const char*>(&noTimeout), sizeof(noTimeout));
    setsockopt(sock, SOL_SOCKET, SO_SNDTIMEO,
               reinterpret_cast<const char*>(&noTimeout), sizeof(noTimeout));

    BOOL nodelay = TRUE;
    setsockopt(sock, IPPROTO_TCP, TCP_NODELAY,
               reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

    // 256 KB receive buffer — reduces kernel-level stalls on high-bitrate Wi-Fi streams
    int rcvBuf = 256 * 1024;
    setsockopt(sock, SOL_SOCKET, SO_RCVBUF,
               reinterpret_cast<const char*>(&rcvBuf), sizeof(rcvBuf));

    return static_cast<uintptr_t>(sock);
}

void AdbTransport::run() {
    m_running.store(true, std::memory_order_release);

    char recvBuffer[65536];

    while (m_running.load(std::memory_order_acquire)) {

        // ---------------------------------------------------------------
        // Step 1: Determine if we should try a direct LAN socket first.
        //   - Explicit targetIp was provided by the caller, OR
        //   - The serial itself looks like "IP:PORT" (wireless ADB device).
        // ---------------------------------------------------------------
        std::string directIp = m_targetIp;
        if (directIp.empty() && looksLikeIpPort(m_serial)) {
            directIp = m_serial.substr(0, m_serial.rfind(':'));
        }

        uintptr_t sockDesc = INVALID_SOCK_VAL;
        bool usingDirectLan = false;

        // ---------------------------------------------------------------
        // Step 2: Try direct LAN TCP (bypasses ADB proxy entirely)
        // ---------------------------------------------------------------
        if (!directIp.empty()) {
            sockDesc = tryDirectLanConnect(directIp);
            if (sockDesc != INVALID_SOCK_VAL) {
                usingDirectLan = true;
                std::cout << "[AdbTransport] Direct LAN connected to "
                          << directIp << ":" << m_devicePort << "\n";
            } else {
                std::cout << "[AdbTransport] Direct LAN failed ("
                          << directIp << ":" << m_devicePort
                          << ") — falling back to ADB tunnel\n";
            }
        }

        // ---------------------------------------------------------------
        // Step 3: Fall back to ADB tunnel (USB or ADB-over-TCP daemon)
        // ---------------------------------------------------------------
        if (sockDesc == INVALID_SOCK_VAL) {
            // Attempt to open direct device transport stream via ADB protocol
            sockDesc = m_adbClient->openDeviceSocket(m_serial, m_devicePort);

            if (sockDesc == static_cast<uintptr_t>(INVALID_SOCKET) ||
                sockDesc == INVALID_SOCK_VAL) {
                // Fallback: set up adb forward, then connect to the local forwarded port
                std::cout << "[AdbTransport] Direct socket failed, trying adb forward...\n";
                if (m_adbClient->forwardPort(m_serial, m_devicePort, m_devicePort,
                                              adb::AdbClient::DEFAULT_ADB_PORT)) {
                    SOCKET sock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
                    if (sock != INVALID_SOCKET) {
                        sockaddr_in addr{};
                        addr.sin_family = AF_INET;
                        addr.sin_port = htons(static_cast<u_short>(m_devicePort));
                        inet_pton(AF_INET, "127.0.0.1", &addr.sin_addr);

                        // 2-second connect timeout
                        DWORD connTimeout = 2000;
                        setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
                                   reinterpret_cast<const char*>(&connTimeout), sizeof(connTimeout));

                        if (::connect(sock, reinterpret_cast<sockaddr*>(&addr), sizeof(addr)) == 0) {
                            // Peek to verify the tunnel is actually alive
                            char peek[1];
                            int r = recv(sock, peek, 1, MSG_PEEK);
                            if (r > 0 || WSAGetLastError() == WSAETIMEDOUT) {
                                DWORD noTimeout = 0;
                                setsockopt(sock, SOL_SOCKET, SO_RCVTIMEO,
                                           reinterpret_cast<const char*>(&noTimeout), sizeof(noTimeout));
                                BOOL nodelay = TRUE;
                                setsockopt(sock, IPPROTO_TCP, TCP_NODELAY,
                                           reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));
                                sockDesc = static_cast<uintptr_t>(sock);
                            } else {
                                std::cout << "[AdbTransport] Tunnel accepted but nothing listening on device\n";
                                closesocket(sock);
                            }
                        } else {
                            closesocket(sock);
                        }
                    }
                }
            }
        }

        // ---------------------------------------------------------------
        // Step 4: Handle connect failure — wait with backoff before retry
        // ---------------------------------------------------------------
        if (sockDesc == static_cast<uintptr_t>(INVALID_SOCKET) ||
            sockDesc == INVALID_SOCK_VAL) {
            std::cout << "[AdbTransport] Connection failed — retrying in 1s...\n";
            for (int i = 0; i < 10 && m_running.load(std::memory_order_acquire); ++i) {
                std::this_thread::sleep_for(std::chrono::milliseconds(100));
            }
            continue;
        }

        // ---------------------------------------------------------------
        // Step 5: Connected — update state and signal
        // ---------------------------------------------------------------
        std::cout << "[AdbTransport] Connected to device port " << m_devicePort
                  << " via " << (usingDirectLan ? "Direct LAN" : "ADB tunnel") << "\n";

        m_currentSocket = sockDesc;
        m_isDirectLan.store(usingDirectLan, std::memory_order_release);
        m_connected.store(true, std::memory_order_release);
        emit connectionTypeChanged(usingDirectLan);
        emit connected();

        SOCKET clientSock = static_cast<SOCKET>(m_currentSocket);

        // Telemetry window
        auto lastMetricsTime = std::chrono::steady_clock::now();
        uint64_t bytesSinceLastMetric = 0;

        // ---------------------------------------------------------------
        // Step 6: Streaming receive loop
        // ---------------------------------------------------------------
        while (m_running.load(std::memory_order_acquire)) {
            int bytesRead = recv(clientSock, recvBuffer, sizeof(recvBuffer), 0);
            if (bytesRead <= 0) {
                // Socket disconnected or transport interrupted
                break;
            }

            m_totalBytesReceived.fetch_add(static_cast<uint64_t>(bytesRead), std::memory_order_relaxed);
            bytesSinceLastMetric += static_cast<uint64_t>(bytesRead);

            emit dataReceived(QByteArray(recvBuffer, bytesRead));

            auto now = std::chrono::steady_clock::now();
            auto elapsedMs = std::chrono::duration_cast<std::chrono::milliseconds>(now - lastMetricsTime).count();
            if (elapsedMs >= 500) {
                double seconds = elapsedMs / 1000.0;
                double mbps = (bytesSinceLastMetric * 8.0) / (seconds * 1'000'000.0);
                m_currentThroughputMbps.store(mbps, std::memory_order_relaxed);

                emit metricsUpdated(mbps, m_totalBytesReceived.load(std::memory_order_relaxed));

                lastMetricsTime = now;
                bytesSinceLastMetric = 0;
            }
        }

        closeCurrentSocket();
        m_connected.store(false, std::memory_order_release);
        m_isDirectLan.store(false, std::memory_order_release);
        m_currentThroughputMbps.store(0.0, std::memory_order_relaxed);
        emit disconnected();

        // Brief delay before attempting reconnection if still running
        if (m_running.load(std::memory_order_acquire)) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
        }
    }
}

} // namespace vysorix::transport
