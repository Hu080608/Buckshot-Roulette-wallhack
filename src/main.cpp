#include "log.hpp"
#include "overlay.hpp"
#include "radar_engine.hpp"

#include <windows.h>
#include <shellapi.h>

#include <string>

namespace {
constexpr int kHotkeyId = 0x4252;   // 'BR'
constexpr UINT kHotkeyModifiers = MOD_CONTROL | MOD_NOREPEAT;
constexpr UINT kHotkeyVirtualKey = 'Q';
constexpr ULONGLONG kHotkeyDebounceMs = 200;
constexpr UINT_PTR kRefreshTimer = 1;
constexpr UINT kRefreshMs = 50;

bool elevated() {
    HANDLE token = nullptr;
    if (!OpenProcessToken(GetCurrentProcess(), TOKEN_QUERY, &token)) return false;
    TOKEN_ELEVATION e{};
    DWORD size = 0;
    const BOOL ok = GetTokenInformation(token, TokenElevation, &e, sizeof(e), &size);
    CloseHandle(token);
    return ok && e.TokenIsElevated;
}

// Fallback polling for the physical Ctrl+Q chord. Plain Q must never toggle.
bool hotkey_chord_down() {
    return (GetAsyncKeyState(VK_CONTROL) & 0x8000) != 0 &&
           (GetAsyncKeyState(kHotkeyVirtualKey) & 0x8000) != 0;
}
} // namespace

int WINAPI wWinMain(HINSTANCE instance, HINSTANCE, PWSTR, int) {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // Logging lives beside the executable, never in the game folder.
    br::init_log_file();
    BR_INFO("Buckshot Radar v1.1.2 starting. Native x64 read-only overlay; target Steam v2.2.0.6 single-player and multiplayer host.");
    if (!elevated()) {
        BR_ERROR("Administrator privileges are required. Exiting. Restart by right-clicking BuckshotRadar.exe and choosing 'Run as administrator'.");
        MessageBoxW(nullptr,
                    L"Buckshot Radar 必须以管理员身份运行。\n\n请退出本程序，右键 BuckshotRadar.exe 并选择“以管理员身份运行”。",
                    L"Buckshot Radar", MB_OK | MB_ICONERROR);
        br::close_log();
        return 5;
    }
    BR_INFO("Elevation check passed: running as Administrator.");

    // One process owns Ctrl+Q. Without this guard a second copy reports Win32=1409
    // and the user cannot tell which hidden instance is still running.
    HANDLE instanceMutex = CreateMutexW(nullptr, FALSE, L"Local\\BuckshotRadar.SingleInstance.v1");
    const bool alreadyRunning = instanceMutex != nullptr && GetLastError() == ERROR_ALREADY_EXISTS;
    if (alreadyRunning) {
        BR_INFO("Another Buckshot Radar instance is already running and owns Ctrl+Q. This duplicate exits; use Ctrl+Q on the existing instance.");
        br::close_log();
        MessageBoxW(nullptr, L"Buckshot Radar 已在运行。\n请按 Ctrl+Q 显示或隐藏已有面板，无需重复启动。", L"Buckshot Radar", MB_OK | MB_ICONINFORMATION);
        CloseHandle(instanceMutex);
        return 0;
    }
    if (!instanceMutex) BR_WARN("CreateMutex failed, Win32=" + std::to_string(GetLastError()) + "; continuing without duplicate-instance guard.");

    br::EngineOptions options;
    br::RadarEngine engine(options);
    br::Overlay overlay;
    if (!overlay.create(instance)) {
        BR_ERROR("Cannot create layered overlay window.");
        br::close_log();
        return 1;
    }
    engine.start();
    if (!RegisterHotKey(nullptr, kHotkeyId, kHotkeyModifiers, kHotkeyVirtualKey)) {
        const DWORD err = GetLastError();
        BR_ERROR("RegisterHotKey(Ctrl+Q) failed, Win32=" + std::to_string(err) +
                     ". Another process may own the key. No panel is shown until this is resolved.");
        engine.stop();
        br::close_log();
        MessageBoxW(nullptr, L"无法注册全局热键 Ctrl+Q。\n请先退出旧版或其他占用 Ctrl+Q 的程序，再重新启动；诊断日志位于程序旁的 logs 目录。", L"Buckshot Radar", MB_OK | MB_ICONERROR);
        if (instanceMutex) CloseHandle(instanceMutex);
        return 2;
    }
    BR_INFO("Global hotkey registered: Ctrl+Q toggles the click-through overlay. Visible by default.");
    // With hWnd == nullptr Windows may allocate its own timer ID, so keep and
    // match the returned value instead of assuming the requested ID was used.
    const UINT_PTR timerId = SetTimer(nullptr, kRefreshTimer, kRefreshMs, nullptr);
    if (!timerId) {
        const DWORD err = GetLastError();
        BR_ERROR("SetTimer for UI refresh failed, Win32=" + std::to_string(err));
        UnregisterHotKey(nullptr, kHotkeyId);
        engine.stop();
        br::close_log();
        if (instanceMutex) CloseHandle(instanceMutex);
        return 3;
    }
    BR_INFO("UI refresh timer started; id=" + std::to_string(timerId) + " intervalMs=" + std::to_string(kRefreshMs));
    overlay.update(engine.snapshot());
    overlay.toggle();
    bool was_visible = overlay.visible();
    BR_INFO("Overlay visible on startup; press Ctrl+Q to hide or show it.");
    // A game using raw input can occasionally make a registered hotkey feel
    // inconsistent. Poll the physical key in the existing timer as a fallback;
    // WM_HOTKEY still works. Plain Q is ignored here and by RegisterHotKey.
    // Both paths are debounced and share the chord edge state so one press
    // cannot toggle twice when Windows delivers both notifications.
    bool chord_down_prev = hotkey_chord_down();
    ULONGLONG last_toggle_ms = 0;

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (msg.message == WM_HOTKEY && msg.wParam == kHotkeyId) {
            const ULONGLONG now = GetTickCount64();
            if (now - last_toggle_ms >= kHotkeyDebounceMs) {
                overlay.update(engine.snapshot());
                overlay.toggle();
                BR_INFO(overlay.visible() ? "Overlay shown by Ctrl+Q." : "Overlay hidden by Ctrl+Q.");
                was_visible = overlay.visible();
                last_toggle_ms = now;
            }
            chord_down_prev = hotkey_chord_down();
            continue;
        }
        if (msg.message == WM_TIMER && msg.wParam == timerId) {
            const bool chord_down = hotkey_chord_down();
            const ULONGLONG now = GetTickCount64();
            if (chord_down && !chord_down_prev && now - last_toggle_ms >= kHotkeyDebounceMs) {
                overlay.update(engine.snapshot());
                overlay.toggle();
                BR_INFO(overlay.visible() ? "Overlay shown by Ctrl+Q (poll fallback)." : "Overlay hidden by Ctrl+Q (poll fallback).");
                was_visible = overlay.visible();
                last_toggle_ms = now;
            }
            chord_down_prev = chord_down;
            if (overlay.take_refresh_request()) {
                engine.request_refresh();
                BR_INFO("Manual refresh button consumed by UI; asking reader for a fresh full scan.");
            }
            const br::FeedSnapshot snap = engine.snapshot();
            overlay.update(snap);
            if (overlay.visible() && snap.status == br::FeedStatus::Searching) {
                // The state line is static; this timer is intentionally the only
                // periodic UI work. No full-memory scan runs on the UI thread.
            }
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }
    if (was_visible) overlay.toggle(); // hide before shutdown
    KillTimer(nullptr, timerId);
    UnregisterHotKey(nullptr, kHotkeyId);
    engine.stop();
    BR_INFO("Buckshot Radar stopped.");
    br::close_log();
    if (instanceMutex) CloseHandle(instanceMutex);
    return static_cast<int>(msg.wParam);
}
