#include "core/ConnectionState.h"
#include <cassert>
#include <iostream>

using namespace vysorix::core;

void testStateStrings() {
    std::cout << "[TEST] testStateStrings..." << std::endl;

    assert(connectionStateToString(ConnectionState::Disconnected) == "Disconnected");
    assert(connectionStateToString(ConnectionState::Unauthorized) == "Unauthorized");
    assert(connectionStateToString(ConnectionState::Authorizing) == "Authorizing");
    assert(connectionStateToString(ConnectionState::Connecting) == "Connecting");
    assert(connectionStateToString(ConnectionState::Connected) == "Connected");
    assert(connectionStateToString(ConnectionState::Streaming) == "Streaming");
    assert(connectionStateToString(ConnectionState::Error) == "Error");

    std::cout << "  -> PASSED" << std::endl;
}

void testValidTransitions() {
    std::cout << "[TEST] testValidTransitions..." << std::endl;

    // Same state is always valid (no-op)
    assert(isValidTransition(ConnectionState::Disconnected, ConnectionState::Disconnected));
    assert(isValidTransition(ConnectionState::Connected, ConnectionState::Connected));

    // Normal progression
    assert(isValidTransition(ConnectionState::Disconnected, ConnectionState::Connecting));
    assert(isValidTransition(ConnectionState::Connecting, ConnectionState::Connected));
    assert(isValidTransition(ConnectionState::Connected, ConnectionState::Streaming));
    assert(isValidTransition(ConnectionState::Streaming, ConnectionState::Connected));
    assert(isValidTransition(ConnectionState::Connected, ConnectionState::Disconnected));

    // Unauthorized flow
    assert(isValidTransition(ConnectionState::Disconnected, ConnectionState::Unauthorized));
    assert(isValidTransition(ConnectionState::Unauthorized, ConnectionState::Authorizing));
    assert(isValidTransition(ConnectionState::Authorizing, ConnectionState::Connected));

    // Error recovery flow
    assert(isValidTransition(ConnectionState::Connecting, ConnectionState::Error));
    assert(isValidTransition(ConnectionState::Streaming, ConnectionState::Error));
    assert(isValidTransition(ConnectionState::Error, ConnectionState::Connecting));
    assert(isValidTransition(ConnectionState::Error, ConnectionState::Disconnected));

    std::cout << "  -> PASSED" << std::endl;
}

void testInvalidTransitions() {
    std::cout << "[TEST] testInvalidTransitions..." << std::endl;

    // Disconnected directly to Streaming is forbidden
    assert(!isValidTransition(ConnectionState::Disconnected, ConnectionState::Streaming));

    // Unauthorized directly to Streaming is forbidden
    assert(!isValidTransition(ConnectionState::Unauthorized, ConnectionState::Streaming));

    // Authorizing directly to Streaming is forbidden
    assert(!isValidTransition(ConnectionState::Authorizing, ConnectionState::Streaming));

    std::cout << "  -> PASSED" << std::endl;
}

int main() {
    std::cout << "=== Running Connection State Tests ===" << std::endl;
    testStateStrings();
    testValidTransitions();
    testInvalidTransitions();
    std::cout << "=== All Connection State Tests Passed! ===" << std::endl;
    return 0;
}
