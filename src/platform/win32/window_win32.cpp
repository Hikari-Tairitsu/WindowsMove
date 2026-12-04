// Win32 backend for platform/window.h. Every Win32 window API the core needs
// goes through here; nothing above this file includes <windows.h>.

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <string>
#include <vector>

#include "platform/window.h"

namespace wmove {
namespace platform {
namespace {

Rect FromRect(const RECT& r) {
    return Rect{r.left, r.top, r.right, r.bottom};
}

HWND Hwnd(WindowId id) {
    return reinterpret_cast<HWND>(id);
}

BOOL CALLBACK EnumMonitorProc(HMONITOR mon, HDC, LPRECT, LPARAM param) {
    auto* list = reinterpret_cast<std::vector<Monitor>*>(param);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfoW(mon, &mi)) {
        return TRUE;
    }
    Monitor info{};
    info.rect = FromRect(mi.rcMonitor);
    info.work = FromRect(mi.rcWork);
    info.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    info.native = mon;
    list->push_back(info);
    return TRUE;
}

struct EnumWindowsState {
    std::vector<WindowInfo>* out = nullptr;
};

BOOL CALLBACK EnumWindowProc(HWND hwnd, LPARAM param) {
    auto* state = reinterpret_cast<EnumWindowsState*>(param);
    if (!IsWindowVisible(hwnd)) {
        return TRUE;
    }
    if (GetWindow(hwnd, GW_OWNER) != nullptr) {
        return TRUE;
    }
    const LONG_PTR style = GetWindowLongPtrW(hwnd, GWL_STYLE);
    if ((style & WS_CHILD) != 0) {
        return TRUE;
    }
    RECT frame{};
    if (!GetWindowRect(hwnd, &frame)) {
        return TRUE;
    }
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) {
        return TRUE;
    }
    std::wstring title(static_cast<size_t>(len) + 1, L'\0');
    const int copied = GetWindowTextW(hwnd, title.data(), len + 1);
    if (copied <= 0) {
        return TRUE;
    }
    title.resize(static_cast<size_t>(copied));

    std::wstring cls(256, L'\0');
    const int clsLen = GetClassNameW(hwnd, cls.data(), 256);
    cls.resize(clsLen > 0 ? static_cast<size_t>(clsLen) : 0);

    DWORD pid = 0;
    GetWindowThreadProcessId(hwnd, &pid);

    WindowInfo info{};
    info.id = reinterpret_cast<WindowId>(hwnd);
    info.title = title;
    info.className = cls;
    info.pid = static_cast<std::uint32_t>(pid);
    info.frame = FromRect(frame);
    state->out->push_back(info);
    return TRUE;
}

bool MoveByFraction(HWND hwnd, const Monitor& from, const Monitor& to) {
    RECT wr{};
    if (!GetWindowRect(hwnd, &wr)) {
        return false;
    }
    const int fromW = from.rect.Width();
    const int fromH = from.rect.Height();
    if (fromW <= 0 || fromH <= 0) {
        return false;
    }
    const double fx = static_cast<double>(wr.left - from.rect.left) / fromW;
    const double fy = static_cast<double>(wr.top - from.rect.top) / fromH;

    const int workW = to.work.Width();
    const int workH = to.work.Height();
    int winW = std::min(static_cast<int>(wr.right - wr.left), workW);
    int winH = std::min(static_cast<int>(wr.bottom - wr.top), workH);

    const int x = to.work.left + static_cast<int>(std::lround(fx * (workW - winW)));
    const int y = to.work.top + static_cast<int>(std::lround(fy * (workH - winH)));
    return SetWindowPos(hwnd, nullptr, x, y, winW, winH,
                        SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER) != FALSE;
}

} // namespace

WindowId FromNativeHandle(void* native) {
    return reinterpret_cast<WindowId>(native);
}

void* ToNativeHandle(WindowId id) {
    return reinterpret_cast<void*>(id);
}

std::vector<Monitor> Monitors() {
    std::vector<Monitor> list;
    EnumDisplayMonitors(nullptr, nullptr, EnumMonitorProc,
                        reinterpret_cast<LPARAM>(&list));
    std::sort(list.begin(), list.end(), [](const Monitor& a, const Monitor& b) {
        if (a.rect.left != b.rect.left) {
            return a.rect.left < b.rect.left;
        }
        return a.rect.top < b.rect.top;
    });
    return list;
}

Rect VirtualScreenRect() {
    const std::vector<Monitor> list = Monitors();
    if (list.empty()) {
        return Rect{};
    }
    Rect box = list.front().rect;
    for (const Monitor& m : list) {
        box.left = std::min(box.left, m.rect.left);
        box.top = std::min(box.top, m.rect.top);
        box.right = std::max(box.right, m.rect.right);
        box.bottom = std::max(box.bottom, m.rect.bottom);
    }
    return box;
}

std::vector<WindowInfo> TopLevelWindows() {
    std::vector<WindowInfo> out;
    EnumWindowsState state{&out};
    EnumWindows(EnumWindowProc, reinterpret_cast<LPARAM>(&state));
    return out;
}

bool Alive(WindowId id) {
    return id != kNoWindow && IsWindow(Hwnd(id));
}

Rect Frame(WindowId id) {
    RECT r{};
    if (!Alive(id) || !GetWindowRect(Hwnd(id), &r)) {
        return Rect{};
    }
    return FromRect(r);
}

Rect ClientRectOnScreen(WindowId id) {
    RECT r{};
    if (!Alive(id) || !GetClientRect(Hwnd(id), &r)) {
        return Rect{};
    }
    POINT origin{r.left, r.top};
    ClientToScreen(Hwnd(id), &origin);
    return Rect{origin.x, origin.y, origin.x + (r.right - r.left),
                origin.y + (r.bottom - r.top)};
}

bool SetFrame(WindowId id, int x, int y, int width, int height, bool activate) {
    if (!Alive(id)) {
        return false;
    }
    UINT flags = SWP_NOOWNERZORDER | SWP_NOZORDER;
    if (!activate) {
        flags |= SWP_NOACTIVATE;
    }
    return SetWindowPos(Hwnd(id), nullptr, x, y, width, height, flags) != FALSE;
}

bool SetPosition(WindowId id, int x, int y, bool activate) {
    if (!Alive(id)) {
        return false;
    }
    UINT flags = SWP_NOSIZE | SWP_NOOWNERZORDER | SWP_NOZORDER;
    if (!activate) {
        flags |= SWP_NOACTIVATE;
    }
    return SetWindowPos(Hwnd(id), nullptr, x, y, 0, 0, flags) != FALSE;
}

void RestoreIfMaximized(WindowId id) {
    if (!Alive(id)) {
        return;
    }
    HWND hwnd = Hwnd(id);
    if (IsZoomed(hwnd) || IsIconic(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
        // Let the window manager settle the restored geometry.
        Sleep(30);
    }
}

bool IsTopmost(WindowId id) {
    if (!Alive(id)) {
        return false;
    }
    const LONG_PTR ex = GetWindowLongPtrW(Hwnd(id), GWL_EXSTYLE);
    return (ex & WS_EX_TOPMOST) != 0;
}

bool PlaceBelow(WindowId id, WindowId ceiling) {
    if (!Alive(id)) {
        return false;
    }
    HWND after = HWND_TOP;
    if (ceiling != kNoWindow && Alive(ceiling)) {
        after = Hwnd(ceiling);
    } else if (IsTopmost(id)) {
        after = HWND_TOPMOST;
    }
    return SetWindowPos(Hwnd(id), after, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                            SWP_NOOWNERZORDER) != FALSE;
}

bool BringToFront(WindowId id) {
    if (!Alive(id)) {
        return false;
    }
    return SetWindowPos(Hwnd(id), HWND_TOP, 0, 0, 0, 0,
                        SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE |
                            SWP_NOOWNERZORDER) != FALSE;
}

bool Focus(WindowId id) {
    if (!Alive(id)) {
        return false;
    }
    return SetForegroundWindow(Hwnd(id)) != FALSE;
}

int MonitorIndexOf(WindowId id) {
    if (!Alive(id)) {
        return -1;
    }
    const std::vector<Monitor> list = Monitors();
    const HMONITOR current = MonitorFromWindow(Hwnd(id), MONITOR_DEFAULTTONEAREST);
    for (size_t i = 0; i < list.size(); ++i) {
        if (list[i].native == current) {
            return static_cast<int>(i);
        }
    }
    // Handles can change; fall back to geometric containment.
    const Rect frame = Frame(id);
    if (!frame.Empty()) {
        const Point centre{(frame.left + frame.right) / 2, (frame.top + frame.bottom) / 2};
        for (size_t i = 0; i < list.size(); ++i) {
            const Rect& r = list[i].rect;
            if (centre.x >= r.left && centre.x < r.right && centre.y >= r.top &&
                centre.y < r.bottom) {
                return static_cast<int>(i);
            }
        }
    }
    return -1;
}

bool MoveToAdjacentMonitor(WindowId id, int step) {
    if (!Alive(id)) {
        return false;
    }
    const std::vector<Monitor> list = Monitors();
    if (list.size() < 2) {
        return false;
    }
    const int idx = MonitorIndexOf(id);
    if (idx < 0) {
        return false;
    }
    const int count = static_cast<int>(list.size());
    const int target = ((idx + step) % count + count) % count;
    RestoreIfMaximized(id);
    return MoveByFraction(Hwnd(id), list[static_cast<size_t>(idx)],
                          list[static_cast<size_t>(target)]);
}

bool MoveToMonitorIndex(WindowId id, int oneBasedIndex) {
    if (!Alive(id) || oneBasedIndex < 1) {
        return false;
    }
    const std::vector<Monitor> list = Monitors();
    if (oneBasedIndex > static_cast<int>(list.size())) {
        return false;
    }
    int idx = MonitorIndexOf(id);
    if (idx < 0) {
        idx = 0;
    }
    RestoreIfMaximized(id);
    return MoveByFraction(Hwnd(id), list[static_cast<size_t>(idx)],
                          list[static_cast<size_t>(oneBasedIndex - 1)]);
}

bool CenterOnMonitor(WindowId id) {
    if (!Alive(id)) {
        return false;
    }
    RestoreIfMaximized(id);
    const std::vector<Monitor> list = Monitors();
    int idx = MonitorIndexOf(id);
    if (idx < 0) {
        idx = 0;
    }
    if (list.empty()) {
        return false;
    }
    const Rect& work = list[static_cast<size_t>(idx)].work;
    const Rect frame = Frame(id);
    if (frame.Empty()) {
        return false;
    }
    const int x = work.left + (work.Width() - frame.Width()) / 2;
    const int y = work.top + (work.Height() - frame.Height()) / 2;
    return SetWindowPos(Hwnd(id), nullptr, x, y, 0, 0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE |
                            SWP_NOOWNERZORDER) != FALSE;
}

bool SnapToSide(WindowId id, int side) {
    if (!Alive(id)) {
        return false;
    }
    RestoreIfMaximized(id);
    const std::vector<Monitor> list = Monitors();
    int idx = MonitorIndexOf(id);
    if (idx < 0) {
        idx = 0;
    }
    if (list.empty()) {
        return false;
    }
    const Rect& work = list[static_cast<size_t>(idx)].work;
    const int winW = work.Width() / 2;
    const int x = (side == 0) ? work.left : work.left + work.Width() - winW;
    return SetWindowPos(Hwnd(id), nullptr, x, work.top, winW, work.Height(),
                        SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER) != FALSE;
}

bool ToggleMaximize(WindowId id) {
    if (!Alive(id)) {
        return false;
    }
    HWND hwnd = Hwnd(id);
    ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
    return true;
}

} // namespace platform
} // namespace wmove