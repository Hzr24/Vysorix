#pragma once

#include "adb/AdbClient.h"
#include <QThread>
#include <QByteArray>
#include <QString>
#include <atomic>
#include <chrono>
#include <memory>
#include <string>

namespace vysorix::transport {

class AdbTransport : public QThread {
    Q_OBJECT

public:
    static constexpr int DEFAULT_DEVICE_PORT = 27183;

    // targetIp: if non-empty, a direct TCP connection to targetIp:devicePort is
    // attempted first (bypassing ADB entirely). On failure, falls back to the ADB
    // forward/tunnel path. If the serial looks like "IP:PORT" (wireless ADB device),
    // the IP is extracted automatically even when targetIp is empty.
    explicit AdbTransport(
        std::shared_ptr<adb::AdbClient> adbClient,
        std::string serial,
        int devicePort = DEFAULT_DEVICE_PORT,
        std::string targetIp = {},
        QObject* parent = nullptr
    );

    ~AdbTransport() override;

    // Requests the transport loop to stop and closes connection
    void stop();

    // Returns true if socket is actively connected and streaming
    [[nodiscard]] bool isConnected() const noexcept {
        return m_connected.load(std::memory_order_acquire);
    }

    [[nodiscard]] const std::string& serial() const noexcept {
        return m_serial;
    }

    [[nodiscard]] uint64_t totalBytesReceived() const noexcept {
        return m_totalBytesReceived.load(std::memory_order_relaxed);
    }

    [[nodiscard]] double currentThroughputMbps() const noexcept {
        return m_currentThroughputMbps.load(std::memory_order_relaxed);
    }

    // Returns true when the active connection is a direct LAN socket (not ADB tunnel)
    [[nodiscard]] bool isDirectLan() const noexcept {
        return m_isDirectLan.load(std::memory_order_relaxed);
    }

signals:
    void connected();
    void disconnected();
    void dataReceived(const QByteArray& chunk);
    void metricsUpdated(double throughputMbps, uint64_t totalBytes);
    void connectionError(const QString& message);
    // Emitted when connection type changes: true = direct Wi-Fi LAN, false = ADB tunnel
    void connectionTypeChanged(bool isDirectLan);

public slots:
    // Sends raw bytes over the active socket back to the Android device.
    // Thread-safe: protected by m_writeLock. Safe to call from any thread.
    // Used for PC → Android control packets (e.g. RequestKeyFrame).
    bool sendBytes(const QByteArray& data);

protected:
    void run() override;

private:
    std::shared_ptr<adb::AdbClient> m_adbClient;
    std::string m_serial;
    int m_devicePort;
    std::string m_targetIp; // optional override for direct LAN connection

    std::atomic<bool> m_running{false};
    std::atomic<bool> m_connected{false};
    std::atomic<bool> m_isDirectLan{false};
    std::atomic<uint64_t> m_totalBytesReceived{0};
    std::atomic<double> m_currentThroughputMbps{0.0};

    uintptr_t m_currentSocket{static_cast<uintptr_t>(~0ULL)}; // INVALID_SOCKET
    std::mutex m_writeLock; // Protects m_currentSocket writes from sendBytes() calls

    void closeCurrentSocket();

    // Attempts a direct TCP connection to directIp:devicePort.
    // Returns the connected socket descriptor, or INVALID_SOCKET on failure.
    uintptr_t tryDirectLanConnect(const std::string& directIp) const;
};

} // namespace vysorix::transport
