#pragma once

#include "adb/AdbClient.h"
#include "adb/AdbDeviceTracker.h"
#include "core/Device.h"
#include "transport/AdbTransport.h"

#include <QDialog>
#include <QMainWindow>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <memory>
#include <vector>

namespace vysorix::ui {

class MirrorWindow;

class MainWindow : public QMainWindow {
    Q_OBJECT

public:
    explicit MainWindow(std::shared_ptr<adb::AdbClient> client, QWidget* parent = nullptr);
    ~MainWindow() override;

private slots:
    void onDevicesUpdated(const std::vector<vysorix::core::Device>& devices);
    void onDeviceConnected(const vysorix::core::Device& device);
    void onDeviceDisconnected(const QString& serial);
    void onServerStatusChanged(bool running, const QString& statusMessage);
    void onRefreshClicked();
    void onRestartAdbClicked();
    void onToggleMirroring(const std::string& serial, const std::string& targetIp = {});
    void onTransportConnected();
    void onTransportDisconnected();
    void onTransportMetrics(double mbps, uint64_t totalBytes);

    // Wireless pairing slots
    void onConnectViaIp();
    void onSwitchToWifi(const std::string& serial);
    void onDisconnectWireless(const std::string& serial);

private:
    std::shared_ptr<adb::AdbClient> m_client;
    std::unique_ptr<adb::AdbDeviceTracker> m_tracker;
    std::unique_ptr<transport::AdbTransport> m_activeTransport;
    std::unique_ptr<MirrorWindow> m_mirrorWindow;
    std::string m_activeSerial;
    std::vector<vysorix::core::Device> m_currentDevices;

    // UI elements
    QLabel* m_statusBadge{nullptr};
    QLabel* m_statusDetails{nullptr};
    QLabel* m_deviceCountBadge{nullptr};
    QWidget* m_emptyStateContainer{nullptr};
    QTableWidget* m_deviceTable{nullptr};
    QPushButton* m_refreshButton{nullptr};
    QPushButton* m_restartAdbButton{nullptr};
    QPushButton* m_connectIpButton{nullptr};
    QLabel* m_adbPathLabel{nullptr};
    QLabel* m_transportMetricsLabel{nullptr};

    void setupUi();
    void applyTheme();
    void updateEmptyState(bool isEmpty);
};

} // namespace vysorix::ui
