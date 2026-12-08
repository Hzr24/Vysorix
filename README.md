<div align="center">

# Vysorix

**Ultra-low-latency Android-to-Windows screen mirroring, audio forwarding, and input control**

[![C++20](https://img.shields.io/badge/C%2B%2B-20-00599C?logo=cplusplus&logoColor=white)](https://isocpp.org/)
[![Qt 6](https://img.shields.io/badge/Qt-6.5%2B-41CD52?logo=qt&logoColor=white)](https://www.qt.io/)
[![Direct3D 11](https://img.shields.io/badge/Renderer-Direct3D%2011-0078D6?logo=windows&logoColor=white)](https://learn.microsoft.com/en-us/windows/win32/direct3d11/atoc-dx-graphics-direct3d-11)
[![Android](https://img.shields.io/badge/Android-API%2026%2B%20(Kotlin)-3DDC84?logo=android&logoColor=white)](https://developer.android.com/)
[![Platform](https://img.shields.io/badge/Platform-Windows%2010%2F11%20x64-0078D6?logo=windows11&logoColor=white)](https://www.microsoft.com/windows)

</div>

---

Vysorix is a performance-focused Android-to-Windows mirroring application built with **C++20**, **Qt 6**, **Direct3D 11**, and **Kotlin**. Every stage of the pipeline runs on its own decoupled thread—prioritizing newest-frame delivery, hardware-accelerated video, and minimal CPU/GPU overhead.

## Key Features

- **Zero-Copy D3D11 Rendering** — Hardware-decoded frames are presented directly via Direct3D 11 / DXGI (`D3D11Renderer` & `D3D11Widget`) without CPU readback.
- **Hardware Video Pipeline** — Android `MediaProjection` + `VirtualDisplay` feeding hardware H.264 / HEVC `MediaCodec` on-device, decoded on Windows via Media Foundation (`VideoDecoder`).
- **Audio Forwarding** — Captures device audio on Android (`AudioCapture`) and plays it back on Windows via WASAPI (`AudioPlayer`).
- **Low-Latency Input Forwarding** — Translates desktop mouse and keyboard events to Android via a persistent ADB shell session (`InputShellSession`).
- **Native ADB Client & Hotplug Tracker** — Direct TCP communication with the ADB daemon (`127.0.0.1:5037`), zero-allocation protocol parsing, automatic daemon discovery, and live device state tracking.
- **Non-Blocking Qt 6 Dashboard** — Dark-themed desktop UI (`MainWindow` & `MirrorWindow`) with live device cards, connection state pills, and real-time latency telemetry (`LatencyTracker`).
- **Standalone Windows Packaging** — One-command `package.bat` bundles `Vysorix.exe` with Qt 6 and UCRT64 runtime DLLs into a portable `dist\Vysorix\` folder.

---

## Architecture

Vysorix enforces strict thread isolation so the Qt UI thread never blocks on video decoding, frame processing, or ADB I/O:

```mermaid
flowchart LR
    subgraph Android["Android Device (Kotlin)"]
        CAP["Capture Thread\n(MediaProjection)"] --> ENC["Encoder Thread\n(Hardware MediaCodec)"]
        AUD["Audio Capture\n(AudioPlaybackCapture)"] --> TX["Transport Thread\n(AdbServerTransport)"]
        ENC --> TX
    end

    TX -- "ADB / USB Socket\n(Vysorix Packet Protocol)" --> RX

    subgraph Windows["Windows Desktop (C++20 / Qt 6)"]
        RX["Transport Thread\n(AdbTransport)"] --> DEC["Decoder Thread\n(Media Foundation)"]
        RX --> APLAY["Audio Thread\n(WASAPI AudioPlayer)"]
        DEC --> REN["Renderer Thread\n(Direct3D 11 / DXGI)"]
        UI["Qt UI Thread\n(MainWindow / MirrorWindow)"] --> INP["Input Thread\n(InputShellSession)"]
    end

    INP -- "ADB Shell Input" --> Android
```

### Connection State Machine

```
Disconnected ─▶ Unauthorized ─▶ Authorizing ─▶ Connecting ─▶ Connected ─▶ Streaming
                                                                │
                                                                ▼
                                                              Error
```

---

## Project Structure

```text
Vysorix/
├── CMakeLists.txt              # C++20 / Qt 6 CMake build configuration
├── build.bat                   # Configure, build (Release), and run CTest suite
├── run.bat                     # Build (if needed) and launch Vysorix.exe
├── package.bat                 # Bundle standalone portable dist\Vysorix\
├── src/
│   ├── main.cpp                # Application entry point
│   ├── Vysorix.rc              # Windows application resource / icon
│   ├── adb/                    # Native ADB client, parser, and device tracker
│   ├── audio/                  # WASAPI audio playback
│   ├── core/                   # Device model and connection state machine
│   ├── decoder/                # Windows Media Foundation H.264/HEVC decoder
│   ├── input/                  # Persistent ADB shell input forwarder
│   ├── perf/                   # End-to-end latency instrumentation
│   ├── protocol/               # Binary packet framing and parser
│   ├── render/                 # Direct3D 11 / DXGI renderer and Qt widget
│   ├── transport/              # ADB USB streaming socket transport
│   └── ui/                     # Qt 6 MainWindow and MirrorWindow
├── android/
│   └── app/src/main/kotlin/com/vysorix/
│       ├── audio/              # Android audio capture & config
│       ├── capture/            # MediaProjection & VirtualDisplay management
│       ├── encoder/            # Hardware MediaCodec video encoder
│       ├── model/              # Display configuration models
│       ├── protocol/           # Vysorix packet protocol (Kotlin)
│       ├── service/            # Foreground ScreenCaptureService
│       ├── transport/          # AdbServerTransport socket server
│       └── ui/                 # MainActivity
├── tests/                      # C++ unit & pipeline tests (CTest)
└── scripts/                    # PowerShell build, run, and DLL helpers
```

---

## Getting Started

### Prerequisites

- **OS:** Windows 10 / 11 (x64)
- **Build Tools:** CMake 3.22+, Ninja, GCC 13+ / Clang / MSVC with C++20 support
- **Framework:** Qt 6.5+ (`Core`, `Gui`, `Widgets`)
- **Android:** Android platform-tools (`adb.exe`), JDK 21 & Android SDK (compileSdk 35, minSdk 26) for building the companion app

### Build & Run (Desktop)

```bat
:: Configure, compile (Release), and run all CTest unit tests
build.bat

:: Launch the desktop application
run.bat
```

### Package Standalone Distribution

Create a self-contained portable folder in `dist\Vysorix\` with all required Qt 6 and runtime DLLs:

```bat
package.bat
```

### Build Companion Android App

```bat
cd android
gradlew.bat assembleDebug
```

---

## Automated Tests

Desktop tests run automatically via `ctest` in `build.bat`:

| Test Target | Coverage |
| :--- | :--- |
| `AdbParserTest` | Line parsing, `host:devices-l`, hex framing, chunk extraction, corruption recovery |
| `ConnectionStateTest` | Lifecycle state machine transitions |
| `AdbClientTest` | ADB executable discovery, daemon ping, version handshake |
| `AdbTransportTest` | ADB USB streaming channel transport |
| `PacketProtocolTest` | Vysorix binary packet framing & parsing |
| `PipelineTest` | Decoder, latency tracker, audio, and input pipeline components |

Android unit tests can be run from `android/`:

```bat
gradlew.bat testDebugUnitTest
```

---

## Development Roadmap

- [x] **Phase 1** — ADB device detection & C++20 / Qt 6 project foundation
- [x] **Phase 2** — Android `MediaProjection` capture
- [x] **Phase 3** — Hardware H.264 / HEVC encoding
- [x] **Phase 4** — ADB USB transport
- [x] **Phase 5** — Vysorix binary packet protocol
- [x] **Phase 6** — Windows hardware video decoding
- [x] **Phase 7** — Direct3D 11 rendering
- [x] **Phase 8** — End-to-end streaming
- [x] **Phase 9** — Latency instrumentation
- [x] **Phase 10** — Zero-copy D3D11 & newest-frame-wins optimization
- [x] **Phase 11** — Reliability & automatic reconnection
- [x] **Phase 12** — Low-latency input forwarding
