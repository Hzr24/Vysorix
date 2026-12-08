cmake_minimum_required(VERSION 3.22)
project(Vysorix VERSION 0.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Enable Qt MOC/RCC/UIC
set(CMAKE_AUTOMOC ON)
set(CMAKE_AUTORCC ON)
set(CMAKE_AUTOUIC ON)

# Find Qt 6
find_package(Qt6 6.5 REQUIRED COMPONENTS Core Gui Widgets)

# Compiler warnings
if(MSVC)
    add_compile_options(/W4 /permissive-)
else()
    add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# Core static library (device models, adb client/parser, connection state)
add_library(vysorix_core STATIC
    src/core/ConnectionState.h
    src/core/Device.h
    src/core/Device.cpp
    src/adb/AdbParser.h
    src/adb/AdbParser.cpp
    src/adb/AdbClient.h
    src/adb/AdbClient.cpp
    src/protocol/Protocol.h
    src/protocol/PacketParser.h
    src/protocol/PacketParser.cpp
)

target_include_directories(vysorix_core PUBLIC 
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(vysorix_core PUBLIC
    ws2_32
)

# Transport static library (ADB USB streaming channel)
add_library(vysorix_transport STATIC
    src/transport/AdbTransport.h
    src/transport/AdbTransport.cpp
)

target_include_directories(vysorix_transport PUBLIC 
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_link_libraries(vysorix_transport PUBLIC
    vysorix_core
    Qt6::Core
    ws2_32
)

# Render static library (Direct3D 11 zero-copy engine)
add_library(vysorix_render STATIC
    src/render/D3D11Renderer.h
    src/render/D3D11Renderer.cpp
    src/render/D3D11Widget.h
    src/render/D3D11Widget.cpp
)
target_include_directories(vysorix_render PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(vysorix_render PUBLIC
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    d3d11
    dxgi
    d3dcompiler
)

# Pipeline static library (Decoder, Latency Tracker, AudioPlayer, InputShellSession)
add_library(vysorix_pipeline STATIC
    src/decoder/VideoDecoder.h
    src/decoder/VideoDecoder.cpp
    src/perf/LatencyTracker.h
    src/perf/LatencyTracker.cpp
    src/audio/AudioPlayer.h
    src/audio/AudioPlayer.cpp
    src/input/InputShellSession.h
    src/input/InputShellSession.cpp
)
target_include_directories(vysorix_pipeline PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(vysorix_pipeline PUBLIC
    vysorix_core
    Qt6::Core
    mfplat
    mf
    mfuuid
    wmcodecdspuuid
    ole32
    mmdevapi
    uuid
)

# Automated unit tests
enable_testing()
add_subdirectory(tests)

# Main Vysorix Application
add_executable(Vysorix
    src/adb/AdbDeviceTracker.h
    src/adb/AdbDeviceTracker.cpp
    src/ui/MirrorWindow.h
    src/ui/MirrorWindow.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
    src/main.cpp
    $<$<BOOL:${WIN32}>:src/Vysorix.rc>
)

target_link_libraries(Vysorix PRIVATE
    vysorix_render
    vysorix_pipeline
    vysorix_transport
    vysorix_core
    Qt6::Core
    Qt6::Gui
    Qt6::Widgets
    d3d11
    dxgi
    ws2_32
)

target_include_directories(Vysorix PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/src
)
