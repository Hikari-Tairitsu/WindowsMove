#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <vector>

namespace wmove {

// A motion path recorded in screen coordinates.
//
// Raw mouse samples are collected first, then Build() turns them into a smooth
// Catmull-Rom curve that is arc-length parameterised, so that sampling by
// fraction 0..1 produces constant speed when played back linearly.
class MotionPath {
public:
    void Reset();

    // Waypoint editing (used by the click-to-place editor).
    void AddWaypoint(POINT p);
    void RemoveLastWaypoint();
    const std::vector<POINT>& Waypoints() const { return raw_; }

    // Raw sampled input (used by tests / future mouse-recording mode).
    void AddRaw(POINT p);
    void Build();

    bool Empty() const { return samples_.empty(); }
    size_t SampleCount() const { return samples_.size(); }

    const std::vector<POINT>& Raw() const { return raw_; }
    const std::vector<POINT>& Samples() const { return samples_; }

    double Length() const { return length_; }

    // Position at normalized arc-length fraction t in [0, 1].
    POINT AtFraction(double t) const;

private:
    std::vector<POINT>  raw_;
    std::vector<POINT>  samples_;
    std::vector<double> cumulative_;
    double              length_ = 0.0;
};

} // namespace wmove
