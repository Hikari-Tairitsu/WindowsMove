#pragma once

// Window / monitor services, phrased OS-neutrally.
//
// A `WindowId` is an opaque handle value; on Windows it is the HWND cast to an
// integer. Everything else in the core layers stores only WindowId and the
// plain geometry types from platform/types.h, so adding a backend for another
// OS means implementing this header, not touching chart / compiled / player.

#include <cstdint>
#include <string>
#include <vector>

#include "platform/types.h"

namespace wmove {
namespace platform {

using WindowId = std::uintptr_t;
constexpr WindowId kNoWindow = 0;

// Pointer-sized native handle <-> opaque id. Only a platform front end (the
// Win32 panel) needs these two.
WindowId FromNativeHandle(void* native);
void*    ToNativeHandle(WindowId id);

struct Monitor {
    Rect  rect;        // full bounds in virtual-screen coordinates
    Rect  work;        // work area (excludes taskbar)
    bool  primary = false;
    void* native = nullptr;   // backend handle, not portable
};

// Sorted left to right, then top to bottom, so "monitor 1" is stable.
std::vector<Monitor> Monitors();

// Union of every monitor, in virtual-screen coordinates.
Rect VirtualScreenRect();

struct WindowInfo {
    WindowId     id = kNoWindow;
    std::wstring title;
    std::wstring className;
    std::uint32_t pid = 0;
    Rect         frame;
};

// Top-level, visible windows of other processes, in enumeration order.
std::vector<WindowInfo> TopLevelWindows();

bool Alive(WindowId id);

// Frame in virtual-screen coordinates (clients + title bar + borders).
Rect Frame(WindowId id);
// Client area in virtual-screen coordinates.
Rect ClientRectOnScreen(WindowId id);

// Move / resize. `activate == false` never steals focus.
bool SetFrame(WindowId id, int x, int y, int width, int height, bool activate);
// Move only, keeping the current size.
bool SetPosition(WindowId id, int x, int y, bool activate);
// Return the window to normal from maximized / minimized before moving it.
void RestoreIfMaximized(WindowId id);

bool IsTopmost(WindowId id);
// Put `id` directly below `ceiling` in the z-order; kNoWindow means "as high as
// possible" and a topmost `ceiling` raises `id` into the topmost band.
bool PlaceBelow(WindowId id, WindowId ceiling);
// Put `id` at the top of the normal band.
bool BringToFront(WindowId id);

bool Focus(WindowId id);

// Monitor helpers used by the panel's hotkeys.
int  MonitorIndexOf(WindowId id);
bool MoveToAdjacentMonitor(WindowId id, int step);
bool MoveToMonitorIndex(WindowId id, int oneBasedIndex);
bool CenterOnMonitor(WindowId id);
bool SnapToSide(WindowId id, int side);   // 0 = left half, 1 = right half
bool ToggleMaximize(WindowId id);

} // namespace platform
} // namespace wmove