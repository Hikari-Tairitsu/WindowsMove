#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include "chart.h"

namespace wmove {

// Plays a chart on a window: every frame is reached at its exact time, the
// window centre follows the interpolated curve in between.
//
// The player owns no timer: the host loop calls Tick() once per displayed
// frame (right after DwmFlush), and position comes from a QPC clock.
class WindowPlayer {
public:
    bool Start(HWND target, const Chart* chart, double speedScale = 1.0);
    void Stop();

    bool Active() const { return hwnd_ != nullptr; }
    void Tick();

    double PositionMs() const;
    double DurationMs() const { return duration_; }
    double SpeedScale() const { return speed_; }
    void SetSpeedScale(double scale);

    bool Looping() const { return loop_; }

private:
    void   Apply(double positionMs);
    double RealPositionMs() const;

    HWND         hwnd_ = nullptr;
    const Chart* chart_ = nullptr;
    ULONGLONG    startTick_ = 0;
    double       speed_ = 1.0;
    double       duration_ = 0.0;
    bool         loop_ = false;
    int          curW_ = 0;
    int          curH_ = 0;
    bool         hasApplied_ = false;
    int          lastX_ = 0;
    int          lastY_ = 0;
    int          lastW_ = 0;
    int          lastH_ = 0;
    bool         lastSized_ = false;
};

} // namespace wmove
