#include "player.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

#if defined(_WIN32)
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

namespace wm {

double programDuration(const Program& prog) {
    double end = 0.0;
    for (const Track& t : prog.tracks) end = std::max(end, t.end);
    for (const Event& e : prog.events) end = std::max(end, e.time);
    return end;
}

void playHeadless(const Program& prog, double stepMs, double durationMs,
                  const std::function<void(double, const Frame&)>& cb) {
    if (stepMs <= 0.0) stepMs = 16.0;
    const double end = durationMs > 0.0 ? durationMs : programDuration(prog);
    for (double t = 0.0; t <= end + 1e-9; t += stepMs) {
        cb(t, sampleAt(prog, t));
    }
}

#if defined(_WIN32)

namespace {

struct EnumCtx {
    const std::string* needle = nullptr;
    HWND               found  = nullptr;
    std::string        title;
};

BOOL CALLBACK enumProc(HWND hwnd, LPARAM param) {
    EnumCtx* ctx = reinterpret_cast<EnumCtx*>(param);
    if (!IsWindowVisible(hwnd)) return TRUE;
    const int len = GetWindowTextLengthW(hwnd);
    if (len <= 0) return TRUE;
    std::wstring wtitle(static_cast<size_t>(len) + 1, L'\0');
    GetWindowTextW(hwnd, &wtitle[0], len + 1);
    wtitle.resize(static_cast<size_t>(len));

    // 标题按系统页翻译成 UTF-8，再找子串
    const int bytes = WideCharToMultiByte(CP_UTF8, 0, wtitle.c_str(), len, nullptr, 0, nullptr, nullptr);
    if (bytes <= 0) return TRUE;
    std::string utf8(static_cast<size_t>(bytes), '\0');
    WideCharToMultiByte(CP_UTF8, 0, wtitle.c_str(), len, &utf8[0], bytes, nullptr, nullptr);

    if (utf8.find(*ctx->needle) != std::string::npos) {
        ctx->found = hwnd;
        ctx->title = utf8;
        return FALSE;
    }
    return TRUE;
}

double nowMs() {
    static LARGE_INTEGER freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    LARGE_INTEGER c{};
    QueryPerformanceCounter(&c);
    return static_cast<double>(c.QuadPart) * 1000.0 / static_cast<double>(freq.QuadPart);
}

void sleepMs(double ms) {
    if (ms <= 0.0) return;
    Sleep(static_cast<DWORD>(ms));
}

} // namespace

bool findWindowByTitle(const std::string& needle, void** hwnd, std::string& title) {
    EnumCtx ctx;
    ctx.needle = &needle;
    EnumWindows(enumProc, reinterpret_cast<LPARAM>(&ctx));
    if (!ctx.found) return false;
    *hwnd  = ctx.found;
    title  = ctx.title;
    return true;
}

bool windowRect(void* hwndRaw, int& left, int& top, int& width, int& height) {
    HWND hwnd = reinterpret_cast<HWND>(hwndRaw);
    RECT r{};
    if (!GetWindowRect(hwnd, &r)) return false;
    left   = r.left;
    top    = r.top;
    width  = r.right - r.left;
    height = r.bottom - r.top;
    return true;
}

bool playToWindow(const Program& prog, void* hwndRaw, double durationMs, std::string& err) {
    HWND hwnd = reinterpret_cast<HWND>(hwndRaw);

    // 找一个挂了 window 的对象：v0.1 只有一个窗口，取第一个就行
    const ObjectDef* target = nullptr;
    for (const ObjectDef& o : prog.objects) {
        if (World::hasComponent(o, "window")) { target = &o; break; }
    }
    if (!target) {
        err = "the chart has no object with a window component";
        return false;
    }
    const std::string prefix = target->name + ".";

    RECT orig{};
    GetWindowRect(hwnd, &orig);
    // 记下原来的样式与位置，播完放回去
    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);

    const double end = durationMs > 0.0 ? durationMs : programDuration(prog);
    const double t0  = nowMs();
    double t = 0.0;

    SetWindowPos(hwnd, HWND_TOP, 0, 0, 0, 0,
                 SWP_NOSIZE | SWP_NOMOVE | SWP_NOZORDER | SWP_NOACTIVATE);

    while (t <= end) {
        const Frame frame = sampleAt(prog, t);
        double px = 0.5, py = 0.5, h = static_cast<double>(orig.bottom - orig.top),
               w = static_cast<double>(orig.right - orig.left), ox = 0.0, oy = 0.0;
        for (const auto& kv : frame) {
            if (kv.first.compare(0, prefix.size(), prefix) != 0) continue;
            const std::string leaf = kv.first.substr(prefix.size());
            if (leaf == "transformer.position.x") px = kv.second;
            else if (leaf == "transformer.position.y") py = kv.second;
            else if (leaf == "window.size.height") h = kv.second;
            else if (leaf == "window.size.width") w = kv.second;
            else if (leaf == "window.displayOffset.x") ox = kv.second;
            else if (leaf == "window.displayOffset.y") oy = kv.second;
        }
        // 位置是比例（换到屏幕像素）、尺寸是像素；窗口左上角 = position + displayOffset
        const int left = static_cast<int>(std::lround(px * screenW + ox));
        const int top  = static_cast<int>(std::lround(py * screenH + oy));
        const int iw   = static_cast<int>(std::lround(w));
        const int ih   = static_cast<int>(std::lround(h));
        SetWindowPos(hwnd, nullptr, left, top, iw, ih, SWP_NOZORDER | SWP_NOACTIVATE);

        sleepMs(1.0);
        t = nowMs() - t0;
    }

    SetWindowPos(hwnd, nullptr, orig.left, orig.top, orig.right - orig.left,
                 orig.bottom - orig.top, SWP_NOZORDER | SWP_NOACTIVATE);
    return true;
}

#endif

} // namespace wm