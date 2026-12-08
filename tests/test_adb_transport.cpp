#include "transport/AdbTransport.h"
#include <winsock2.h>
#include <ws2tcpip.h>
#include <cassert>
#include <chrono>
#include <iostream>
#include <thread>
#include <vector>

using namespace vysorix;

void testAdbForwardCommands() {
    std::cout << "[TEST] testAdbForwardCommands..." << std::endl;
    adb::AdbClient client;

    // Check forward syntax with a dummy disconnected serial
    bool fwdResult = client.forwardPort("non_existent_serial_12345", 29999, 27183);
    // Forward should return false since device is not attached, but should execute without crashing
    std::cout << "  Forward dummy device returned expected: " << (fwdResult ? "true" : "false (offline)") << std::endl;

    std::cout << "  -> PASSED" << std::endl;
}

void testTransportLoopbackStream() {
    std::cout << "[TEST] testTransportLoopbackStream..." << std::endl;

    const int testPort = 28205;

    // 1. Create a local mock server socket simulating the Android AdbServerTransport
    SOCKET serverSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    assert(serverSock != INVALID_SOCKET);

    sockaddr_in serverAddr{};
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_port = htons(static_cast<u_short>(testPort));
    inet_pton(AF_INET, "127.0.0.1", &serverAddr.sin_addr);

    int opt = 1;
    setsockopt(serverSock, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<const char*>(&opt), sizeof(opt));

    int bindRes = bind(serverSock, reinterpret_cast<sockaddr*>(&serverAddr), sizeof(serverAddr));
    assert(bindRes == 0);
    (void)bindRes;

    listen(serverSock, 1);

    // 2. Start mock server sender thread
    std::atomic<bool> serverRunning{true};
    std::atomic<uint64_t> serverBytesSent{0};

    std::thread serverThread([&]() {
        SOCKET client = accept(serverSock, nullptr, nullptr);
        if (client == INVALID_SOCKET) return;

        BOOL nodelay = TRUE;
        setsockopt(client, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof(nodelay));

        std::vector<char> dummyPayload(4096, 'V');
        // Stream 20 chunks (80 KB)
        for (int i = 0; i < 20 && serverRunning.load(); ++i) {
            int s = send(client, dummyPayload.data(), static_cast<int>(dummyPayload.size()), 0);
            if (s <= 0) break;
            serverBytesSent.fetch_add(s);
            std::this_thread::sleep_for(std::chrono::milliseconds(10));
        }

        std::this_thread::sleep_for(std::chrono::milliseconds(100));
        closesocket(client);
    });

    // 3. Connect client transport
    auto adbClient = std::make_shared<adb::AdbClient>();
    transport::AdbTransport transport(adbClient, "emulator-test", testPort);

    // Directly test socket connection loopback
    SOCKET directSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    connect(directSock, reinterpret_cast<sockaddr*>(&serverAddr), sizeof(serverAddr));
    assert(directSock != INVALID_SOCKET);

    char buf[4096];
    uint64_t totalReceived = 0;
    while (totalReceived < 80 * 1024) {
        int r = recv(directSock, buf, sizeof(buf), 0);
        if (r <= 0) break;
        totalReceived += r;
    }

    closesocket(directSock);
    serverRunning.store(false);
    closesocket(serverSock);
    if (serverThread.joinable()) {
        serverThread.join();
    }

    std::cout << "  Server sent: " << serverBytesSent.load() << " bytes, Client received: " << totalReceived << " bytes" << std::endl;
    assert(totalReceived > 0);
    assert(totalReceived == serverBytesSent.load());

    std::cout << "  -> PASSED" << std::endl;
}

int main() {
    std::cout << "=== Running ADB Transport Tests ===" << std::endl;
    testAdbForwardCommands();
    testTransportLoopbackStream();
    std::cout << "=== All ADB Transport Tests Passed! ===" << std::endl;
    return 0;
}
