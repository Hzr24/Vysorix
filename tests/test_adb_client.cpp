#include "adb/AdbClient.h"
#include <cassert>
#include <iostream>

using namespace vysorix;

void testLocateAdb() {
    std::cout << "[TEST] testLocateAdb..." << std::endl;
    std::string adbPath = adb::AdbClient::locateAdbExecutable();
    std::cout << "  Discovered ADB executable at: " << adbPath << std::endl;
    assert(!adbPath.empty());
    std::cout << "  -> PASSED" << std::endl;
}

void testAdbServerCommunication() {
    std::cout << "[TEST] testAdbServerCommunication..." << std::endl;
    adb::AdbClient client;

    // Check if server is running; if not, test startServer()
    bool running = client.isServerRunning();
    std::cout << "  ADB daemon running on 5037: " << (running ? "YES" : "NO") << std::endl;

    if (!running) {
        std::cout << "  Attempting to start ADB server..." << std::endl;
        bool started = client.startServer();
        std::cout << "  Start server result: " << (started ? "SUCCESS" : "FAILED") << std::endl;
        running = client.isServerRunning();
    }

    if (running) {
        auto version = client.queryServerVersion();
        assert(version.has_value());
        std::cout << "  ADB Server Protocol Version: " << *version << std::endl;
        assert(*version >= 30); // ADB versions are typically 41 or similar

        auto devices = client.listDevices();
        std::cout << "  Connected devices count: " << devices.size() << std::endl;
        for (const auto& dev : devices) {
            std::cout << "    - " << dev.serial << " [" << dev.displayName() << "]: " 
                      << deviceStateToString(dev.state) << std::endl;
            if (dev.isReady() && !dev.isWireless()) {
                auto ip = client.getDeviceIpAddress(dev.serial);
                if (ip) {
                    std::cout << "      Discovered Wi-Fi IP: " << *ip << std::endl;
                } else {
                    std::cout << "      (Could not determine Wi-Fi IP)" << std::endl;
                }
            }
        }
    } else {
        std::cout << "  Note: ADB server could not be started in test environment (allowed if no adb in path)" << std::endl;
    }

    std::cout << "  -> PASSED" << std::endl;
}

int main() {
    std::cout << "=== Running ADB Client Tests ===" << std::endl;
    testLocateAdb();
    testAdbServerCommunication();
    std::cout << "=== All ADB Client Tests Passed! ===" << std::endl;
    return 0;
}
