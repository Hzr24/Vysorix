# Vysorix — High-Performance Android Mirroring

Vysorix is a performance-focused Android-to-Windows screen mirroring application built with C++20 and Qt 6. It is designed for ultra-low latency, high image quality, stable high FPS, reliable USB connectivity, and minimal CPU/GPU overhead.

## Architecture

### Latency Design
Vysorix strictly enforces asynchronous, decoupled pipeline components:
* **Capture Thread**: (Android) MediaProjection & Surface capture
* **Encoder Thread**: (Android) Hardware H.264 / HEVC MediaCodec
* **Transport Thread**: ADB & USB streaming socket
* **Decoder Thread**: (Windows) Hardware decoder (DXVA / FFmpeg)
* **Renderer Thread**: Direct3D 11 / DXGI GPU texture presentation
* **Input Thread**: Ultra-low latency input event forwarding
* **Qt UI Thread**: Purely manages the desktop interface and telemetry metrics — *never* blocks for video decoding, frame processing, or ADB I/O.

### Development Roadmap
- [x] **Phase 1**: ADB device detection & C++/Qt6 project foundation
- [x] **Phase 2**: Android MediaProjection capture
- [x] **Phase 3**: Hardware H.264 encoding
- [x] **Phase 4**: ADB transport
- [x] **Phase 5**: Vysorix packet protocol
- [x] **Phase 6**: Windows H.264 decoding
- [x] **Phase 7**: Direct3D 11 rendering
- [x] **Phase 8**: End-to-end streaming
- [x] **Phase 9**: Latency instrumentation
- [x] **Phase 10**: Performance optimization (Zero-Copy D3D11 & NEW FRAME > OLD FRAME)
- [x] **Phase 11**: Reliability & automatic reconnection
- [x] **Phase 12**: Input forwarding

---

## Phase 1 Deliverables

Phase 1 provides the foundational architecture and device discovery pipeline:
* **C++20 & Qt 6 Build Pipeline**: CMake + Ninja setup targeting C++20 with strict warnings.
* **Core Models**:
  * [`Device`](src/core/Device.h): Serial, connection state, model, product, transport ID, display name.
  * [`ConnectionState`](src/core/ConnectionState.h): Strict lifecycle state machine (`Disconnected` -> `Unauthorized` -> `Authorizing` -> `Connecting` -> `Connected` -> `Streaming` -> `Error`).
* **Native ADB Protocol Client & Tracker**:
  * [`AdbParser`](src/adb/AdbParser.h): Zero-allocation framing parser handling `host:devices-l`, `host:track-devices`, partial chunk streams, and hex length encoding.
  * [`AdbClient`](src/adb/AdbClient.h): Direct TCP communication with ADB daemon (`127.0.0.1:5037`) with automatic daemon discovery and startup fallback.
  * [`AdbDeviceTracker`](src/adb/AdbDeviceTracker.h): Background worker thread continuously monitoring device connection states, hotplugs, and authorization changes without UI blocking.
* **Modern Qt 6 UI**:
  * Dark-themed dashboard with live ADB daemon status badge, real-time device card/table view, device state indicator pills, refresh controls, and ADB restart.
* **Automated Test Suite**:
  * `test_adb_parser`: Unit tests for single line parsing, device list parsing, hex framing, stream chunk extraction, and corruption recovery.
  * `test_connection_state`: State machine transition validation.
  * `test_adb_client`: Executable discovery, ADB daemon ping, and version handshake.

---

## Building & Running

### Prerequisites
* Windows 10/11 (x64)
* CMake 3.22+ and Ninja
* GCC 13+ (or Clang / MSVC) with C++20 support
* Qt 6.5+ (`Core`, `Gui`, `Widgets`)
* Android platform-tools (`adb.exe`)

### Quick Start
Build and run automated tests:
```bat
build.bat
```

Run the Vysorix application:
```bat
run.bat
```
