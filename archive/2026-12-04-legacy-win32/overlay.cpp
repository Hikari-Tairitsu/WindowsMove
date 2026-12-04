#include "overlay.h"
#include "move_window.h"
#include <windowsx.h>

namespace wmove {
namespace {

const wchar_t kOverlayClass[] = L"WindowsMovePathEditor";

// Black is the color key: everything painted black becomes fully transparent.
const COLORREF kKeyColor = RGB(0, 0, 0);
const COLORREF kLineColor = RGB(255, 176, 32);
const COLORREF kMarkColor = RGB(64, 224, 208);
const COLORREF kLabelColor = RGB(255, 255, 255);

void DrawMarker(HDC dc, POINT p, int radius) {
    HBRUSH brush = CreateSolidBrush(kMarkColor);
    HGDIOBJ old = SelectObject(dc, brush);
    Ellipse(dc, p.x - radius, p.y - radius, p.x + radius, p.y + radius);
    SelectObject(dc, old);
    DeleteObject(brush);
}

} // namespace

PathOverlay::~PathOverlay() {
    Destroy();
}

bool PathOverlay::Create() {
    if (hwnd_) {
        return true;
    }
    lastError_ = 0;

    HINSTANCE inst = GetModuleHandleW(nullptr);

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = &PathOverlay::WndProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_CROSS);
    wc.lpszClassName = kOverlayClass;
    wc.hbrBackground = nullptr;
    if (!RegisterClassExW(&wc)) {
        DWORD err = GetLastError();
        if (err != ERROR_CLASS_ALREADY_EXISTS) {
            lastError_ = err;
            return false;
        }
    }

    bounds_ = VirtualScreenBounds();
    if (bounds_.right - bounds_.left <= 0 || bounds_.bottom - bounds_.top <= 0) {
        lastError_ = ERROR_INVALID_WINDOW_HANDLE;
        return false;
    }

    // No WS_EX_TRANSPARENT: this layer must receive clicks while placing points.
    hwnd_ = CreateWindowExW(
        WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
        kOverlayClass, L"WindowsMove path editor", WS_POPUP,
        bounds_.left, bounds_.top,
        bounds_.right - bounds_.left, bounds_.bottom - bounds_.top,
        nullptr, nullptr, inst, this);

    if (!hwnd_) {
        lastError_ = GetLastError();
        return false;
    }

    SetLayeredWindowAttributes(hwnd_, kKeyColor, 255, LWA_COLORKEY);
    return true;
}

void PathOverlay::Destroy() {
    if (hwnd_) {
        DestroyWindow(hwnd_);
        hwnd_ = nullptr;
    }
    UnregisterClassW(kOverlayClass, GetModuleHandleW(nullptr));
}

void PathOverlay::SetHandler(Handler handler, void* user) {
    handler_ = handler;
    user_ = user;
}

void PathOverlay::SetDrawing(const std::vector<POINT>& screenPoints) {
    points_ = screenPoints;
    Redraw();
}

void PathOverlay::ShowOverlay() {
    if (!hwnd_) {
        return;
    }
    ShowWindow(hwnd_, SW_SHOW);
    SetWindowPos(hwnd_, HWND_TOPMOST, bounds_.left, bounds_.top,
                 bounds_.right - bounds_.left, bounds_.bottom - bounds_.top,
                 SWP_NOACTIVATE | SWP_SHOWWINDOW);
    SetForegroundWindow(hwnd_);
    SetFocus(hwnd_);
    Redraw();
}

void PathOverlay::HideOverlay() {
    if (hwnd_) {
        ShowWindow(hwnd_, SW_HIDE);
    }
}

void PathOverlay::Redraw() {
    if (!hwnd_) {
        return;
    }
    InvalidateRect(hwnd_, nullptr, TRUE);
    UpdateWindow(hwnd_);
}

POINT PathOverlay::ToScreen(LPARAM lp) const {
    POINT p{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
    p.x += bounds_.left;
    p.y += bounds_.top;
    return p;
}

LRESULT CALLBACK PathOverlay::WndProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    if (msg == WM_NCCREATE) {
        auto* self = reinterpret_cast<PathOverlay*>(
            reinterpret_cast<CREATESTRUCTW*>(lp)->lpCreateParams);
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(self));
    }

    auto* self = reinterpret_cast<PathOverlay*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    if (self) {
        return self->HandleMessage(hwnd, msg, wp, lp);
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

LRESULT PathOverlay::HandleMessage(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_ERASEBKGND:
            return 1;

        case WM_LBUTTONDOWN:
            if (handler_) {
                handler_(Event::AddPoint, ToScreen(lp), user_);
            }
            return 0;

        case WM_RBUTTONDOWN:
            if (handler_) {
                handler_(Event::Finish, ToScreen(lp), user_);
            }
            return 0;

        case WM_KEYDOWN:
            if (!handler_) {
                break;
            }
            if (wp == VK_ESCAPE) {
                handler_(Event::Cancel, POINT{}, user_);
                return 0;
            }
            if (wp == VK_BACK) {
                handler_(Event::Undo, POINT{}, user_);
                return 0;
            }
            break;

        case WM_PAINT: {
            PAINTSTRUCT ps{};
            HDC dc = BeginPaint(hwnd, &ps);

            RECT client{};
            GetClientRect(hwnd, &client);
            HBRUSH keyBrush = CreateSolidBrush(kKeyColor);
            FillRect(dc, &client, keyBrush);
            DeleteObject(keyBrush);

            if (!points_.empty()) {
                std::vector<POINT> local = points_;
                for (auto& p : local) {
                    p.x -= bounds_.left;
                    p.y -= bounds_.top;
                }

                if (local.size() >= 2) {
                    HPEN pen = CreatePen(PS_SOLID, 4, kLineColor);
                    HGDIOBJ oldPen = SelectObject(dc, pen);
                    Polyline(dc, local.data(), static_cast<int>(local.size()));
                    SelectObject(dc, oldPen);
                    DeleteObject(pen);
                }

                for (const auto& p : local) {
                    DrawMarker(dc, p, 6);
                }

                SetBkMode(dc, TRANSPARENT);
                SetTextColor(dc, kLabelColor);
                wchar_t hint[128] = {0};
                swprintf_s(hint, L"%zu waypoints - left click add / right click finish / Esc cancel / Backspace undo",
                           points_.size());
                TextOutW(dc, 24, 24, hint, static_cast<int>(wcslen(hint)));
            }

            EndPaint(hwnd, &ps);
            return 0;
        }

        default:
            break;
    }
    (void)wp;
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace wmove
