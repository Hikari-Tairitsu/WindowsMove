#include "animator.h"
#include "move_window.h"

#include <algorithm>
#include <cmath>

namespace wmove {
namespace {

// Cosine ease-in-out: starts and ends gently, like a keyframed motion.
double Ease(double t) {
    t = std::clamp(t, 0.0, 1.0);
    return 0.5 - 0.5 * std::cos(t * 3.14159265358979323846);
}

} // namespace

void WindowAnimator::Start(HWND target, const MotionPath* path, double speedPxPerSec, bool linear) {
    if (!target || !path || path->Empty() || path->Length() <= 0.0) {
        return;
    }

    RestoreIfMaximized(target);

    RECT wr{};
    if (!GetWindowRect(target, &wr)) {
        return;
    }

    hwnd_ = target;
    path_ = path;
    speed_ = (speedPxPerSec > 1.0) ? speedPxPerSec : 700.0;
    linear_ = linear;
    durationMs_ = path->Length() / speed_ * 1000.0;
    if (durationMs_ < 200.0) {
        durationMs_ = 200.0;
    }
    startTick_ = GetTickCount64();
    winW_ = wr.right - wr.left;
    winH_ = wr.bottom - wr.top;

    Tick();
}

void WindowAnimator::Stop() {
    hwnd_ = nullptr;
    path_ = nullptr;
}

void WindowAnimator::Tick() {
    if (!hwnd_ || !path_) {
        return;
    }
    if (!IsWindow(hwnd_)) {
        Stop();
        return;
    }

    ULONGLONG elapsed = GetTickCount64() - startTick_;
    double t = (durationMs_ > 0.0) ? static_cast<double>(elapsed) / durationMs_ : 1.0;
    if (t >= 1.0) {
        t = 1.0;
    }

    POINT p = path_->AtFraction(linear_ ? t : Ease(t));
    int x = p.x - winW_ / 2;
    int y = p.y - winH_ / 2;

    SetWindowPos(hwnd_, nullptr, x, y, 0, 0,
                 SWP_NOSIZE | SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);

    if (t >= 1.0) {
        Stop();
    }
}

} // namespace wmove
