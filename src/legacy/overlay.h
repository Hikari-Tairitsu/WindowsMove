#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <vector>

namespace wmove {

// Full-screen editing layer for placing motion-path waypoints with the mouse.
//
// Left click  -> AddPoint at the cursor position
// Right click -> Finish
// Esc         -> Cancel
// Backspace   -> the host removes the last waypoint and redraws
class PathOverlay {
public:
    enum class Event { AddPoint, Finish, Cancel, Undo };

    using Handler = void (*)(Event ev, POINT screenPoint, void* user);

    PathOverlay() = default;
    ~PathOverlay();

    bool Create();
    void Destroy();

    void SetHandler(Handler handler, void* user);
    void SetDrawing(const std::vector<POINT>& screenPoints);

    void ShowOverlay();
    void HideOverlay();
    void Redraw();

    bool Valid() const { return hwnd_ != nullptr; }
    DWORD LastError() const { return lastError_; }

private:
    static LRESULT CALLBACK WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    LRESULT HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp);
    POINT ToScreen(LPARAM lp) const;

    HWND               hwnd_ = nullptr;
    RECT               bounds_{};
    std::vector<POINT> points_;
    Handler            handler_ = nullptr;
    void*              user_ = nullptr;
    DWORD              lastError_ = 0;
};

} // namespace wmove
