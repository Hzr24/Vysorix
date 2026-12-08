#pragma once

#include "core/Device.h"
#include "AdbClient.h"

#include <QThread>
#include <QString>
#include <atomic>
#include <memory>
#include <vector>

namespace vysorix::adb {

class AdbDeviceTracker : public QThread {
    Q_OBJECT

public:
    explicit AdbDeviceTracker(std::shared_ptr<AdbClient> client, QObject* parent = nullptr);
    ~AdbDeviceTracker() override;

    // Requests the tracker thread to stop running
    void stop();

    // Requests an immediate manual refresh of device list
    void triggerRefresh();

signals:
    void devicesUpdated(const std::vector<vysorix::core::Device>& devices);
    void deviceConnected(const vysorix::core::Device& device);
    void deviceDisconnected(const QString& serial);
    void serverStatusChanged(bool running, const QString& statusMessage);

protected:
    void run() override;

private:
    std::shared_ptr<AdbClient> m_client;
    std::atomic<bool> m_running{false};
    std::atomic<bool> m_refreshRequested{false};
    std::vector<core::Device> m_knownDevices;

    void processDevices(std::vector<core::Device> newDevices);
};

} // namespace vysorix::adb
