#include "adb/AdbParser.h"
#include <cassert>
#include <iostream>
#include <string>

using namespace vysorix;

void testParseSingleLine() {
    std::cout << "[TEST] testParseSingleLine..." << std::endl;

    // Standard device line
    auto dev1 = adb::AdbParser::parseDeviceLine("emulator-5554 device product:sdk_gphone64_x86_64 model:sdk_gphone64_x86_64 device:emu64xa transport_id:1");
    assert(dev1.has_value());
    assert(dev1->serial == "emulator-5554");
    assert(dev1->state == core::DeviceState::Device);
    assert(dev1->product == "sdk_gphone64_x86_64");
    assert(dev1->model == "sdk gphone64 x86 64");
    assert(dev1->device == "emu64xa");
    assert(dev1->transportId == 1);
    assert(dev1->isReady());

    // Unauthorized device
    auto dev2 = adb::AdbParser::parseDeviceLine("RF8M32XYZ9P unauthorized usb:1-1 transport_id:4");
    assert(dev2.has_value());
    assert(dev2->serial == "RF8M32XYZ9P");
    assert(dev2->state == core::DeviceState::Unauthorized);
    assert(dev2->transportId == 4);
    assert(!dev2->isReady());

    // Offline device over network
    auto dev3 = adb::AdbParser::parseDeviceLine("192.168.1.150:5555 offline transport_id:5");
    assert(dev3.has_value());
    assert(dev3->serial == "192.168.1.150:5555");
    assert(dev3->state == core::DeviceState::Offline);

    // Ignored / header lines
    auto ign1 = adb::AdbParser::parseDeviceLine("List of devices attached");
    assert(!ign1.has_value());

    auto ign2 = adb::AdbParser::parseDeviceLine("* daemon started successfully *");
    assert(!ign2.has_value());

    auto ign3 = adb::AdbParser::parseDeviceLine("   \r\n");
    assert(!ign3.has_value());

    std::cout << "  -> PASSED" << std::endl;
}

void testParseDeviceList() {
    std::cout << "[TEST] testParseDeviceList..." << std::endl;

    const std::string sampleOutput =
        "List of devices attached\n"
        "emulator-5554          device product:emu_x86 model:Pixel_8 device:emu transport_id:1\n"
        "R58M1234567            unauthorized usb:2-1 transport_id:2\n"
        "10.0.0.42:5555         device product:tablet model:Galaxy_Tab_S9 transport_id:3\n";

    auto devices = adb::AdbParser::parseDeviceList(sampleOutput);
    assert(devices.size() == 3);

    assert(devices[0].serial == "emulator-5554");
    assert(devices[0].state == core::DeviceState::Device);
    assert(devices[0].model == "Pixel 8");

    assert(devices[1].serial == "R58M1234567");
    assert(devices[1].state == core::DeviceState::Unauthorized);

    assert(devices[2].serial == "10.0.0.42:5555");
    assert(devices[2].state == core::DeviceState::Device);
    assert(devices[2].model == "Galaxy Tab S9");

    std::cout << "  -> PASSED" << std::endl;
}

void testHexLengthFraming() {
    std::cout << "[TEST] testHexLengthFraming..." << std::endl;

    assert(adb::AdbParser::formatAdbLength(0) == "0000");
    assert(adb::AdbParser::formatAdbLength(12) == "000c");
    assert(adb::AdbParser::formatAdbLength(255) == "00ff");
    assert(adb::AdbParser::formatAdbLength(4096) == "1000");

    assert(adb::AdbParser::parseAdbLength("0000") == 0);
    assert(adb::AdbParser::parseAdbLength("000c") == 12);
    assert(adb::AdbParser::parseAdbLength("000C") == 12);
    assert(adb::AdbParser::parseAdbLength("00FF") == 255);
    assert(adb::AdbParser::parseAdbLength("1000") == 4096);

    // Invalid hex
    assert(!adb::AdbParser::parseAdbLength("00G0").has_value());
    assert(!adb::AdbParser::parseAdbLength("12").has_value());

    std::cout << "  -> PASSED" << std::endl;
}

void testStreamPacketExtraction() {
    std::cout << "[TEST] testStreamPacketExtraction..." << std::endl;

    std::string streamBuf;

    // Incomplete header (< 4 bytes)
    streamBuf = "00";
    assert(!adb::AdbParser::extractNextStreamPacket(streamBuf).has_value());
    assert(streamBuf == "00");

    // Full header, but partial payload
    streamBuf = "000aHello"; // requires 10 bytes, only 5 provided
    assert(!adb::AdbParser::extractNextStreamPacket(streamBuf).has_value());
    assert(streamBuf == "000aHello");

    // Complete payload
    streamBuf += "World"; // now 10 bytes: "HelloWorld"
    auto packet1 = adb::AdbParser::extractNextStreamPacket(streamBuf);
    assert(packet1.has_value());
    assert(*packet1 == "HelloWorld");
    assert(streamBuf.empty());

    // Multiple packets in buffer
    streamBuf = "0004ABCD000512345";
    auto p1 = adb::AdbParser::extractNextStreamPacket(streamBuf);
    assert(p1.has_value() && *p1 == "ABCD");
    auto p2 = adb::AdbParser::extractNextStreamPacket(streamBuf);
    assert(p2.has_value() && *p2 == "12345");
    assert(streamBuf.empty());

    // Empty packet (length 0, e.g. "0000" indicating 0 devices)
    streamBuf = "0000";
    auto pEmpty = adb::AdbParser::extractNextStreamPacket(streamBuf);
    assert(pEmpty.has_value() && pEmpty->empty());
    assert(streamBuf.empty());

    // Corrupted header recovery (invalid non-hex noise followed by valid packet)
    streamBuf = "NOISE___0004OKAY";
    std::optional<std::string> recoveredPkt;
    for (int attempts = 0; attempts < 20 && !recoveredPkt; ++attempts) {
        recoveredPkt = adb::AdbParser::extractNextStreamPacket(streamBuf);
    }
    assert(recoveredPkt.has_value());
    assert(*recoveredPkt == "OKAY");
    assert(streamBuf.empty());

    std::cout << "  -> PASSED" << std::endl;
}

int main() {
    std::cout << "=== Running ADB Parser Tests ===" << std::endl;
    testParseSingleLine();
    testParseDeviceList();
    testHexLengthFraming();
    testStreamPacketExtraction();
    std::cout << "=== All ADB Parser Tests Passed! ===" << std::endl;
    return 0;
}
