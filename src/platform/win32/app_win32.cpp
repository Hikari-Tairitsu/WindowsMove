// Win32 front end: global hotkeys and the panel's message loop. Everything the
// portable layers must not know about — RegisterHotKey, MSG, the console window —
// lives here.

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <cstdio>
#include <string>

#include "platform/system.h"
#include "app.h"
#include "platform/win32/ui_win32.h"

namespace {

constexpr UINT kModifiers = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT;
constexpr const char* kChord = "Ctrl+Alt+Shift";

struct Binding {
    int         id;
    UINT        vk;
    const char* key;
    const char* desc;
};

const Binding kBindings[] = {
    { app::kSnapLeft,    VK_LEFT,  "Left ", "snap window to the left half" },
    { app::kSnapRight,   VK_RIGHT, "Right", "snap window to the right half" },
    { app::kMaximize,    VK_UP,    "Up   ", "maximize / restore" },
    { app::kCenter,      VK_DOWN,  "Down ", "center on the current monitor" },
    { app::kNextMonitor, 'M',      "M    ", "send window to next monitor" },
    { app::kReload,      'R',      "R    ", "reload the chart and play it" },
    { app::kPlayToggle,  'P',      "P    ", "play / pause the chart" },
    { app::kStopAll,     'S',      "S    ", "stop playback" },
    { app::kQuit,        'Q',      "Q    ", "quit WindowsMove" },
};

void RegisterAllHotkeys() {
    for (const auto& b : kBindings) {
        if (!RegisterHotKey(nullptr, b.id, kModifiers, b.vk)) {
            printf("[FAILED] %s+%s : %s\n", kChord, b.key, b.desc);
        }
    }
    for (int n = 1; n <= 9; ++n) {
        RegisterHotKey(nullptr, app::kMonitorBase + n - 1, kModifiers,
                       static_cast<UINT>('0' + n));
    }
}

void UnregisterAllHotkeys() {
    for (const auto& b : kBindings) {
        UnregisterHotKey(nullptr, b.id);
    }
    for (int n = 0; n < 9; ++n) {
        UnregisterHotKey(nullptr, app::kMonitorBase + n);
    }
}

} // namespace

int app::Run(const std::wstring& chartFile) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"WindowsMove.SingleInstance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        printf("WindowsMove is already running.\n");
        CloseHandle(mutex);
        return 0;
    }

    if (!app::Init(GetModuleHandleW(nullptr))) {
        printf("Failed to create the main window.\n");
        return 1;
    }

    HWND console = GetConsoleWindow();
    if (console) {
        ShowWindow(console, SW_HIDE);
    }

    RegisterAllHotkeys();

    if (!chartFile.empty()) {
        app::LoadChart(chartFile, true);
    }

    MSG msg{};
    bool running = true;
    while (running) {
        if (app::Playing()) {
            // Drain everything that is pending, then advance exactly one frame
            // and wait for the next display refresh.
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    running = false;
                    break;
                }
                if (msg.message == WM_HOTKEY) {
                    app::OnHotkey(static_cast<int>(msg.wParam));
                    continue;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!running) {
                break;
            }
            if (!app::Playing()) {
                continue;
            }
            app::FrameTick();
            wmove::platform::WaitForFrame();
            continue;
        }

        if (!GetMessageW(&msg, nullptr, 0, 0)) {
            break;
        }
        if (msg.message == WM_HOTKEY) {
            app::OnHotkey(static_cast<int>(msg.wParam));
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    UnregisterAllHotkeys();
    app::Shutdown();

    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return 0;
}