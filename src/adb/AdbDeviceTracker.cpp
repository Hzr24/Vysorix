#include "AdbDeviceTracker.h"
#include <algorithm>
#include <chrono>
#include <thread>

namespace vysorix::adb {

AdbDeviceTracker::AdbDeviceTracker(std::shared_ptr<AdbClient> client, QObject* parent)
    : QThread(parent)
    , m_client(std::move(client)) {
}

AdbDeviceTracker::~AdbDeviceTracker() {
    stop();
    wait();
}

void AdbDeviceTracker::stop() {
    m_running.store(false, std::memory_order_release);
}

void AdbDeviceTracker::triggerRefresh() {
    m_refreshRequested.store(true, std::memory_order_release);
}

void AdbDeviceTracker::processDevices(std::vector<core::Device> newDevices) {
    // Detect newly connected devices
    for (const auto& dev : newDevices) {
        auto it = std::find_if(m_knownDevices.begin(), m_knownDevices.end(), [&](const core::Device& d) {
            return d.serial == dev.serial;
        });
        if (it == m_knownDevices.end()) {
            emit deviceConnected(dev);
        }
    }

    // Detect disconnected devices
    for (const auto& oldDev : m_knownDevices) {
        auto it = std::find_if(newDevices.begin(), newDevices.end(), [&](const core::Device& d) {
            return d.serial == oldDev.serial;
        });
        if (it == newDevices.end()) {
            emit deviceDisconnected(QString::fromStdString(oldDev.serial));
        }
    }

    if (newDevices != m_knownDevices) {
        m_knownDevices = newDevices;
        emit devicesUpdated(m_knownDevices);
    }
}

void AdbDeviceTracker::run() {
    m_running.store(true, std::memory_order_release);

    bool lastServerState = false;

    while (m_running.load(std::memory_order_acquire)) {
        const bool serverRunning = m_client->isServerRunning();

        if (!serverRunning) {
            if (lastServerState) {
                lastServerState = false;
                emit serverStatusChanged(false, QStringLiteral("ADB server stopped"));
                processDevices({});
            }

            // Attempt to bootstrap ADB server
            if (m_client->startServer()) {
                // Wait briefly for server socket to accept
                std::this_thread::sleep_for(std::chrono::milliseconds(500));
            } else {
                emit serverStatusChanged(false, QStringLiteral("Failed to start ADB server. Retrying..."));
                // Back off before trying again
                for (int i = 0; i < 20 && m_running.load(std::memory_order_acquire); ++i) {
                    std::this_thread::sleep_for(std::chrono::milliseconds(100));
                }
                continue;
            }
        }

        // Server is running
        if (!lastServerState) {
            lastServerState = true;
            auto versionOpt = m_client->queryServerVersion();
            QString statusMsg = QStringLiteral("Connected to ADB Server (port 5037");
            if (versionOpt) {
                statusMsg += QStringLiteral(", protocol v%1)").arg(*versionOpt);
            } else {
                statusMsg += QStringLiteral(")");
            }
            emit serverStatusChanged(true, statusMsg);
        }

        // Poll devices
        auto devices = m_client->listDevices();
        processDevices(std::move(devices));

        // Sleep for 1 second unless refresh requested or stopping
        for (int i = 0; i < 10 && m_running.load(std::memory_order_acquire); ++i) {
            if (m_refreshRequested.exchange(false, std::memory_order_acq_rel)) {
                break;
            }
            std::this_thread::sleep_for(std::chrono::milliseconds(100));
        }
    }
}

} // namespace vysorix::adb
