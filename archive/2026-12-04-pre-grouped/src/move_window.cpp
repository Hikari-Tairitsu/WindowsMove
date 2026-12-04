#include "move_window.h"

#include <algorithm>
#include <cmath>

namespace wmove {
namespace {

BOOL CALLBACK EnumProc(HMONITOR hMon, HDC, LPRECT, LPARAM lparam) {
    auto* list = reinterpret_cast<std::vector<MonitorInfo>*>(lparam);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfo(hMon, &mi)) {
        return TRUE;
    }
    MonitorInfo info{};
    info.rect = mi.rcMonitor;
    info.work = mi.rcWork;
    info.handle = hMon;
    info.primary = (mi.dwFlags & MONITORINFOF_PRIMARY) != 0;
    list->push_back(info);
    return TRUE;
}

} // namespace

std::vector<MonitorInfo> EnumMonitorsSorted() {
    std::vector<MonitorInfo> list;
    EnumDisplayMonitors(nullptr, nullptr, EnumProc, reinterpret_cast<LPARAM>(&list));

    std::sort(list.begin(), list.end(), [](const MonitorInfo& a, const MonitorInfo& b) {
        if (a.rect.left != b.rect.left) return a.rect.left < b.rect.left;
        return a.rect.top < b.rect.top;
    });
    return list;
}

RECT VirtualScreenBounds() {
    auto monitors = EnumMonitorsSorted();
    if (monitors.empty()) {
        return RECT{ 0, 0, 0, 0 };
    }
    RECT b = monitors.front().rect;
    for (const auto& m : monitors) {
        b.left = (m.rect.left < b.left) ? m.rect.left : b.left;
        b.top = (m.rect.top < b.top) ? m.rect.top : b.top;
        b.right = (m.rect.right > b.right) ? m.rect.right : b.right;
        b.bottom = (m.rect.bottom > b.bottom) ? m.rect.bottom : b.bottom;
    }
    return b;
}

int IndexOfWindowMonitor(HWND hwnd, const std::vector<MonitorInfo>& monitors) {    HMONITOR current = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    for (size_t i = 0; i < monitors.size(); ++i) {
        if (monitors[i].handle == current) {
            return static_cast<int>(i);
        }
    }
    // Fall back to geometric containment (handles monitor handles changing).
    RECT wr{};
    if (GetWindowRect(hwnd, &wr)) {
        POINT center{ (wr.left + wr.right) / 2, (wr.top + wr.bottom) / 2 };
        for (size_t i = 0; i < monitors.size(); ++i) {
            if (PtInRect(&monitors[i].rect, center)) {
                return static_cast<int>(i);
            }
        }
    }
    return -1;
}

void RestoreIfMaximized(HWND hwnd) {
    if (IsZoomed(hwnd)) {
        ShowWindow(hwnd, SW_RESTORE);
        // Give the window manager a chance to settle the restored geometry.
        Sleep(30);
    }
}

static bool MoveByFraction(HWND hwnd, const MonitorInfo& from, const MonitorInfo& to) {
    RECT wr{};
    if (!GetWindowRect(hwnd, &wr)) {
        return false;
    }

    int fromW = from.rect.right - from.rect.left;
    int fromH = from.rect.bottom - from.rect.top;
    if (fromW <= 0 || fromH <= 0) {
        return false;
    }

    // Relative offsets of the window inside the source monitor (0..1).
    double fx = static_cast<double>(wr.left - from.rect.left) / fromW;
    double fy = static_cast<double>(wr.top - from.rect.top) / fromH;

    int workW = to.work.right - to.work.left;
    int workH = to.work.bottom - to.work.top;
    int winW = wr.right - wr.left;
    int winH = wr.bottom - wr.top;

    // Never let the window exceed the destination work area.
    winW = std::min(winW, workW);
    winH = std::min(winH, workH);

    int x = to.work.left + static_cast<int>(std::lround(fx * (workW - winW)));
    int y = to.work.top + static_cast<int>(std::lround(fy * (workH - winH)));

    return SetWindowPos(hwnd, nullptr, x, y, winW, winH,
                        SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER) != FALSE;
}

bool MoveToAdjacentMonitor(HWND hwnd, int step) {
    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }
    auto monitors = EnumMonitorsSorted();
    if (monitors.size() < 2) {
        return false;
    }

    int idx = IndexOfWindowMonitor(hwnd, monitors);
    if (idx < 0) {
        return false;
    }

    int count = static_cast<int>(monitors.size());
    int target = ((idx + step) % count + count) % count;

    RestoreIfMaximized(hwnd);
    return MoveByFraction(hwnd, monitors[idx], monitors[target]);
}

bool MoveToMonitorIndex(HWND hwnd, int oneBasedIndex) {
    if (!hwnd || !IsWindow(hwnd) || oneBasedIndex < 1) {
        return false;
    }
    auto monitors = EnumMonitorsSorted();
    if (oneBasedIndex > static_cast<int>(monitors.size())) {
        return false;
    }

    int idx = IndexOfWindowMonitor(hwnd, monitors);
    if (idx < 0) {
        idx = 0;
    }

    RestoreIfMaximized(hwnd);
    return MoveByFraction(hwnd, monitors[idx], monitors[oneBasedIndex - 1]);
}

bool CenterOnMonitor(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }
    RestoreIfMaximized(hwnd);

    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfo(mon, &mi)) {
        return false;
    }

    RECT wr{};
    if (!GetWindowRect(hwnd, &wr)) {
        return false;
    }
    int winW = wr.right - wr.left;
    int winH = wr.bottom - wr.top;
    int workW = mi.rcWork.right - mi.rcWork.left;
    int workH = mi.rcWork.bottom - mi.rcWork.top;

    int x = mi.rcWork.left + (workW - winW) / 2;
    int y = mi.rcWork.top + (workH - winH) / 2;

    return SetWindowPos(hwnd, nullptr, x, y, 0, 0,
                        SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER) != FALSE;
}

bool SnapToSide(HWND hwnd, int side) {
    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }
    RestoreIfMaximized(hwnd);

    HMONITOR mon = MonitorFromWindow(hwnd, MONITOR_DEFAULTTONEAREST);
    MONITORINFO mi{};
    mi.cbSize = sizeof(mi);
    if (!GetMonitorInfo(mon, &mi)) {
        return false;
    }

    int workW = mi.rcWork.right - mi.rcWork.left;
    int workH = mi.rcWork.bottom - mi.rcWork.top;
    int winW = workW / 2;
    int x = (side == 0) ? mi.rcWork.left : mi.rcWork.left + workW - winW;

    return SetWindowPos(hwnd, nullptr, x, mi.rcWork.top, winW, workH,
                        SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER) != FALSE;
}

bool ToggleMaximize(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) {
        return false;
    }
    ShowWindow(hwnd, IsZoomed(hwnd) ? SW_RESTORE : SW_MAXIMIZE);
    return true;
}

} // namespace wmove
