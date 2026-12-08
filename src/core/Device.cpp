#include "Device.h"

namespace vysorix::core {

DeviceState parseDeviceState(std::string_view stateStr) noexcept {
    if (stateStr == "device") {
        return DeviceState::Device;
    }
    if (stateStr == "unauthorized") {
        return DeviceState::Unauthorized;
    }
    if (stateStr == "authorizing") {
        return DeviceState::Authorizing;
    }
    if (stateStr == "offline") {
        return DeviceState::Offline;
    }
    return DeviceState::Unknown;
}

} // namespace vysorix::core
