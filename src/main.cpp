#include "adb/AdbClient.h"
#include "core/Device.h"
#include "ui/MainWindow.h"

#include <QApplication>
#include <QMetaType>
#include <memory>
#include <vector>

Q_DECLARE_METATYPE(vysorix::core::Device)
Q_DECLARE_METATYPE(std::vector<vysorix::core::Device>)

int main(int argc, char* argv[]) {
    QApplication app(argc, argv);
    app.setApplicationName(QStringLiteral("Vysorix"));
    app.setApplicationVersion(QStringLiteral("0.1.0-phase1"));
    app.setOrganizationName(QStringLiteral("Vysorix"));

    qRegisterMetaType<vysorix::core::Device>("vysorix::core::Device");
    qRegisterMetaType<std::vector<vysorix::core::Device>>("std::vector<vysorix::core::Device>");

    auto adbClient = std::make_shared<vysorix::adb::AdbClient>();
    vysorix::ui::MainWindow mainWindow(adbClient);
    mainWindow.show();

    return app.exec();
}
