// Win32 backend for platform/stage.h: the chrome-less window a chart window
// paints into. Owns the window class, the background cache and WM_PAINT; the
// content itself comes from the painter.

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>
#include <vector>

#include "platform/stage.h"
#include "platform/win32/canvas_win32.h"

namespace wmove {
namespace platform {
namespace {

constexpr wchar_t kStageClass[] = L"WindowsMoveStage";

// What a stage window paints: its chart index, the painter that supplies the
// content, and a cached background bitmap (the gradient is per-pixel work, far
// too heavy to rebuild at 60 Hz just because an object moved).
struct StageData {
    int          index = 0;
    HWND         hwnd = nullptr;   // its own window, for screen -> client mapping
    StagePainter* painter = nullptr;
    HBITMAP      bg = nullptr;
    int          bgW = 0;
    int          bgH = 0;
};

COLORREF Mix(COLORREF a, COLORREF b, double t) {
    t = std::clamp(t, 0.0, 1.0);
    const auto ch = [&](int x, int y) {
        return static_cast<int>(std::lround(x + (y - x) * t));
    };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)),
               ch(GetBValue(a), GetBValue(b)));
}

// One accent per chart index so #0 #1 #2 stay recognisable at a glance.
COLORREF AccentFor(int index) {
    static const COLORREF palette[] = {
        RGB(0, 214, 255),   // cyan
        RGB(255, 92, 158),  // pink
        RGB(255, 176, 64),  // amber
        RGB(96, 220, 148),  // mint
        RGB(158, 132, 255), // violet
        RGB(255, 110, 96),  // coral
        RGB(96, 168, 255),  // azure
        RGB(214, 224, 110), // lime
    };
    const int n = static_cast<int>(std::size(palette));
    const int i = ((index % n) + n) % n;
    return palette[i];
}

void FillVGradient(HDC dc, const RECT& rc, COLORREF top, COLORREF bottom) {
    const int h = rc.bottom - rc.top;
    for (int y = 0; y < h; ++y) {
        const COLORREF c = Mix(top, bottom, h > 1 ? static_cast<double>(y) / (h - 1) : 0.0);
        HBRUSH brush = CreateSolidBrush(c);
        RECT line{rc.left, rc.top + y, rc.right, rc.top + y + 1};
        FillRect(dc, &line, brush);
        DeleteObject(brush);
    }
}

void RenderStageBackground(HDC dc, int w, int hgt, COLORREF accent) {
    RECT rc{0, 0, w, hgt};
    FillVGradient(dc, rc, Mix(RGB(16, 17, 24), accent, 0.10),
                  Mix(RGB(34, 36, 50), accent, 0.04));

    // Top edge glow + 1 px accent border, kept subtle.
    for (int y = 0; y < 3; ++y) {
        HBRUSH b = CreateSolidBrush(Mix(RGB(16, 17, 24), accent, 0.42 - 0.12 * y));
        RECT line{0, y, w, y + 1};
        FillRect(dc, &line, b);
        DeleteObject(b);
    }
    HBRUSH border = CreateSolidBrush(Mix(RGB(60, 62, 80), accent, 0.35));
    FrameRect(dc, &rc, border);
    DeleteObject(border);

    // Corner brackets, inset a little, length scales with the stage.
    const int inset = 6;
    const int len = std::clamp((w < hgt ? w : hgt) / 9, 10, 44);
    HBRUSH bk = CreateSolidBrush(Mix(RGB(16, 17, 24), accent, 0.72));
    struct Seg { int x, y, cx, cy; };
    const Seg segs[] = {
        {inset, inset, len, 2}, {inset, inset, 2, len},
        {w - inset - len, inset, len, 2}, {w - inset - 2, inset, 2, len},
        {inset, hgt - inset - 2, len, 2}, {inset, hgt - inset - len, 2, len},
        {w - inset - len, hgt - inset - 2, len, 2}, {w - inset - 2, hgt - inset - len, 2, len},
    };
    for (const Seg& s : segs) {
        RECT r{s.x, s.y, s.x + s.cx, s.y + s.cy};
        FillRect(dc, &r, bk);
    }
    DeleteObject(bk);
}

// Oversized index number + accent rule: the stage's placeholder identity when
// the chart has nothing to show in this window.
void RenderPlaceholder(HDC dc, const RECT& rc, int index, COLORREF accent) {
    const int w = rc.right - rc.left;
    const int hgt = rc.bottom - rc.top;
    const int inset = 6;
    const int size = std::clamp((w < hgt ? w : hgt) * 2 / 5, 22, 160);

    HFONT font = CreateFontW(-MulDiv(size, GetDeviceCaps(dc, LOGPIXELSY), 72), 0, 0, 0,
                             FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    wchar_t text[32] = {0};
    swprintf_s(text, L"%d", index);

    RECT textRc = rc;
    SetTextColor(dc, Mix(RGB(16, 17, 24), accent, 0.30));
    OffsetRect(&textRc, std::max(2, size / 40), std::max(2, size / 40));
    DrawTextW(dc, text, -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    textRc = rc;
    SetTextColor(dc, RGB(238, 240, 250));
    DrawTextW(dc, text, -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    // Short accent rule under the number, width follows the glyph run. Put it
    // below the glyph box: DT_VCENTER centres the font's line height, not the
    // ink, so anchoring on size/2 used to strike through the digit.
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SIZE glyph{};
    GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &glyph);
    const int ruleW = std::clamp(static_cast<int>(glyph.cx) + size / 2, 24, w - 32);
    int ruleY = rc.top + hgt / 2 + tm.tmHeight / 2 + std::max(4, size / 14);
    ruleY = std::min(ruleY, static_cast<int>(rc.bottom) - inset - 8);
    HBRUSH rule = CreateSolidBrush(Mix(RGB(16, 17, 24), accent, 0.85));
    RECT rr{(w - ruleW) / 2, ruleY, (w + ruleW) / 2, ruleY + 2};
    FillRect(dc, &rr, rule);
    DeleteObject(rule);

    SelectObject(dc, oldFont);
    DeleteObject(font);
}

void PaintStage(HWND hwnd, HDC target) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right - rc.left;
    const int hgt = rc.bottom - rc.top;
    if (w <= 0 || hgt <= 0) {
        return;
    }

    auto* data = reinterpret_cast<StageData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    const int index = data ? data->index : 0;
    const COLORREF accent = AccentFor(index);

    // Off-screen buffer: stages are moved every frame, so painting straight to
    // the window would flicker.
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, w, hgt);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);

    // The gradient and furniture only change with the client size; keep them in
    // a bitmap so an animated object only costs one blit plus its own text.
    const bool needBg = !data || !data->bg || data->bgW != w || data->bgH != hgt;
    if (needBg) {
        RenderStageBackground(dc, w, hgt, accent);
        if (data) {
            HDC cacheDc = CreateCompatibleDC(target);
            HBITMAP cache = CreateCompatibleBitmap(target, w, hgt);
            HGDIOBJ oldCache = SelectObject(cacheDc, cache);
            BitBlt(cacheDc, 0, 0, w, hgt, dc, 0, 0, SRCCOPY);
            SelectObject(cacheDc, oldCache);
            DeleteDC(cacheDc);
            if (data->bg) {
                DeleteObject(data->bg);
            }
            data->bg = cache;
            data->bgW = w;
            data->bgH = hgt;
        }
    } else {
        HDC cacheDc = CreateCompatibleDC(target);
        HGDIOBJ oldCache = SelectObject(cacheDc, data->bg);
        BitBlt(dc, 0, 0, w, hgt, cacheDc, 0, 0, SRCCOPY);
        SelectObject(cacheDc, oldCache);
        DeleteDC(cacheDc);
    }

    if (data && data->painter && data->painter->HasContent()) {
        // The chart supplied its own content: the placeholder number goes away.
        Point origin{};
        POINT corner{rc.left, rc.top};
        if (ClientToScreen(hwnd, &corner)) {
            origin.x = corner.x;
            origin.y = corner.y;
        }
        if (std::unique_ptr<Canvas> canvas = WrapDc(dc, w, hgt)) {
            data->painter->PaintContent(*canvas, origin);
        }
    } else {
        RenderPlaceholder(dc, rc, index, accent);
    }

    BitBlt(target, 0, 0, w, hgt, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

LRESULT CALLBACK StageProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        auto* cs = static_cast<CREATESTRUCTW*>(reinterpret_cast<void*>(lp));
        auto* data = cs ? static_cast<StageData*>(cs->lpCreateParams) : nullptr;
        if (data) {
            data->hwnd = hwnd;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(data));
        return 0;
    }
    case WM_NCDESTROY: {
        auto* data = reinterpret_cast<StageData*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (data) {
            if (data->bg) {
                DeleteObject(data->bg);
                data->bg = nullptr;
            }
            data->hwnd = nullptr;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        PaintStage(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_NCHITTEST:
        return HTTRANSPARENT;   // clicks fall through to whatever is underneath
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void EnsureStageClass() {
    static bool done = false;
    if (done) {
        return;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = StageProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));   // IDC_ARROW
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kStageClass;
    RegisterClassExW(&wc);
    done = true;
}

class StageImpl final : public Stage {
public:
    StageImpl(int index, const Rect& frame, const std::wstring& title,
              StagePainter* painter)
        : data_(std::make_unique<StageData>()) {
        data_->index = index;
        data_->painter = painter;
        EnsureStageClass();
        hwnd_ = CreateWindowExW(
            WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kStageClass, title.c_str(),
            WS_POPUP | WS_CLIPCHILDREN, frame.left, frame.top, frame.Width(),
            frame.Height(), nullptr, nullptr, GetModuleHandleW(nullptr), data_.get());
    }

    ~StageImpl() override {
        if (hwnd_) {
            DestroyWindow(hwnd_);
            hwnd_ = nullptr;
        }
    }

    WindowId Id() const override { return FromNativeHandle(hwnd_); }

    Point ClientOrigin() const override {
        Point origin{};
        if (!hwnd_) {
            return origin;
        }
        RECT rc{};
        if (GetClientRect(hwnd_, &rc)) {
            POINT p{rc.left, rc.top};
            if (ClientToScreen(hwnd_, &p)) {
                origin.x = p.x;
                origin.y = p.y;
            }
        }
        return origin;
    }

    void Show() override {
        if (hwnd_) {
            ShowWindow(hwnd_, SW_SHOWNOACTIVATE);
        }
    }

    void Repaint() override {
        if (hwnd_) {
            InvalidateRect(hwnd_, nullptr, FALSE);
        }
    }

    void RepaintNow() override {
        if (hwnd_) {
            RedrawWindow(hwnd_, nullptr, nullptr,
                         RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
        }
    }

private:
    std::unique_ptr<StageData> data_;
    HWND hwnd_ = nullptr;
};

} // namespace

std::unique_ptr<Stage> Stage::Create(int index, const Rect& frame,
                                     const std::wstring& title,
                                     StagePainter* painter) {
    auto stage = std::make_unique<StageImpl>(index, frame, title, painter);
    if (stage->Id() == kNoWindow) {
        return nullptr;
    }
    return stage;
}

} // namespace platform
} // namespace wmove