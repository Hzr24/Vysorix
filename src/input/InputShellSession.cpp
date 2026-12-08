#include "InputShellSession.h"

#include <iostream>
#include <string>
#include <unordered_map>
#include <cmath>

namespace vysorix::input {

// ---------------------------------------------------------------------------
// Qt key -> Android KeyEvent.KEYCODE_* translation table.
// Qt key constants are hex values from <Qt/qnamespace.h>.
// Android KEYCODE_* values: https://developer.android.com/reference/android/view/KeyEvent
// ---------------------------------------------------------------------------
static const std::unordered_map<int, int> s_qtToAndroid = {
    // Letters (Qt::Key_A = 0x41, ..., Qt::Key_Z = 0x5A)
    // Android KEYCODE_A = 29 ... KEYCODE_Z = 54
    {0x41, 29}, {0x42, 30}, {0x43, 31}, {0x44, 32}, {0x45, 33},
    {0x46, 34}, {0x47, 35}, {0x48, 36}, {0x49, 37}, {0x4A, 38},
    {0x4B, 39}, {0x4C, 40}, {0x4D, 41}, {0x4E, 42}, {0x4F, 43},
    {0x50, 44}, {0x51, 45}, {0x52, 46}, {0x53, 47}, {0x54, 48},
    {0x55, 49}, {0x56, 50}, {0x57, 51}, {0x58, 52}, {0x59, 53},
    {0x5A, 54},
    // Digits 0-9
    {0x30, 7},  {0x31, 8},  {0x32, 9},  {0x33, 10}, {0x34, 11},
    {0x35, 12}, {0x36, 13}, {0x37, 14}, {0x38, 15}, {0x39, 16},
    // Navigation & system
    {0x01000003, 67},   // Qt::Key_Backspace   -> KEYCODE_DEL
    {0x01000005, 66},   // Qt::Key_Return      -> KEYCODE_ENTER
    {0x01000006, 111},  // Qt::Key_Escape      -> KEYCODE_ESCAPE
    {0x01000012, 19},   // Qt::Key_Up          -> KEYCODE_DPAD_UP
    {0x01000013, 20},   // Qt::Key_Down        -> KEYCODE_DPAD_DOWN
    {0x01000014, 21},   // Qt::Key_Left        -> KEYCODE_DPAD_LEFT
    {0x01000015, 22},   // Qt::Key_Right       -> KEYCODE_DPAD_RIGHT
    {0x01000010, 3},    // Qt::Key_Home        -> KEYCODE_HOME (Android home screen)
    {0x01000011, 123},  // Qt::Key_End         -> KEYCODE_MOVE_END
    {0x01000016, 112},  // Qt::Key_Delete      -> KEYCODE_FORWARD_DEL
    {0x01000061, 4},    // Qt::Key_Back        -> KEYCODE_BACK
    // Windows/Meta key -> KEYCODE_APP_SWITCH (187) = Android task manager / Recents
    {0x01000022, 187},  // Qt::Key_Meta        -> KEYCODE_APP_SWITCH
    {0x01000053, 187},  // Qt::Key_Super_L     -> KEYCODE_APP_SWITCH
    {0x01000054, 187},  // Qt::Key_Super_R     -> KEYCODE_APP_SWITCH
    // Whitespace
    {0x20,       62},   // Qt::Key_Space       -> KEYCODE_SPACE
    {0x09,       61},   // Qt::Key_Tab         -> KEYCODE_TAB
    // Punctuation
    {0x2C,       55},   // Qt::Key_Comma       -> KEYCODE_COMMA
    {0x2E,       56},   // Qt::Key_Period      -> KEYCODE_PERIOD
    {0x2F,       76},   // Qt::Key_Slash       -> KEYCODE_SLASH
    {0x5C,       73},   // Qt::Key_Backslash   -> KEYCODE_BACKSLASH
    {0x3B,       74},   // Qt::Key_Semicolon   -> KEYCODE_SEMICOLON
    {0x27,       75},   // Qt::Key_Apostrophe  -> KEYCODE_APOSTROPHE
    {0x5B,       71},   // Qt::Key_BracketLeft -> KEYCODE_LEFT_BRACKET
    {0x5D,       72},   // Qt::Key_BracketRight-> KEYCODE_RIGHT_BRACKET
    {0x60,       68},   // Qt::Key_QuoteLeft   -> KEYCODE_GRAVE
    {0x2D,       69},   // Qt::Key_Minus       -> KEYCODE_MINUS
    {0x3D,       70},   // Qt::Key_Equal       -> KEYCODE_EQUALS
    // Function keys F1-F12
    {0x01000030, 131},  // Qt::Key_F1          -> KEYCODE_F1
    {0x01000031, 132}, {0x01000032, 133}, {0x01000033, 134},
    {0x01000034, 135}, {0x01000035, 136}, {0x01000036, 137},
    {0x01000037, 138}, {0x01000038, 139}, {0x01000039, 140},
    {0x0100003A, 141}, {0x0100003B, 142},
    // Volume / media
    {0x01000070, 24},   // Qt::Key_VolumeUp    -> KEYCODE_VOLUME_UP
    {0x01000071, 25},   // Qt::Key_VolumeDown  -> KEYCODE_VOLUME_DOWN
    {0x01000072, 79},   // Qt::Key_MediaPlay   -> KEYCODE_MEDIA_PLAY_PAUSE
};

// ---------------------------------------------------------------------------

InputShellSession::InputShellSession(std::string adbPath, std::string serial)
    : m_adbPath(std::move(adbPath))
    , m_serial(std::move(serial)) {
}

InputShellSession::~InputShellSession() {
    killShell();
}

void InputShellSession::setVideoResolution(int videoW, int videoH) {
    std::lock_guard<std::mutex> lk(m_writeMtx);
    m_videoW = videoW;
    m_videoH = videoH;
}

void InputShellSession::setDisplayResolution(int displayW, int displayH) {
    std::lock_guard<std::mutex> lk(m_writeMtx);
    m_displayW = displayW;
    m_displayH = displayH;
}

int InputShellSession::scaleX(int videoX) const {
    // m_writeMtx must be held by caller
    if (m_videoW <= 0 || m_displayW <= 0) return videoX;
    return static_cast<int>(static_cast<double>(videoX) * m_displayW / m_videoW);
}

int InputShellSession::scaleY(int videoY) const {
    if (m_videoH <= 0 || m_displayH <= 0) return videoY;
    return static_cast<int>(static_cast<double>(videoY) * m_displayH / m_videoH);
}

bool InputShellSession::spawnShell() {
    killShell(); // clean up any previous instance

    if (m_adbPath.empty() || m_serial.empty()) return false;

    // Build: adb -s <serial> shell
    std::string cmd = "\"" + m_adbPath + "\" -s " + m_serial + " shell";

    SECURITY_ATTRIBUTES sa{};
    sa.nLength = sizeof(sa);
    sa.bInheritHandle = TRUE;

    HANDLE hStdinRead = INVALID_HANDLE_VALUE;
    HANDLE hStdinWriteLocal = INVALID_HANDLE_VALUE;
    if (!CreatePipe(&hStdinRead, &hStdinWriteLocal, &sa, 0)) {
        std::cerr << "[InputShellSession] CreatePipe failed: " << GetLastError() << "\n";
        return false;
    }
    // The write end must NOT be inherited by the child
    SetHandleInformation(hStdinWriteLocal, HANDLE_FLAG_INHERIT, 0);

    // Redirect stdout/stderr to NUL to avoid pipe-full stall
    HANDLE hNul = CreateFileA("NUL", GENERIC_WRITE, FILE_SHARE_WRITE,
                              &sa, OPEN_EXISTING, 0, nullptr);

    STARTUPINFOA si{};
    si.cb         = sizeof(si);
    si.dwFlags    = STARTF_USESTDHANDLES | STARTF_USESHOWWINDOW;
    si.wShowWindow = SW_HIDE;
    si.hStdInput  = hStdinRead;
    si.hStdOutput = hNul;
    si.hStdError  = hNul;

    PROCESS_INFORMATION pi{};
    BOOL ok = CreateProcessA(nullptr, cmd.data(), nullptr, nullptr,
                             TRUE, CREATE_NO_WINDOW, nullptr, nullptr, &si, &pi);

    CloseHandle(hStdinRead);
    if (hNul != INVALID_HANDLE_VALUE) CloseHandle(hNul);

    if (!ok) {
        std::cerr << "[InputShellSession] CreateProcess failed: " << GetLastError() << "\n";
        CloseHandle(hStdinWriteLocal);
        return false;
    }

    CloseHandle(pi.hThread);
    m_hProcess    = pi.hProcess;
    m_hStdinWrite = hStdinWriteLocal;

    std::cout << "[InputShellSession] Shell spawned for device " << m_serial << "\n";
    return true;
}

void InputShellSession::killShell() {
    if (m_hStdinWrite != INVALID_HANDLE_VALUE) {
        CloseHandle(m_hStdinWrite);
        m_hStdinWrite = INVALID_HANDLE_VALUE;
    }
    if (m_hProcess != INVALID_HANDLE_VALUE) {
        TerminateProcess(m_hProcess, 0);
        WaitForSingleObject(m_hProcess, 1000);
        CloseHandle(m_hProcess);
        m_hProcess = INVALID_HANDLE_VALUE;
    }
}

bool InputShellSession::isAlive() const {
    if (m_hProcess == INVALID_HANDLE_VALUE) return false;
    DWORD exitCode = STILL_ACTIVE;
    GetExitCodeProcess(m_hProcess, &exitCode);
    return exitCode == STILL_ACTIVE;
}

bool InputShellSession::ensureAlive() {
    if (isAlive()) return true;
    return spawnShell();
}

bool InputShellSession::sendLine(const std::string& line) {
    std::lock_guard<std::mutex> lk(m_writeMtx);

    if (!ensureAlive()) return false;

    std::string lineNl = line + "\n";
    DWORD written = 0;
    BOOL ok = WriteFile(m_hStdinWrite, lineNl.data(),
                        static_cast<DWORD>(lineNl.size()), &written, nullptr);
    if (!ok || written != lineNl.size()) {
        std::cerr << "[InputShellSession] WriteFile failed (shell may have died)\n";
        killShell();
        return false;
    }
    return true;
}

// ---------------------------------------------------------------------------
// Public send helpers
// ---------------------------------------------------------------------------

void InputShellSession::sendTouchDown(int videoX, int videoY, int /*pointerId*/) {
    // Scale from video coordinates to phone physical display coordinates
    int dx, dy;
    {
        std::lock_guard<std::mutex> lk(m_writeMtx);
        dx = scaleX(videoX);
        dy = scaleY(videoY);
    }
    m_lastMoveX = dx;
    m_lastMoveY = dy;
    m_lastMoveTime = std::chrono::steady_clock::now();
    sendLine("input motionevent DOWN " + std::to_string(dx) + " " + std::to_string(dy));
}

void InputShellSession::sendTouchMove(int videoX, int videoY, int /*pointerId*/) {
    int dx, dy;
    {
        std::lock_guard<std::mutex> lk(m_writeMtx);
        dx = scaleX(videoX);
        dy = scaleY(videoY);
    }

    // Rate-limit: skip if less than threshold pixels moved and interval not yet elapsed
    auto now = std::chrono::steady_clock::now();
    int distSq = (dx - m_lastMoveX) * (dx - m_lastMoveX) +
                 (dy - m_lastMoveY) * (dy - m_lastMoveY);
    auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
        now - m_lastMoveTime).count();

    if (distSq < kMoveThresholdPx * kMoveThresholdPx && elapsed < kMoveIntervalMs) {
        return; // Skip -- too close / too soon
    }

    m_lastMoveX = dx;
    m_lastMoveY = dy;
    m_lastMoveTime = now;
    sendLine("input motionevent MOVE " + std::to_string(dx) + " " + std::to_string(dy));
}

void InputShellSession::sendTouchUp(int videoX, int videoY, int /*pointerId*/) {
    int dx, dy;
    {
        std::lock_guard<std::mutex> lk(m_writeMtx);
        dx = scaleX(videoX);
        dy = scaleY(videoY);
    }
    m_lastMoveX = -1;
    m_lastMoveY = -1;
    sendLine("input motionevent UP " + std::to_string(dx) + " " + std::to_string(dy));
}

void InputShellSession::sendKeyEvent(int qtKey) {
    auto it = s_qtToAndroid.find(qtKey);
    if (it == s_qtToAndroid.end()) return; // Unmapped key -- silently ignore
    sendLine("input keyevent " + std::to_string(it->second));
}

void InputShellSession::sendBackKey() {
    sendLine("input keyevent 4"); // KEYCODE_BACK
}

void InputShellSession::sendHomeKey() {
    sendLine("input keyevent 3"); // KEYCODE_HOME
}

void InputShellSession::sendAppSwitchKey() {
    sendLine("input keyevent 187"); // KEYCODE_APP_SWITCH
}

void InputShellSession::sendPowerKey() {
    sendLine("input keyevent 26"); // KEYCODE_POWER
}

void InputShellSession::sendVolumeUp() {
    sendLine("input keyevent 24"); // KEYCODE_VOLUME_UP
}

void InputShellSession::sendVolumeDown() {
    sendLine("input keyevent 25"); // KEYCODE_VOLUME_DOWN
}

void InputShellSession::sendScroll(int videoX, int videoY, int deltaY) {
    int dx, dy;
    {
        std::lock_guard<std::mutex> lk(m_writeMtx);
        dx = scaleX(videoX);
        dy = scaleY(videoY);
    }
    // Positive deltaY = wheel-down = scroll content down (finger swipes up)
    const int dist = deltaY * 120; // pixels per notch
    const int toY  = dy - dist;    // swipe upward to scroll content down
    sendLine("input swipe " + std::to_string(dx) + " " + std::to_string(dy) + " " +
             std::to_string(dx) + " " + std::to_string(toY) + " 120");
}

} // namespace vysorix::input
