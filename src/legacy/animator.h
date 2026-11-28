#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include "path.h"

namespace wmove {

// Moves a window along a MotionPath frame by frame.
//
// The animator owns no timer: the host message loop is expected to call Tick()
// on a ~60 Hz WM_TIMER, which keeps the playback in sync with the UI thread.
class WindowAnimator {
public:
    void Start(HWND target, const MotionPath* path, double speedPxPerSec, bool linear = false);
    void Stop();

    bool Active() const { return hwnd_ != nullptr; }
    void Tick();

    double SpeedPxPerSec() const { return speed_; }
    void SetSpeedPxPerSec(double speed) { speed_ = speed; }

private:
    HWND              hwnd_ = nullptr;
    const MotionPath* path_ = nullptr;
    ULONGLONG         startTick_ = 0;
    double            durationMs_ = 0.0;
    double            speed_ = 700.0;
    int               winW_ = 0;
    int               winH_ = 0;
    bool              linear_ = false;
};

} // namespace wmove
