// Built-in parametric shapes. This file is deliberately the only place that
// knows their parameter names: deleting it removes the shapes from the language,
// and a new family can be added here (or in any other .cpp) without touching the
// compiler.

#include <cmath>
#include <vector>

#include "shapegen.h"
#include "shapepath.h"

namespace wmove {
namespace {

constexpr double kPi = 3.14159265358979323846;

platform::PathPoint OnCircle(double cx, double cy, double rx, double ry, double turns) {
    const double angle = turns * 2.0 * kPi;
    platform::PathPoint point;
    point.x = cx + rx * std::cos(angle);
    point.y = cy + ry * std::sin(angle);
    return point;
}

// `star` -- N spikes alternating between the full radius and `inner`.
//   type: star, points: 5, inner: 0.38, start: 0
bool BuildStar(const shapegen::Request& request, std::vector<platform::PathOp>& out,
               std::wstring& why) {
    int points = 5;
    if (!request.TakeCount(L"points", points, why) && !request.Get(L"points").empty()) {
        return false;
    }
    double inner = 0.38;
    if (!request.Get(L"inner").empty() && !request.TakeFraction(L"inner", inner, why)) {
        return false;
    }
    double start = 0.0;
    request.Take(L"start", start);

    std::vector<platform::PathPoint> ring;
    ring.reserve(static_cast<size_t>(points) * 2);
    for (int i = 0; i < points * 2; ++i) {
        const double radius = (i % 2 == 0) ? 0.5 : 0.5 * inner;
        ring.push_back(OnCircle(0.5, 0.5, radius, radius, start - 0.25 + static_cast<double>(i) / (points * 2.0)));
    }
    AppendPolygon(out, ring);
    return true;
}

// `ngon` -- a regular polygon, handy as a soft alternative to a circle.
//   type: ngon, sides: 6, rotate: 0
bool BuildNgon(const shapegen::Request& request, std::vector<platform::PathOp>& out,
               std::wstring& why) {
    int sides = 6;
    if (!request.TakeCount(L"sides", sides, why) && !request.Get(L"sides").empty()) {
        return false;
    }
    double rotate = 0.0;
    request.Take(L"rotate", rotate);

    std::vector<platform::PathPoint> ring;
    ring.reserve(static_cast<size_t>(sides));
    for (int i = 0; i < sides; ++i) {
        ring.push_back(OnCircle(0.5, 0.5, 0.5, 0.5, rotate - 0.25 + static_cast<double>(i) / sides));
    }
    AppendPolygon(out, ring);
    return true;
}

// `arrow` -- a right-pointing block arrow.
//   type: arrow, shaft: 0.45, head: 0.36
bool BuildArrow(const shapegen::Request& request, std::vector<platform::PathOp>& out,
                std::wstring& why) {
    double shaft = 0.45;
    if (!request.Get(L"shaft").empty() && !request.TakeFraction(L"shaft", shaft, why)) {
        return false;
    }
    double head = 0.36;
    if (!request.Get(L"head").empty() && !request.TakeFraction(L"head", head, why)) {
        return false;
    }
    if (shaft <= 0.0 || head <= 0.0 || head >= 1.0) {
        why = L"arrow 的 shaft 和 head 都要大于 0，head 还要小于 1";
        return false;
    }
    const double top = (1.0 - shaft) * 0.5;
    const double bottom = 1.0 - top;
    const double neck = 1.0 - head;

    std::vector<platform::PathPoint> ring;
    ring.push_back({0.0, top});
    ring.push_back({neck, top});
    ring.push_back({neck, 0.0});
    ring.push_back({1.0, 0.5});
    ring.push_back({neck, 1.0});
    ring.push_back({neck, bottom});
    ring.push_back({0.0, bottom});
    AppendPolygon(out, ring);
    return true;
}

// `cross` -- a plus sign, for markers and buttons.
bool BuildCross(const shapegen::Request& request, std::vector<platform::PathOp>& out,
                std::wstring& why) {
    double arm = 0.34;
    if (!request.Get(L"arm").empty() && !request.TakeFraction(L"arm", arm, why)) {
        return false;
    }
    const double low = (1.0 - arm) * 0.5;
    const double high = 1.0 - low;
    std::vector<platform::PathPoint> ring;
    ring.push_back({low, 0.0});
    ring.push_back({high, 0.0});
    ring.push_back({high, low});
    ring.push_back({1.0, low});
    ring.push_back({1.0, high});
    ring.push_back({high, high});
    ring.push_back({high, 1.0});
    ring.push_back({low, 1.0});
    ring.push_back({low, high});
    ring.push_back({0.0, high});
    ring.push_back({0.0, low});
    ring.push_back({low, low});
    AppendPolygon(out, ring);
    return true;
}

const shapegen::Registrar gStar(L"star", &BuildStar);
const shapegen::Registrar gNgon(L"ngon", &BuildNgon);
const shapegen::Registrar gArrow(L"arrow", &BuildArrow);
const shapegen::Registrar gCross(L"cross", &BuildCross);

} // namespace
} // namespace wmove