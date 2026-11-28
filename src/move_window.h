#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <vector>

namespace wmove {

struct MonitorInfo {
    RECT   rect;      // full monitor bounds in virtual-screen coordinates
    RECT   work;      // work area (excludes taskbar)
    HMONITOR handle;
    bool   primary;
};

// Enumerates monitors sorted left-to-right, then top-to-bottom.
std::vector<MonitorInfo> EnumMonitorsSorted();

// Union of every monitor rect, in virtual-screen coordinates.
RECT VirtualScreenBounds();

// Finds the index of the monitor containing the window. Returns -1 if unknown.
int IndexOfWindowMonitor(HWND hwnd, const std::vector<MonitorInfo>& monitors);

// Moves the window to a neighboring monitor, preserving its relative position
// inside the current monitor. step = +1 next monitor, -1 previous monitor.
bool MoveToAdjacentMonitor(HWND hwnd, int step);

// Moves the window so it is centered on the monitor it currently sits on.
bool CenterOnMonitor(HWND hwnd);

// Moves the window to the given 1-based monitor index (wraps around).
bool MoveToMonitorIndex(HWND hwnd, int oneBasedIndex);

// Snaps the window to the left (side = 0) or right (side = 1) half of its
// current monitor's work area.
bool SnapToSide(HWND hwnd, int side);

// Maximizes the window, or restores it if it is already maximized.
bool ToggleMaximize(HWND hwnd);

// Restores a maximized window so that SetWindowPos has a visible effect.
void RestoreIfMaximized(HWND hwnd);

} // namespace wmove
