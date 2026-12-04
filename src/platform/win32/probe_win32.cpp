// Win32 backend for platform/probe.h: hidden top-level windows for the self test
// and a z-order position query.

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include "platform/probe.h"

namespace wmove {
namespace platform {
namespace {

constexpr const wchar_t* kProbeClass = L"WindowsMoveSelfTest";

// Registered once; a second call is harmless. Failure leaves the class absent
// and CreateProbeWindow then reports kNoWindow.
bool EnsureProbeClass() {
    static const bool ready = [] {
        WNDCLASSEXW wc{};
        wc.cbSize = sizeof(wc);
        wc.lpfnWndProc = DefWindowProcW;
        wc.hInstance = GetModuleHandleW(nullptr);
        wc.lpszClassName = kProbeClass;
        if (RegisterClassExW(&wc)) {
            return true;
        }
        return GetLastError() == ERROR_CLASS_ALREADY_EXISTS;
    }();
    return ready;
}

} // namespace

WindowId CreateProbeWindow(const std::wstring& title, const Rect& frame) {
    if (!EnsureProbeClass()) {
        return kNoWindow;
    }
    HWND hwnd = CreateWindowExW(0, kProbeClass, title.c_str(), WS_OVERLAPPEDWINDOW,
                                frame.left, frame.top, frame.Width(), frame.Height(),
                                nullptr, nullptr, GetModuleHandleW(nullptr), nullptr);
    return hwnd ? FromNativeHandle(hwnd) : kNoWindow;
}

void DestroyProbeWindow(WindowId id) {
    HWND hwnd = static_cast<HWND>(ToNativeHandle(id));
    if (hwnd) {
        DestroyWindow(hwnd);
    }
}

int ZOrderIndex(WindowId id) {
    HWND hwnd = static_cast<HWND>(ToNativeHandle(id));
    if (!hwnd || !IsWindow(hwnd)) {
        return 0;
    }
    int below = 0;
    for (HWND w = GetWindow(hwnd, GW_HWNDNEXT); w; w = GetWindow(w, GW_HWNDNEXT)) {
        ++below;
    }
    return below + 1;
}

} // namespace platform
} // namespace wmove