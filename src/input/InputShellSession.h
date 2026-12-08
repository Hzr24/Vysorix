#pragma once

#include <atomic>
#include <cstdint>
#include <string>
#include <mutex>
#include <chrono>

#include <windows.h>

namespace vysorix::input {

/**
 * Manages a single persistent `adb -s <serial> shell` child process.
 *
 * All touch and keyboard events are written as text commands to the shell's stdin pipe,
 * which the Android shell executes via the `input` command. Using one persistent process
 * amortises the ~50 ms JVM startup cost that per-event `adb shell input tap` incurs.
 *
 * Touch events use `input motionevent DOWN/MOVE/UP` which behaves exactly like a real
 * finger touching the screen — unlike `input swipe`, this correctly handles press-hold,
 * smooth drag, and multi-step interactions.
 *
 * Thread safety: sendLine() and all send* helpers are safe to call from any thread.
 */
class InputShellSession {
public:
    InputShellSession(std::string adbPath, std::string serial);
    ~InputShellSession();

    /**
     * Sets the video stream resolution (as received by the decoder / renderer).
     * Used to scale rendered widget coordinates to phone display coordinates.
     */
    void setVideoResolution(int videoW, int videoH);

    /**
     * Sets the phone's physical display resolution (from `adb shell wm size`).
     * Used as the target coordinate space for all touch events.
     */
    void setDisplayResolution(int displayW, int displayH);

    // Touch events — widget/video coordinates are automatically scaled to phone display pixels.
    // These map to `input motionevent DOWN/MOVE/UP` for natural finger-like behaviour.
    void sendTouchDown(int videoX, int videoY, int pointerId = 0);
    void sendTouchMove(int videoX, int videoY, int pointerId = 0);
    void sendTouchUp(int videoX, int videoY, int pointerId = 0);

    // Keyboard event — qtKey is a Qt::Key enum value, mapped to Android KeyEvent.KEYCODE_*.
    void sendKeyEvent(int qtKey);

    // Sends KEYCODE_BACK directly (used for right-click back navigation).
    void sendBackKey();

    // System navigation & hardware keys
    void sendHomeKey();
    void sendAppSwitchKey();
    void sendPowerKey();
    void sendVolumeUp();
    void sendVolumeDown();

    // Scroll (mouse wheel) — deltaY > 0 = wheel down = scroll content down on screen.
    void sendScroll(int videoX, int videoY, int deltaY);

    // Returns true if the shell process is alive and the stdin pipe is open.
    [[nodiscard]] bool isAlive() const;

private:
    std::string m_adbPath;
    std::string m_serial;

    HANDLE m_hProcess{INVALID_HANDLE_VALUE};
    HANDLE m_hStdinWrite{INVALID_HANDLE_VALUE};

    mutable std::mutex m_writeMtx;

    // Coordinate scaling: video stream dimensions -> phone display dimensions
    int m_videoW{0};
    int m_videoH{0};
    int m_displayW{0};
    int m_displayH{0};

    // Rate-limit touch-move events: skip if < kMoveThresholdPx moved or < kMoveIntervalMs elapsed
    static constexpr int  kMoveThresholdPx = 2;
    static constexpr int  kMoveIntervalMs  = 16; // ~60 Hz
    int m_lastMoveX{-1};
    int m_lastMoveY{-1};
    std::chrono::steady_clock::time_point m_lastMoveTime{};

    bool spawnShell();
    void killShell();

    // Writes a null-terminated line (appends '\n') to the shell stdin. Thread-safe.
    // Returns false if the write fails (shell died).
    bool sendLine(const std::string& line);

    // Ensures the shell is alive, spawning it if necessary.
    bool ensureAlive();

    // Scales a video-space coordinate to phone display space.
    // Returns the scaled value unchanged if either resolution is unset.
    int scaleX(int videoX) const;
    int scaleY(int videoY) const;
};

} // namespace vysorix::input
