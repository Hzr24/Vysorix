#include "MainWindow.h"
#include "MirrorWindow.h"

#include <QDialog>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QHeaderView>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPushButton>
#include <QTableWidget>
#include <QVBoxLayout>
#include <QFrame>
#include <QStatusBar>
#include <QStyle>
#include <thread>
#include <chrono>
#include <iostream>

namespace vysorix::ui {

MainWindow::MainWindow(std::shared_ptr<adb::AdbClient> client, QWidget* parent)
    : QMainWindow(parent)
    , m_client(std::move(client)) {
    setupUi();
    applyTheme();

    // Start background ADB tracker thread
    m_tracker = std::make_unique<adb::AdbDeviceTracker>(m_client, this);

    connect(m_tracker.get(), &adb::AdbDeviceTracker::devicesUpdated,
            this, &MainWindow::onDevicesUpdated);
    connect(m_tracker.get(), &adb::AdbDeviceTracker::deviceConnected,
            this, &MainWindow::onDeviceConnected);
    connect(m_tracker.get(), &adb::AdbDeviceTracker::deviceDisconnected,
            this, &MainWindow::onDeviceDisconnected);
    connect(m_tracker.get(), &adb::AdbDeviceTracker::serverStatusChanged,
            this, &MainWindow::onServerStatusChanged);

    m_tracker->start();
}

MainWindow::~MainWindow() {
    if (m_tracker) {
        m_tracker->stop();
        m_tracker->wait();
    }
}

void MainWindow::setupUi() {
    setWindowTitle(QStringLiteral("Vysorix — Ultra-Low Latency Android Mirroring"));
    resize(980, 640);
    setMinimumSize(840, 520);

    auto* centralWidget = new QWidget(this);
    setCentralWidget(centralWidget);

    auto* mainLayout = new QVBoxLayout(centralWidget);
    mainLayout->setContentsMargins(28, 24, 28, 20);
    mainLayout->setSpacing(20);

    // --- Header Section ---
    auto* headerLayout = new QHBoxLayout();
    headerLayout->setSpacing(16);

    // Logo + Brand Title block
    auto* logoLayout = new QHBoxLayout();
    logoLayout->setSpacing(12);

    auto* logoBox = new QLabel(QStringLiteral("⚡"), this);
    logoBox->setObjectName(QStringLiteral("brandLogo"));
    logoBox->setAlignment(Qt::AlignCenter);
    logoBox->setFixedSize(38, 38);

    auto* titleLayout = new QVBoxLayout();
    titleLayout->setSpacing(2);

    auto* titleRow = new QHBoxLayout();
    titleRow->setSpacing(8);

    auto* titleLabel = new QLabel(QStringLiteral("VYSORIX"), this);
    titleLabel->setObjectName(QStringLiteral("brandTitle"));

    auto* proBadge = new QLabel(QStringLiteral("HARDWARE ACCELERATED"), this);
    proBadge->setObjectName(QStringLiteral("brandBadge"));

    titleRow->addWidget(titleLabel);
    titleRow->addWidget(proBadge);
    titleRow->addStretch();

    auto* subtitleLabel = new QLabel(QStringLiteral("Direct3D 11 zero-copy video streaming & ultra-low latency touch pipeline"), this);
    subtitleLabel->setObjectName(QStringLiteral("brandSubtitle"));

    titleLayout->addLayout(titleRow);
    titleLayout->addWidget(subtitleLabel);

    logoLayout->addWidget(logoBox);
    logoLayout->addLayout(titleLayout);

    headerLayout->addLayout(logoLayout);
    headerLayout->addStretch();

    // Top Right: ADB Status Card & Header Actions
    auto* topControlsLayout = new QHBoxLayout();
    topControlsLayout->setSpacing(10);

    auto* statusCard = new QFrame(this);
    statusCard->setObjectName(QStringLiteral("statusCard"));
    auto* statusCardLayout = new QVBoxLayout(statusCard);
    statusCardLayout->setContentsMargins(12, 6, 12, 6);
    statusCardLayout->setSpacing(2);
    statusCardLayout->setAlignment(Qt::AlignRight | Qt::AlignVCenter);

    m_statusBadge = new QLabel(QStringLiteral("● Connecting..."), statusCard);
    m_statusBadge->setObjectName(QStringLiteral("statusBadgeConnecting"));

    m_statusDetails = new QLabel(QStringLiteral("127.0.0.1:5037"), statusCard);
    m_statusDetails->setObjectName(QStringLiteral("statusDetails"));
    m_statusDetails->setAlignment(Qt::AlignRight);

    statusCardLayout->addWidget(m_statusBadge);
    statusCardLayout->addWidget(m_statusDetails);
    topControlsLayout->addWidget(statusCard);

    // Header buttons
    m_refreshButton = new QPushButton(QStringLiteral("🔄 Refresh"), this);
    m_refreshButton->setObjectName(QStringLiteral("btnSecondary"));
    m_refreshButton->setToolTip(QStringLiteral("Scan for newly connected USB or Wi-Fi devices"));
    connect(m_refreshButton, &QPushButton::clicked, this, &MainWindow::onRefreshClicked);

    m_restartAdbButton = new QPushButton(QStringLiteral("⚡ Restart ADB"), this);
    m_restartAdbButton->setObjectName(QStringLiteral("btnSecondary"));
    m_restartAdbButton->setToolTip(QStringLiteral("Restart ADB daemon if connection is stalled"));
    connect(m_restartAdbButton, &QPushButton::clicked, this, &MainWindow::onRestartAdbClicked);

    m_connectIpButton = new QPushButton(QStringLiteral("📶 Connect via IP..."), this);
    m_connectIpButton->setObjectName(QStringLiteral("btnPrimary"));
    m_connectIpButton->setToolTip(QStringLiteral("Pair and connect to an Android device over Wi-Fi"));
    connect(m_connectIpButton, &QPushButton::clicked, this, &MainWindow::onConnectViaIp);

    topControlsLayout->addWidget(m_refreshButton);
    topControlsLayout->addWidget(m_restartAdbButton);
    topControlsLayout->addWidget(m_connectIpButton);

    headerLayout->addLayout(topControlsLayout);
    mainLayout->addLayout(headerLayout);

    // --- Separator ---
    auto* sep = new QFrame(this);
    sep->setFrameShape(QFrame::HLine);
    sep->setObjectName(QStringLiteral("separatorLine"));
    mainLayout->addWidget(sep);

    // --- Content Section Header ---
    auto* sectionHeader = new QHBoxLayout();
    sectionHeader->setSpacing(10);

    auto* sectionTitle = new QLabel(QStringLiteral("CONNECTED DEVICES"), this);
    sectionTitle->setObjectName(QStringLiteral("sectionTitle"));

    m_deviceCountBadge = new QLabel(QStringLiteral("0 Devices"), this);
    m_deviceCountBadge->setObjectName(QStringLiteral("deviceCountBadge"));

    sectionHeader->addWidget(sectionTitle);
    sectionHeader->addWidget(m_deviceCountBadge);
    sectionHeader->addStretch();

    mainLayout->addLayout(sectionHeader);

    // Device Table
    m_deviceTable = new QTableWidget(this);
    m_deviceTable->setObjectName(QStringLiteral("deviceTable"));
    m_deviceTable->setColumnCount(5);
    m_deviceTable->setHorizontalHeaderLabels({
        QStringLiteral("Status"),
        QStringLiteral("Device"),
        QStringLiteral("Serial / IP"),
        QStringLiteral("Model"),
        QStringLiteral("Actions")
    });
    m_deviceTable->horizontalHeader()->setSectionResizeMode(0, QHeaderView::ResizeToContents);
    m_deviceTable->horizontalHeader()->setSectionResizeMode(1, QHeaderView::Stretch);
    m_deviceTable->horizontalHeader()->setSectionResizeMode(2, QHeaderView::ResizeToContents);
    m_deviceTable->horizontalHeader()->setSectionResizeMode(3, QHeaderView::ResizeToContents);
    m_deviceTable->horizontalHeader()->setSectionResizeMode(4, QHeaderView::ResizeToContents);
    m_deviceTable->verticalHeader()->setVisible(false);
    m_deviceTable->verticalHeader()->setDefaultSectionSize(54);
    m_deviceTable->setSelectionBehavior(QAbstractItemView::SelectRows);
    m_deviceTable->setSelectionMode(QAbstractItemView::SingleSelection);
    m_deviceTable->setEditTriggers(QAbstractItemView::NoEditTriggers);
    m_deviceTable->setShowGrid(false);

    mainLayout->addWidget(m_deviceTable, 1);

    // --- Empty State Card ---
    m_emptyStateContainer = new QWidget(this);
    m_emptyStateContainer->setObjectName(QStringLiteral("emptyStateCard"));
    auto* emptyLayout = new QVBoxLayout(m_emptyStateContainer);
    emptyLayout->setContentsMargins(36, 36, 36, 36);
    emptyLayout->setSpacing(16);
    emptyLayout->setAlignment(Qt::AlignCenter);

    auto* emptyIcon = new QLabel(QStringLiteral("📱 ⇄ 💻"), m_emptyStateContainer);
    emptyIcon->setObjectName(QStringLiteral("emptyStateIcon"));
    emptyIcon->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(emptyIcon);

    auto* emptyTitle = new QLabel(QStringLiteral("No Android Devices Detected"), m_emptyStateContainer);
    emptyTitle->setObjectName(QStringLiteral("emptyStateTitle"));
    emptyTitle->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(emptyTitle);

    auto* emptyDesc = new QLabel(
        QStringLiteral("Connect your phone or tablet via USB cable or local Wi-Fi network to start mirroring."),
        m_emptyStateContainer
    );
    emptyDesc->setObjectName(QStringLiteral("emptyStateDesc"));
    emptyDesc->setAlignment(Qt::AlignCenter);
    emptyLayout->addWidget(emptyDesc);

    // 3 Step cards
    auto* stepsLayout = new QHBoxLayout();
    stepsLayout->setSpacing(14);
    stepsLayout->setAlignment(Qt::AlignCenter);

    auto makeStep = [this, stepsLayout](const QString& badge, const QString& title, const QString& text) {
        auto* card = new QFrame(m_emptyStateContainer);
        card->setObjectName(QStringLiteral("emptyStepCard"));
        card->setFixedWidth(220);
        auto* cl = new QVBoxLayout(card);
        cl->setContentsMargins(14, 14, 14, 14);
        cl->setSpacing(5);

        auto* b = new QLabel(badge, card);
        b->setObjectName(QStringLiteral("stepNumBadge"));
        cl->addWidget(b);

        auto* t = new QLabel(title, card);
        t->setObjectName(QStringLiteral("stepTitle"));
        cl->addWidget(t);

        auto* d = new QLabel(text, card);
        d->setObjectName(QStringLiteral("stepDesc"));
        d->setWordWrap(true);
        cl->addWidget(d);

        stepsLayout->addWidget(card);
    };

    makeStep(QStringLiteral("STEP 1"), QStringLiteral("Plug in or Connect"), QStringLiteral("Connect via USB cable or join the same Wi-Fi network as this PC."));
    makeStep(QStringLiteral("STEP 2"), QStringLiteral("Enable Debugging"), QStringLiteral("Open Settings > Developer options and toggle USB Debugging ON."));
    makeStep(QStringLiteral("STEP 3"), QStringLiteral("Authorize PC"), QStringLiteral("Tap 'Always allow from this computer' on your phone when prompted."));

    emptyLayout->addLayout(stepsLayout);

    auto* emptyBtnLayout = new QHBoxLayout();
    emptyBtnLayout->setSpacing(12);
    emptyBtnLayout->setAlignment(Qt::AlignCenter);

    auto* emptyScanBtn = new QPushButton(QStringLiteral("🔄 Scan for Devices"), m_emptyStateContainer);
    emptyScanBtn->setObjectName(QStringLiteral("btnSecondary"));
    connect(emptyScanBtn, &QPushButton::clicked, this, &MainWindow::onRefreshClicked);
    emptyBtnLayout->addWidget(emptyScanBtn);

    auto* emptyConnectIp = new QPushButton(QStringLiteral("📶 Connect via IP..."), m_emptyStateContainer);
    emptyConnectIp->setObjectName(QStringLiteral("btnPrimary"));
    connect(emptyConnectIp, &QPushButton::clicked, this, &MainWindow::onConnectViaIp);
    emptyBtnLayout->addWidget(emptyConnectIp);

    auto* emptyRestartAdb = new QPushButton(QStringLiteral("⚡ Restart ADB Server"), m_emptyStateContainer);
    emptyRestartAdb->setObjectName(QStringLiteral("btnSecondary"));
    connect(emptyRestartAdb, &QPushButton::clicked, this, &MainWindow::onRestartAdbClicked);
    emptyBtnLayout->addWidget(emptyRestartAdb);

    emptyLayout->addLayout(emptyBtnLayout);
    mainLayout->addWidget(m_emptyStateContainer, 1);

    updateEmptyState(true);

    // --- Footer Section ---
    auto* footerLayout = new QHBoxLayout();
    footerLayout->setSpacing(12);

    m_adbPathLabel = new QLabel(QStringLiteral("ADB: %1").arg(QString::fromStdString(m_client->adbPath())), this);
    m_adbPathLabel->setObjectName(QStringLiteral("adbPathLabel"));
    footerLayout->addWidget(m_adbPathLabel);

    footerLayout->addStretch();

    m_transportMetricsLabel = new QLabel(QStringLiteral(""), this);
    m_transportMetricsLabel->setObjectName(QStringLiteral("transportMetricsLabel"));
    footerLayout->addWidget(m_transportMetricsLabel);

    mainLayout->addLayout(footerLayout);
}

void MainWindow::applyTheme() {
    setStyleSheet(QStringLiteral(
        "QMainWindow { background-color: #0b0e14; }"
        "QWidget { font-family: 'Segoe UI', Inter, -apple-system, sans-serif; color: #e2e8f0; }"
        
        "#brandLogo { "
        "   background: qlineargradient(x1:0, y1:0, x2:1, y2:1, stop:0 #6366f1, stop:1 #8b5cf6); "
        "   border-radius: 9px; "
        "   color: #ffffff; "
        "   font-size: 19px; "
        "   font-weight: 800; "
        "} "
        "#brandTitle { font-size: 22px; font-weight: 800; letter-spacing: 1.5px; color: #818cf8; }"
        "#brandBadge { "
        "   background-color: rgba(99, 102, 241, 0.15); "
        "   color: #a5b4fc; "
        "   font-size: 10px; "
        "   font-weight: 700; "
        "   letter-spacing: 0.8px; "
        "   border: 1px solid rgba(99, 102, 241, 0.35); "
        "   border-radius: 4px; "
        "   padding: 2px 7px; "
        "} "
        "#brandSubtitle { font-size: 12px; color: #94a3b8; }"
        
        "#statusCard { "
        "   background-color: #111622; "
        "   border: 1px solid #1e2536; "
        "   border-radius: 8px; "
        "} "
        "#statusBadgeOnline { "
        "   background-color: rgba(16, 185, 129, 0.15); "
        "   color: #10b981; "
        "   font-size: 11px; "
        "   font-weight: 600; "
        "   border: 1px solid rgba(16, 185, 129, 0.3); "
        "   border-radius: 10px; "
        "   padding: 3px 10px; "
        "} "
        "#statusBadgeOffline { "
        "   background-color: rgba(239, 68, 68, 0.15); "
        "   color: #ef4444; "
        "   font-size: 11px; "
        "   font-weight: 600; "
        "   border: 1px solid rgba(239, 68, 68, 0.3); "
        "   border-radius: 10px; "
        "   padding: 3px 10px; "
        "} "
        "#statusBadgeConnecting { "
        "   background-color: rgba(245, 158, 11, 0.15); "
        "   color: #f59e0b; "
        "   font-size: 11px; "
        "   font-weight: 600; "
        "   border: 1px solid rgba(245, 158, 11, 0.3); "
        "   border-radius: 10px; "
        "   padding: 3px 10px; "
        "} "
        "#statusDetails { font-size: 10px; color: #64748b; font-family: Consolas, monospace; }"
        
        "#separatorLine { border: none; background-color: #1e2536; height: 1px; }"
        "#sectionTitle { font-size: 12px; font-weight: 700; letter-spacing: 1px; color: #94a3b8; }"
        "#deviceCountBadge { "
        "   background-color: #161b26; "
        "   color: #94a3b8; "
        "   font-size: 11px; "
        "   font-weight: 600; "
        "   border: 1px solid #262f40; "
        "   border-radius: 10px; "
        "   padding: 2px 9px; "
        "} "
        
        "QTableWidget { "
        "   background-color: #111622; "
        "   border: 1px solid #1e2536; "
        "   border-radius: 10px; "
        "   gridline-color: transparent; "
        "} "
        "QTableWidget::item { "
        "   padding: 8px 12px; "
        "   border-bottom: 1px solid #182030; "
        "} "
        "QTableWidget::item:selected { "
        "   background-color: #1a2233; "
        "} "
        "QHeaderView::section { "
        "   background-color: #0e121b; "
        "   color: #94a3b8; "
        "   font-size: 11px; "
        "   font-weight: 700; "
        "   padding: 10px 12px; "
        "   border: none; "
        "   border-bottom: 1px solid #1e2536; "
        "} "
        
        "#emptyStateCard { "
        "   background-color: #111622; "
        "   border: 1px solid #1e2536; "
        "   border-radius: 12px; "
        "} "
        "#emptyStateIcon { font-size: 38px; } "
        "#emptyStateTitle { font-size: 18px; font-weight: 700; color: #f1f5f9; } "
        "#emptyStateDesc { font-size: 13px; color: #94a3b8; } "
        "#emptyStepCard { "
        "   background-color: #161b26; "
        "   border: 1px solid #262f40; "
        "   border-radius: 8px; "
        "} "
        "#stepNumBadge { color: #818cf8; font-size: 10px; font-weight: 800; letter-spacing: 1px; } "
        "#stepTitle { color: #f1f5f9; font-size: 13px; font-weight: 600; } "
        "#stepDesc { color: #94a3b8; font-size: 11px; } "
        
        "QPushButton { "
        "   border-radius: 6px; "
        "   padding: 7px 14px; "
        "   font-size: 12px; "
        "   font-weight: 600; "
        "} "
        "#btnPrimary { "
        "   background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #4f46e5, stop:1 #6366f1); "
        "   color: #ffffff; "
        "   border: 1px solid #6366f1; "
        "} "
        "#btnPrimary:hover { "
        "   background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #4338ca, stop:1 #4f46e5); "
        "   border-color: #818cf8; "
        "} "
        "#btnPrimary:pressed { "
        "   background-color: #3730a3; "
        "} "
        "#btnSecondary { "
        "   background-color: #161b26; "
        "   color: #cbd5e1; "
        "   border: 1px solid #262f40; "
        "} "
        "#btnSecondary:hover { "
        "   background-color: #1e2536; "
        "   border-color: #3b4559; "
        "   color: #ffffff; "
        "} "
        "#btnSecondary:pressed { "
        "   background-color: #111622; "
        "} "
        
        "#btnActionMirror { "
        "   background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #4f46e5, stop:1 #6366f1); "
        "   color: #ffffff; "
        "   border: none; "
        "   padding: 6px 14px; "
        "} "
        "#btnActionMirror:hover { "
        "   background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #4338ca, stop:1 #4f46e5); "
        "} "
        "#btnActionStop { "
        "   background-color: #dc2626; "
        "   color: #ffffff; "
        "   border: none; "
        "   padding: 6px 14px; "
        "} "
        "#btnActionStop:hover { "
        "   background-color: #ef4444; "
        "} "
        "#btnActionDisabled { "
        "   background-color: #161b26; "
        "   color: #64748b; "
        "   border: 1px solid #262f40; "
        "   padding: 6px 12px; "
        "} "
        "#btnSwitchWifi { "
        "   background-color: rgba(99, 102, 241, 0.12); "
        "   color: #a5b4fc; "
        "   border: 1px solid rgba(99, 102, 241, 0.35); "
        "   border-radius: 5px; "
        "   padding: 5px 11px; "
        "   font-size: 11px; "
        "   font-weight: 600; "
        "} "
        "#btnSwitchWifi:hover { background-color: rgba(99, 102, 241, 0.25); } "
        "#btnDisconnectWifi { "
        "   background-color: rgba(239, 68, 68, 0.12); "
        "   color: #f87171; "
        "   border: 1px solid rgba(239, 68, 68, 0.35); "
        "   border-radius: 5px; "
        "   padding: 5px 11px; "
        "   font-size: 11px; "
        "   font-weight: 600; "
        "} "
        "#btnDisconnectWifi:hover { background-color: rgba(239, 68, 68, 0.25); } "
        
        "#adbPathLabel { font-size: 11px; color: #64748b; font-family: Consolas, monospace; } "
        "#transportMetricsLabel { font-size: 11px; font-weight: 600; color: #10b981; font-family: Consolas, monospace; } "
        
        "QStatusBar { "
        "   background-color: #0e121b; "
        "   color: #94a3b8; "
        "   border-top: 1px solid #1e2536; "
        "   font-size: 11px; "
        "   padding: 2px 8px; "
        "} "
    ));
}

void MainWindow::updateEmptyState(bool isEmpty) {
    if (m_emptyStateContainer) {
        m_emptyStateContainer->setVisible(isEmpty);
    }
    if (m_deviceTable) {
        m_deviceTable->setVisible(!isEmpty);
    }
}

void MainWindow::onDevicesUpdated(const std::vector<vysorix::core::Device>& devices) {
    // Always persist the latest device list so internal callers that pass
    // m_currentDevices back into this function see current data.
    m_currentDevices = devices;

    if (m_deviceCountBadge) {
        m_deviceCountBadge->setText(devices.empty()
            ? QStringLiteral("0 Devices")
            : QStringLiteral("%1 Device%2").arg(devices.size()).arg(devices.size() == 1 ? "" : "s"));
    }

    m_deviceTable->setRowCount(0);

    if (devices.empty()) {
        updateEmptyState(true);
        return;
    }

    updateEmptyState(false);
    m_deviceTable->setRowCount(static_cast<int>(devices.size()));

    for (int row = 0; row < static_cast<int>(devices.size()); ++row) {
        m_deviceTable->setRowHeight(row, 52);
        const auto& dev = devices[static_cast<size_t>(row)];
        const bool isActive = (m_mirrorWindow && m_activeSerial == dev.serial);

        // Col 0: Status Pill
        QString statusText;
        QString statusColor;
        if (isActive) {
            statusText = QString::fromUtf8("⚡ Streaming");
            statusColor = QStringLiteral("#818cf8");
        } else {
            switch (dev.state) {
                case core::DeviceState::Device:
                    statusText = dev.isWireless()
                        ? QString::fromUtf8("📶 Wi-Fi Ready")
                        : QString::fromUtf8("🔌 USB Ready");
                    statusColor = QStringLiteral("#10b981");
                    break;
                case core::DeviceState::Unauthorized:
                    statusText = QString::fromUtf8("⚠️ Unauthorized");
                    statusColor = QStringLiteral("#f59e0b");
                    break;
                case core::DeviceState::Offline:
                    statusText = QString::fromUtf8("⚪ Offline");
                    statusColor = QStringLiteral("#8b949e");
                    break;
                case core::DeviceState::Authorizing:
                    statusText = QString::fromUtf8("🔄 Authorizing");
                    statusColor = QStringLiteral("#3b82f6");
                    break;
                default:
                    statusText = QString::fromUtf8("⚫ Unknown");
                    statusColor = QStringLiteral("#6e7681");
                    break;
            }
        }

        auto* statusItem = new QTableWidgetItem(statusText);
        statusItem->setFont(QFont(QStringLiteral("Segoe UI"), 10, QFont::DemiBold));
        statusItem->setForeground(QColor(statusColor));
        m_deviceTable->setItem(row, 0, statusItem);

        // Col 1: Device Name
        auto* nameItem = new QTableWidgetItem(QString::fromStdString(dev.displayName()));
        nameItem->setFont(QFont(QStringLiteral("Segoe UI"), 10, QFont::Bold));
        m_deviceTable->setItem(row, 1, nameItem);

        // Col 2: Serial
        auto* serialItem = new QTableWidgetItem(QString::fromStdString(dev.serial));
        QFont monoFont(QStringLiteral("Consolas"), 9);
        serialItem->setFont(monoFont);
        m_deviceTable->setItem(row, 2, serialItem);

        // Col 3: Product ID
        auto* prodItem = new QTableWidgetItem(QString::fromStdString(dev.product.empty() ? dev.device : dev.product));
        prodItem->setFont(monoFont);
        prodItem->setForeground(QColor(QStringLiteral("#8b949e")));
        m_deviceTable->setItem(row, 3, prodItem);

        // Col 4: Action Button(s) — mirror action + optional wireless switching button
        auto* actionContainer = new QWidget(this);
        auto* actionLayout = new QHBoxLayout(actionContainer);
        actionLayout->setContentsMargins(4, 2, 4, 2);
        actionLayout->setSpacing(6);

        auto* actionBtn = new QPushButton(this);
        if (dev.isReady()) {
            const bool isActive = (m_mirrorWindow && m_activeSerial == dev.serial);
            if (isActive) {
                actionBtn->setText(QStringLiteral("Stop Mirroring"));
                actionBtn->setObjectName(QStringLiteral("btnActionStop"));
                actionBtn->setToolTip(QStringLiteral("Close active mirror window and stop stream"));
            } else {
                actionBtn->setText(QStringLiteral("Start Mirroring"));
                actionBtn->setObjectName(QStringLiteral("btnActionMirror"));
                actionBtn->setToolTip(QStringLiteral("Launch Direct3D 11 zero-copy mirroring viewport"));
            }
            connect(actionBtn, &QPushButton::clicked, this, [this, serial = dev.serial]() {
                onToggleMirroring(serial);
            });

            // Secondary wireless button
            if (dev.isWireless()) {
                auto* wifiBtn = new QPushButton(QStringLiteral("✕ Disconnect Wi-Fi"), this);
                wifiBtn->setObjectName(QStringLiteral("btnDisconnectWifi"));
                wifiBtn->setToolTip(QStringLiteral("Disconnect this wireless ADB device"));
                connect(wifiBtn, &QPushButton::clicked, this, [this, serial = dev.serial]() {
                    onDisconnectWireless(serial);
                });
                actionLayout->addWidget(actionBtn);
                actionLayout->addWidget(wifiBtn);
            } else {
                auto* wifiBtn = new QPushButton(QString::fromUtf8("📶 Switch to Wi-Fi"), this);
                wifiBtn->setObjectName(QStringLiteral("btnSwitchWifi"));
                wifiBtn->setToolTip(QStringLiteral("Enable wireless ADB mode and pair over Wi-Fi"));
                connect(wifiBtn, &QPushButton::clicked, this, [this, serial = dev.serial]() {
                    onSwitchToWifi(serial);
                });
                actionLayout->addWidget(actionBtn);
                actionLayout->addWidget(wifiBtn);
            }
        } else if (dev.state == core::DeviceState::Unauthorized) {
            actionBtn->setText(QStringLiteral("Confirm RSA on Phone"));
            actionBtn->setObjectName(QStringLiteral("btnActionDisabled"));
            actionBtn->setEnabled(false);
            actionLayout->addWidget(actionBtn);
        } else {
            actionBtn->setText(QStringLiteral("Unavailable"));
            actionBtn->setObjectName(QStringLiteral("btnActionDisabled"));
            actionBtn->setEnabled(false);
            actionLayout->addWidget(actionBtn);
        }
        m_deviceTable->setCellWidget(row, 4, actionContainer);
    }
}

void MainWindow::onToggleMirroring(const std::string& serial, const std::string& targetIp) {
    if (m_mirrorWindow && m_activeSerial == serial) {
        // Stop current mirror window
        statusBar()->showMessage(QStringLiteral("Closing mirror viewport..."), 2000);
        m_mirrorWindow->close();
        m_mirrorWindow.reset();
        m_activeSerial.clear();
        m_transportMetricsLabel->setText(QStringLiteral(""));
        onDevicesUpdated(m_currentDevices);
    } else {
        if (m_mirrorWindow) {
            m_mirrorWindow->close();
            m_mirrorWindow.reset();
        }

        std::string devName = serial;
        for (const auto& d : m_currentDevices) {
            if (d.serial == serial) {
                devName = d.displayName();
                break;
            }
        }

        m_activeSerial = serial;
        m_mirrorWindow = std::make_unique<MirrorWindow>(m_client, serial, devName, targetIp);

        connect(m_mirrorWindow.get(), &MirrorWindow::transportConnectedChanged,
                this, [this](bool connected) {
            if (!connected) {
                m_transportMetricsLabel->setText(QStringLiteral("⚠ Transport disconnected — retrying..."));
            } else {
                m_transportMetricsLabel->setText(QStringLiteral(""));
            }
        });

        m_mirrorWindow->show();
        m_mirrorWindow->startStreaming();

        const QString connType = targetIp.empty()
            ? (serial.find(':') != std::string::npos
               ? QStringLiteral("📶 Wi-Fi")
               : QStringLiteral("🔌 USB"))
            : QStringLiteral("📶 Direct Wi-Fi");
        statusBar()->showMessage(
            QStringLiteral("Connecting to %1 via %2 (port 27183)...")
                .arg(QString::fromStdString(devName), connType), 0);
        onDevicesUpdated(m_currentDevices);
    }
}

void MainWindow::onTransportConnected() {
    statusBar()->showMessage(QStringLiteral("Transport connected (TCP_NODELAY enabled)"), 4000);
    onDevicesUpdated(m_currentDevices);
}

void MainWindow::onTransportDisconnected() {
    statusBar()->showMessage(QStringLiteral("Transport disconnected"), 3000);
    m_transportMetricsLabel->setText(QStringLiteral(""));
    onDevicesUpdated(m_currentDevices);
}

void MainWindow::onTransportMetrics(double mbps, uint64_t totalBytes) {
    double totalMb = totalBytes / (1024.0 * 1024.0);
    m_transportMetricsLabel->setText(
        QStringLiteral("⚡ %1 Mbps | Received: %2 MB")
            .arg(mbps, 0, 'f', 2)
            .arg(totalMb, 0, 'f', 2)
    );
}

// ---------------------------------------------------------------------------
// Wireless pairing slots
// ---------------------------------------------------------------------------

void MainWindow::onConnectViaIp() {
    auto* dlg = new QDialog(this);
    dlg->setWindowTitle(QStringLiteral("Connect Wireless Device — Vysorix"));
    dlg->setModal(true);
    dlg->setFixedWidth(400);
    dlg->setStyleSheet(QStringLiteral(
        "QDialog { background-color: #0b0e14; color: #e2e8f0; }"
        "QLabel { color: #94a3b8; font-size: 12px; }"
        "QLineEdit { "
        "   background-color: #111622; color: #f1f5f9; "
        "   border: 1px solid #1e2536; border-radius: 6px; "
        "   padding: 8px 12px; font-size: 13px; font-family: Consolas, monospace; "
        "}"
        "QLineEdit:focus { border-color: #6366f1; background-color: #161b26; }"
        "QPushButton { "
        "   background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #4f46e5, stop:1 #6366f1); "
        "   color: white; border: none; border-radius: 6px; "
        "   padding: 8px 22px; font-size: 12px; font-weight: 600; "
        "}"
        "QPushButton:hover { background: qlineargradient(x1:0, y1:0, x2:1, y2:0, stop:0 #4338ca, stop:1 #4f46e5); }"
        "QPushButton[text=\"Cancel\"] { "
        "   background: #161b26; color: #94a3b8; "
        "   border: 1px solid #262f40; "
        "}"
        "QPushButton[text=\"Cancel\"]:hover { background-color: #1e2536; color: #f1f5f9; }"
        "#quickPortBtn { "
        "   background: #161b26; color: #818cf8; "
        "   border: 1px solid #262f40; border-radius: 4px; "
        "   padding: 4px 8px; font-size: 11px; font-family: Consolas, monospace; "
        "}"
        "#quickPortBtn:hover { background-color: #1e2536; }"
    ));

    auto* layout = new QVBoxLayout(dlg);
    layout->setContentsMargins(24, 22, 24, 22);
    layout->setSpacing(16);

    auto* titleLabel = new QLabel(QStringLiteral("📶 Connect Wireless Device"), dlg);
    titleLabel->setStyleSheet(QStringLiteral("font-size: 16px; font-weight: 700; color: #f1f5f9;"));
    layout->addWidget(titleLabel);

    auto* descLabel = new QLabel(
        QStringLiteral("Enter the IP address shown in the Vysorix app on your phone.\n"
                       "Ensure your phone and PC are connected to the same Wi-Fi network."),
        dlg
    );
    descLabel->setStyleSheet(QStringLiteral("color: #94a3b8; font-size: 12px; line-height: 1.4;"));
    descLabel->setWordWrap(true);
    layout->addWidget(descLabel);

    auto* form = new QFormLayout();
    form->setSpacing(12);

    auto* ipEdit = new QLineEdit(dlg);
    ipEdit->setPlaceholderText(QStringLiteral("e.g. 192.168.1.105"));
    ipEdit->setObjectName(QStringLiteral("ipEdit"));
    form->addRow(QStringLiteral("Phone IP:"), ipEdit);

    auto* portContainer = new QWidget(dlg);
    auto* portLayout = new QHBoxLayout(portContainer);
    portLayout->setContentsMargins(0, 0, 0, 0);
    portLayout->setSpacing(8);

    auto* portEdit = new QLineEdit(portContainer);
    portEdit->setText(QStringLiteral("5555"));
    portEdit->setObjectName(QStringLiteral("portEdit"));
    portLayout->addWidget(portEdit, 1);

    auto* port5555Btn = new QPushButton(QStringLiteral("5555"), portContainer);
    port5555Btn->setObjectName(QStringLiteral("quickPortBtn"));
    port5555Btn->setToolTip(QStringLiteral("Standard ADB TCP/IP port"));
    connect(port5555Btn, &QPushButton::clicked, portEdit, [portEdit]() { portEdit->setText(QStringLiteral("5555")); });
    portLayout->addWidget(port5555Btn);

    form->addRow(QStringLiteral("ADB Port:"), portContainer);
    layout->addLayout(form);

    auto* btnBox = new QHBoxLayout();
    auto* cancelBtn = new QPushButton(QStringLiteral("Cancel"), dlg);
    auto* connectBtn = new QPushButton(QStringLiteral("Connect"), dlg);
    btnBox->addStretch();
    btnBox->addWidget(cancelBtn);
    btnBox->addWidget(connectBtn);
    layout->addLayout(btnBox);

    connect(cancelBtn, &QPushButton::clicked, dlg, &QDialog::reject);
    connect(connectBtn, &QPushButton::clicked, dlg, [this, dlg, ipEdit, portEdit]() {
        const QString ip = ipEdit->text().trimmed();
        const QString portStr = portEdit->text().trimmed();
        if (ip.isEmpty()) return;
        int port = portStr.isEmpty() ? 5555 : portStr.toInt();
        dlg->accept();

        statusBar()->showMessage(
            QStringLiteral("Connecting to %1:%2...").arg(ip).arg(port), 0);

        const std::string ipStd = ip.toStdString();
        const int portInt = port;

        // Run ADB connect in background thread to avoid blocking UI
        std::thread([this, ipStd, portInt]() {
            bool ok = m_client->connectWireless(ipStd, portInt);
            if (!ok) {
                // If direct connect failed, check if any currently attached USB device can be switched to TCP/IP
                for (const auto& d : m_currentDevices) {
                    if (d.isReady() && !d.isWireless()) {
                        (void)m_client->enableWirelessMode(d.serial, portInt);
                        std::this_thread::sleep_for(std::chrono::milliseconds(1200));
                        ok = m_client->connectWireless(ipStd, portInt);
                        if (ok) break;
                    }
                }
            }

            QMetaObject::invokeMethod(this, [this, ok, ipStd, portInt]() {
                if (ok) {
                    statusBar()->showMessage(
                        QStringLiteral("📶 Connected to %1:%2 — use Start Mirroring")
                            .arg(QString::fromStdString(ipStd)).arg(portInt),
                        6000);
                    if (m_tracker) m_tracker->triggerRefresh();
                } else {
                    statusBar()->showMessage(
                        QStringLiteral("❌ Could not connect to %1:%2 — enable Wireless Debugging on phone or use 'Switch to Wi-Fi' via USB first")
                            .arg(QString::fromStdString(ipStd)).arg(portInt),
                        10000);
                }
            }, Qt::QueuedConnection);
        }).detach();
    });

    ipEdit->setFocus();
    dlg->exec();
    dlg->deleteLater();
}

void MainWindow::onSwitchToWifi(const std::string& serial) {
    std::string devName = serial;
    for (const auto& d : m_currentDevices) {
        if (d.serial == serial) { devName = d.displayName(); break; }
    }

    statusBar()->showMessage(
        QStringLiteral("Fetching Wi-Fi IP for %1...").arg(QString::fromStdString(devName)), 0);

    // Run blocking ADB operations off the UI thread
    std::thread([this, serial, devName]() {
        // Step 1: Get phone's Wi-Fi IP
        auto ipOpt = m_client->getDeviceIpAddress(serial);
        if (!ipOpt.has_value()) {
            QMetaObject::invokeMethod(this, [this, devName]() {
                statusBar()->showMessage(
                    QStringLiteral("❌ Could not determine Wi-Fi IP for %1. Is the phone connected to Wi-Fi?")
                        .arg(QString::fromStdString(devName)),
                    8000);
            }, Qt::QueuedConnection);
            return;
        }
        const std::string ip = ipOpt.value();

        // Step 2: Enable TCP/IP mode (switches device off USB transport)
        QMetaObject::invokeMethod(this, [this, ip]() {
            statusBar()->showMessage(
                QStringLiteral("Enabling wireless mode (IP: %1)...")
                    .arg(QString::fromStdString(ip)), 0);
        }, Qt::QueuedConnection);

        bool ok = m_client->enableWirelessMode(serial, 5555);
        if (!ok) {
            QMetaObject::invokeMethod(this, [this, devName]() {
                statusBar()->showMessage(
                    QStringLiteral("❌ Failed to enable wireless mode for %1")
                        .arg(QString::fromStdString(devName)),
                    8000);
            }, Qt::QueuedConnection);
            return;
        }

        // Step 3: Short pause for the device's TCP listener to start
        std::this_thread::sleep_for(std::chrono::milliseconds(1500));

        // Step 4: Connect ADB daemon to the wireless device
        bool connected = m_client->connectWireless(ip, 5555);

        QMetaObject::invokeMethod(this, [this, connected, ip, devName]() {
            if (connected) {
                statusBar()->showMessage(
                    QStringLiteral("📶 Wireless mode enabled for %1 (%2) — you may now unplug USB!")
                        .arg(QString::fromStdString(devName),
                             QString::fromStdString(ip)),
                    10000);
            } else {
                statusBar()->showMessage(
                    QStringLiteral("❌ ADB wireless connect failed for %1 (%2). Try \"Connect via IP\" manually.")
                        .arg(QString::fromStdString(devName),
                             QString::fromStdString(ip)),
                    8000);
            }
            if (m_tracker) m_tracker->triggerRefresh();
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onDisconnectWireless(const std::string& serial) {
    // Extract IP from the wireless serial ("192.168.1.100:5555")
    const auto colon = serial.rfind(':');
    if (colon == std::string::npos) return;
    const std::string ip   = serial.substr(0, colon);
    const int port = std::stoi(serial.substr(colon + 1));

    if (m_mirrorWindow && m_activeSerial == serial) {
        m_mirrorWindow->close();
        m_mirrorWindow.reset();
        m_activeSerial.clear();
    }

    std::thread([this, ip, port]() {
        (void)m_client->disconnectWireless(ip, port);
        QMetaObject::invokeMethod(this, [this, ip]() {
            statusBar()->showMessage(
                QStringLiteral("Disconnected wireless device %1")
                    .arg(QString::fromStdString(ip)),
                4000);
            if (m_tracker) m_tracker->triggerRefresh();
        }, Qt::QueuedConnection);
    }).detach();
}

void MainWindow::onDeviceConnected(const vysorix::core::Device& device) {
    statusBar()->showMessage(
        QStringLiteral("Device connected: %1 (%2)").arg(
            QString::fromStdString(device.displayName()),
            QString::fromStdString(device.serial)
        ),
        4000
    );
}

void MainWindow::onDeviceDisconnected(const QString& serial) {
    statusBar()->showMessage(QStringLiteral("Device disconnected: %1").arg(serial), 4000);
}

void MainWindow::onServerStatusChanged(bool running, const QString& statusMessage) {
    if (running) {
        m_statusBadge->setText(QStringLiteral("● ADB Server Online"));
        m_statusBadge->setObjectName(QStringLiteral("statusBadgeOnline"));
    } else {
        m_statusBadge->setText(QStringLiteral("● ADB Server Offline"));
        m_statusBadge->setObjectName(QStringLiteral("statusBadgeOffline"));
    }
    // Re-polish to apply style change
    m_statusBadge->style()->unpolish(m_statusBadge);
    m_statusBadge->style()->polish(m_statusBadge);

    m_statusDetails->setText(statusMessage);
}

void MainWindow::onRefreshClicked() {
    if (m_tracker) {
        m_tracker->triggerRefresh();
    }
}

void MainWindow::onRestartAdbClicked() {
    m_refreshButton->setEnabled(false);
    m_restartAdbButton->setEnabled(false);
    m_statusBadge->setText(QStringLiteral("● Restarting ADB..."));
    m_statusBadge->setObjectName(QStringLiteral("statusBadgeConnecting"));
    m_statusBadge->style()->unpolish(m_statusBadge);
    m_statusBadge->style()->polish(m_statusBadge);

    if (m_client) {
        if (!m_client->restartServer()) {
            statusBar()->showMessage(QStringLiteral("Failed to restart ADB server"), 4000);
        }
    }
    if (m_tracker) {
        m_tracker->triggerRefresh();
    }

    m_refreshButton->setEnabled(true);
    m_restartAdbButton->setEnabled(true);
}

} // namespace vysorix::ui
