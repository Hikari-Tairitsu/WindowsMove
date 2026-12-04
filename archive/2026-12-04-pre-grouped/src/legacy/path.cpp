#include "path.h"

#include <algorithm>
#include <cmath>

namespace wmove {
namespace {

POINT Lerp(const POINT& a, const POINT& b, double t) {
    POINT p{};
    p.x = static_cast<LONG>(std::lround(a.x + (b.x - a.x) * t));
    p.y = static_cast<LONG>(std::lround(a.y + (b.y - a.y) * t));
    return p;
}

double Dist(const POINT& a, const POINT& b) {
    double dx = static_cast<double>(a.x - b.x);
    double dy = static_cast<double>(a.y - b.y);
    return std::sqrt(dx * dx + dy * dy);
}

// Catmull-Rom interpolation between p1 and p2, with p0/p3 as tangent helpers.
POINT CatmullRom(const POINT& p0, const POINT& p1, const POINT& p2, const POINT& p3, double t) {
    double t2 = t * t;
    double t3 = t2 * t;

    double x = 0.5 * ((2.0 * p1.x) +
                      (-p0.x + p2.x) * t +
                      (2.0 * p0.x - 5.0 * p1.x + 4.0 * p2.x - p3.x) * t2 +
                      (-p0.x + 3.0 * p1.x - 3.0 * p2.x + p3.x) * t3);
    double y = 0.5 * ((2.0 * p1.y) +
                      (-p0.y + p2.y) * t +
                      (2.0 * p0.y - 5.0 * p1.y + 4.0 * p2.y - p3.y) * t2 +
                      (-p0.y + 3.0 * p1.y - 3.0 * p2.y + p3.y) * t3);

    POINT p{};
    p.x = static_cast<LONG>(std::lround(x));
    p.y = static_cast<LONG>(std::lround(y));
    return p;
}

} // namespace

void MotionPath::Reset() {
    raw_.clear();
    samples_.clear();
    cumulative_.clear();
    length_ = 0.0;
}

void MotionPath::AddWaypoint(POINT p) {
    raw_.push_back(p);
}

void MotionPath::RemoveLastWaypoint() {
    if (!raw_.empty()) {
        raw_.pop_back();
    }
}

void MotionPath::AddRaw(POINT p) {
    if (!raw_.empty()) {
        const POINT& last = raw_.back();
        // Ignore micro-jitter so the curve stays clean.
        if (std::abs(p.x - last.x) < 3 && std::abs(p.y - last.y) < 3) {
            return;
        }
    }
    raw_.push_back(p);
}

void MotionPath::Build() {
    samples_.clear();
    cumulative_.clear();
    length_ = 0.0;

    if (raw_.size() < 2) {
        samples_ = raw_;
        cumulative_.assign(samples_.size(), 0.0);
        return;
    }

    // Duplicate the endpoints so the curve starts and ends exactly on the
    // recorded samples.
    std::vector<POINT> ctrl;
    ctrl.push_back(raw_.front());
    ctrl.insert(ctrl.end(), raw_.begin(), raw_.end());
    ctrl.push_back(raw_.back());

    for (size_t i = 1; i + 2 < ctrl.size(); ++i) {
        const POINT& p0 = ctrl[i - 1];
        const POINT& p1 = ctrl[i];
        const POINT& p2 = ctrl[i + 1];
        const POINT& p3 = ctrl[i + 2];

        double segLen = Dist(p1, p2);
        int steps = static_cast<int>(std::max(2.0, std::ceil(segLen / 4.0)));

        for (int s = 0; s < steps; ++s) {
            double t = static_cast<double>(s) / steps;
            samples_.push_back(CatmullRom(p0, p1, p2, p3, t));
        }
    }
    samples_.push_back(raw_.back());

    cumulative_.resize(samples_.size(), 0.0);
    for (size_t i = 1; i < samples_.size(); ++i) {
        cumulative_[i] = cumulative_[i - 1] + Dist(samples_[i - 1], samples_[i]);
    }
    length_ = cumulative_.empty() ? 0.0 : cumulative_.back();
}

POINT MotionPath::AtFraction(double t) const {
    if (samples_.empty()) {
        return POINT{};
    }
    if (samples_.size() == 1) {
        return samples_.front();
    }

    t = std::clamp(t, 0.0, 1.0);
    double target = t * length_;

    // Binary search for the segment containing the target arc length.
    size_t lo = 0;
    size_t hi = cumulative_.size() - 1;
    while (lo + 1 < hi) {
        size_t mid = (lo + hi) / 2;
        if (cumulative_[mid] <= target) {
            lo = mid;
        } else {
            hi = mid;
        }
    }

    double segLen = cumulative_[hi] - cumulative_[lo];
    double f = (segLen > 0.0) ? (target - cumulative_[lo]) / segLen : 0.0;
    return Lerp(samples_[lo], samples_[hi], f);
}

} // namespace wmove
