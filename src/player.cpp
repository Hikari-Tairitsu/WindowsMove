#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include "player.h"

#include "move_window.h"

#include <algorithm>
#include <cmath>
#include <cstdio>

namespace wmove {
namespace {

constexpr double kMinSpeed = 0.1;
constexpr double kMaxSpeed = 10.0;

// QPC ticks -> milliseconds for the whole process.
LONGLONG PerfFreq() {
    static LONGLONG freq = [] {
        LARGE_INTEGER li{};
        QueryPerformanceFrequency(&li);
        return li.QuadPart > 0 ? li.QuadPart : 1;
    }();
    return freq;
}

LONGLONG PerfNow() {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return li.QuadPart;
}

double TicksToMs(LONGLONG ticks) {
    return static_cast<double>(ticks) * 1000.0 / static_cast<double>(PerfFreq());
}

LONGLONG MsToTicks(double ms) {
    return static_cast<LONGLONG>(ms * static_cast<double>(PerfFreq()) / 1000.0);
}

// Optional per-frame trace for debugging: point WINDOWS_MOVE_TRACE at a file
// and every applied frame is appended as "ms,x,y,w,h,hasSize". Off by default.
void TraceFrame(double positionMs, int x, int y, int w, int h, bool hasSize) {
    static FILE* fp = []() -> FILE* {
        wchar_t path[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"WINDOWS_MOVE_TRACE", path, MAX_PATH) == 0) {
            return nullptr;
        }
        FILE* file = nullptr;
        return _wfopen_s(&file, path, L"w") == 0 ? file : nullptr;
    }();
    if (!fp) {
        return;
    }
    std::fprintf(fp, "%.2f,%d,%d,%d,%d,%d\n", positionMs, x, y, w, h, hasSize ? 1 : 0);
    std::fflush(fp);
}

} // namespace

bool WindowPlayer::Start(HWND target, const Chart* chart, double speedScale) {
    Stop();

    if (!target || !IsWindow(target) || !chart || chart->Empty()) {
        return false;
    }

    RestoreIfMaximized(target);

    RECT wr{};
    if (!GetWindowRect(target, &wr)) {
        return false;
    }

    hwnd_ = target;
    chart_ = chart;
    speed_ = std::clamp(speedScale > 0.0 ? speedScale : 1.0, kMinSpeed, kMaxSpeed);
    duration_ = std::max(chart->durationMs, 0.001);
    loop_ = chart->loop;
    curW_ = static_cast<int>(wr.right - wr.left);
    curH_ = static_cast<int>(wr.bottom - wr.top);

    // The target window is window 0 and is declared like any other window.
    // When the chart states its initial state, snap the window there before
    // the first frame, so charts start from a known geometry.
    if (const ChartWindow* w0 = chart->FindWindow(0)) {
        const int w = static_cast<int>(std::lround(w0->width));
        const int h = static_cast<int>(std::lround(w0->height));
        if (w > 0 && h > 0 && (w0->x != wr.left || w0->y != wr.top ||
                               w != static_cast<int>(wr.right - wr.left) ||
                               h != static_cast<int>(wr.bottom - wr.top))) {
            SetWindowPos(target, nullptr, w0->x, w0->y, w, h,
                         SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
            curW_ = w;
            curH_ = h;
        }
    }
    hasApplied_ = false;
    startTick_ = PerfNow();

    Apply(0.0);
    return true;
}

void WindowPlayer::Stop() {
    hwnd_ = nullptr;
    chart_ = nullptr;
    duration_ = 0.0;
    loop_ = false;
}

void WindowPlayer::SetSpeedScale(double scale) {
    if (scale <= 0.0) {
        return;
    }
    const double next = std::clamp(scale, kMinSpeed, kMaxSpeed);
    if (hwnd_ && chart_ && next != speed_) {
        // Re-base the clock so the timeline does not jump.
        const double pos = RealPositionMs();
        const double elapsedNeeded = (pos + chart_->audioOffsetMs) / next;
        startTick_ = PerfNow() - MsToTicks(elapsedNeeded);
    }
    speed_ = next;
}

double WindowPlayer::RealPositionMs() const {
    if (!hwnd_ || !chart_) {
        return 0.0;
    }
    const double elapsed = TicksToMs(PerfNow() - startTick_);
    double pos = elapsed * speed_ - chart_->audioOffsetMs;
    if (pos < 0.0) {
        pos = 0.0;
    }
    if (loop_ && duration_ > 0.0 && pos > duration_) {
        pos = std::fmod(pos - duration_, duration_);
    }
    return pos;
}

double WindowPlayer::PositionMs() const {
    return std::min(RealPositionMs(), duration_);
}

void WindowPlayer::Tick() {
    if (!hwnd_ || !chart_) {
        return;
    }
    if (!IsWindow(hwnd_)) {
        Stop();
        return;
    }

    const double elapsed = TicksToMs(PerfNow() - startTick_);
    double pos = elapsed * speed_ - chart_->audioOffsetMs;

    if (pos < 0.0) {
        Apply(0.0);
        return;
    }

    if (pos >= duration_) {
        if (loop_) {
            startTick_ = PerfNow();
            Apply(0.0);
            return;
        }
        Apply(duration_);
        Stop();
        return;
    }

    Apply(pos);
}

void WindowPlayer::Apply(double positionMs) {
    const ChartSample s = SampleChart(*chart_, positionMs);
    if (!s.hasPosition && !s.hasSize && !s.hasX && !s.hasY) {
        return;
    }

    const bool hasSize = s.hasSize;
    int w = hasSize ? static_cast<int>(s.size.cx) : curW_;
    int h = hasSize ? static_cast<int>(s.size.cy) : curH_;
    if (w <= 0 || h <= 0) {
        RECT wr{};
        if (GetWindowRect(hwnd_, &wr)) {
            w = static_cast<int>(wr.right - wr.left);
            h = static_cast<int>(wr.bottom - wr.top);
        }
    }

    int x = 0;
    int y = 0;
    if (s.hasPosition || s.hasX || s.hasY) {
        // animateParameter may drive a single axis, so start from the current
        // centre and override only what the chart actually specified.
        double cx = 0.0;
        double cy = 0.0;
        RECT wr{};
        if (GetWindowRect(hwnd_, &wr)) {
            cx = (wr.left + wr.right) / 2.0;
            cy = (wr.top + wr.bottom) / 2.0;
        }
        if (s.hasPosition) {
            cx = s.center.x;
            cy = s.center.y;
        }
        if (s.hasX) {
            cx = s.x;
        }
        if (s.hasY) {
            cy = s.y;
        }
        x = static_cast<int>(std::lround(cx - w / 2.0));
        y = static_cast<int>(std::lround(cy - h / 2.0));
    } else {
        // Size-only moment: keep the current top-left corner.
        RECT wr{};
        if (GetWindowRect(hwnd_, &wr)) {
            x = wr.left;
            y = wr.top;
        }
    }

    // Skip redundant moves: during holds and before the first keyframe the
    // rect does not change, and every SetWindowPos costs a cross-thread wait.
    if (hasApplied_ && x == lastX_ && y == lastY_ && hasSize == lastSized_ &&
        (!hasSize || (w == lastW_ && h == lastH_))) {
        return;
    }

    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    if (!hasSize) {
        flags |= SWP_NOSIZE;
    }

    TraceFrame(positionMs, x, y, hasSize ? w : curW_, hasSize ? h : curH_, hasSize);

    SetWindowPos(hwnd_, nullptr, x, y, hasSize ? w : 0, hasSize ? h : 0, flags);

    hasApplied_ = true;
    lastX_ = x;
    lastY_ = y;
    lastW_ = w;
    lastH_ = h;
    lastSized_ = hasSize;

    if (hasSize) {
        curW_ = w;
        curH_ = h;
    }
}

} // namespace wmove
