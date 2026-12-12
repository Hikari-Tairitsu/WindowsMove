#include "shapemorph.h"

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <cwctype>
#include <map>
#include <utility>

#include "shapepath.h"

namespace wmove::shapemorph {
namespace {

// ---------------------------------------------------------------------------
// Shared: outlines become polygons.
//
// Everything below works on closed polygons in box space. Bezier commands are
// flattened first, so `path:` curves and the straight polygons the generators
// produce end up in the same form.
// ---------------------------------------------------------------------------

struct Pt {
    double x = 0.0;
    double y = 0.0;
};

constexpr double kFlatTol = 0.0015;    // bezier flatness, box fractions
constexpr int    kResample = 96;       // points per subpath when aligning
constexpr int    kLoopPoints = 48;     // points per traced loop in field mode
constexpr int    kGrid = 128;           // field resolution
constexpr double kGridPad = 0.04;      // field margin around the box
constexpr double kCornerCos = 0.9063;  // cos(25 deg): a turn sharper than this is a corner

// Defined with the field tracer, needed here to line both sides up at the same
// place before their corners are compared.
double RayStart(const std::vector<Pt>& c);

void PushUnique(std::vector<Pt>& list, Pt p) {
    if (!list.empty()) {
        const Pt& back = list.back();
        if (std::fabs(back.x - p.x) < 1e-12 && std::fabs(back.y - p.y) < 1e-12) {
            return;
        }
    }
    list.push_back(p);
}

double Dist(Pt a, Pt b) {
    return std::hypot(a.x - b.x, a.y - b.y);
}

double LineDeviation(Pt p0, Pt p1, Pt q) {
    const double dx = p1.x - p0.x;
    const double dy = p1.y - p0.y;
    const double len2 = dx * dx + dy * dy;
    if (len2 <= 1e-18) {
        return Dist(p0, q);
    }
    return std::fabs((q.x - p0.x) * dy - (q.y - p0.y) * dx) / std::sqrt(len2);
}

Pt Mid(Pt a, Pt b) {
    return Pt{0.5 * (a.x + b.x), 0.5 * (a.y + b.y)};
}

void FlattenQuad(Pt p0, Pt control, Pt p1, int depth, std::vector<Pt>& out) {
    if (depth >= 14 || LineDeviation(p0, p1, control) <= kFlatTol) {
        PushUnique(out, p1);
        return;
    }
    const Pt a = Mid(p0, control);
    const Pt b = Mid(control, p1);
    const Pt m = Mid(a, b);
    FlattenQuad(p0, a, m, depth + 1, out);
    FlattenQuad(m, b, p1, depth + 1, out);
}

void FlattenCubic(Pt p0, Pt c0, Pt c1, Pt p1, int depth, std::vector<Pt>& out) {
    const double dev = std::max(LineDeviation(p0, p1, c0), LineDeviation(p0, p1, c1));
    if (depth >= 14 || dev <= kFlatTol) {
        PushUnique(out, p1);
        return;
    }
    const Pt a = Mid(p0, c0);
    const Pt b = Mid(c0, c1);
    const Pt c = Mid(c1, p1);
    const Pt d = Mid(a, b);
    const Pt e = Mid(b, c);
    const Pt m = Mid(d, e);
    FlattenCubic(p0, a, d, m, depth + 1, out);
    FlattenCubic(m, e, c, p1, depth + 1, out);
}

// Flattens every subpath of `ops` into its own closed polygon. A subpath with
// fewer than three distinct points is dropped: it has no area to blend.
bool Flatten(const std::vector<platform::PathOp>& ops, std::vector<std::vector<Pt>>& out,
             std::wstring& why) {
    out.clear();
    std::vector<Pt> current;
    Pt here{};
    Pt start{};
    bool open = false;

    const auto flush = [&out, &current]() {
        if (current.size() >= 3) {
            out.push_back(current);
        }
        current.clear();
    };

    for (const platform::PathOp& op : ops) {
        switch (op.cmd) {
        case platform::PathCmd::Move:
            flush();
            here = Pt{op.p[0].x, op.p[0].y};
            start = here;
            PushUnique(current, here);
            open = true;
            break;
        case platform::PathCmd::Line:
            if (!open) {
                why = L"轮廓里有一条不属于任何子路径的直线";
                return false;
            }
            here = Pt{op.p[0].x, op.p[0].y};
            PushUnique(current, here);
            break;
        case platform::PathCmd::Quad:
            if (!open) {
                why = L"轮廓里有一段不属于任何子路径的曲线";
                return false;
            }
            FlattenQuad(here, Pt{op.p[0].x, op.p[0].y}, Pt{op.p[1].x, op.p[1].y}, 0, current);
            here = Pt{op.p[1].x, op.p[1].y};
            break;
        case platform::PathCmd::Cubic:
            if (!open) {
                why = L"轮廓里有一段不属于任何子路径的曲线";
                return false;
            }
            FlattenCubic(here, Pt{op.p[0].x, op.p[0].y}, Pt{op.p[1].x, op.p[1].y},
                         Pt{op.p[2].x, op.p[2].y}, 0, current);
            here = Pt{op.p[2].x, op.p[2].y};
            break;
        case platform::PathCmd::Close:
            open = false;
            here = start;
            break;
        }
    }
    flush();
    if (out.empty()) {
        why = L"轮廓里没有一个能围出面积的图形";
        return false;
    }
    return true;
}

double SignedArea(const std::vector<Pt>& c) {
    double sum = 0.0;
    for (size_t i = 0; i < c.size(); ++i) {
        const Pt& a = c[i];
        const Pt& b = c[(i + 1) % c.size()];
        sum += a.x * b.y - b.x * a.y;
    }
    return 0.5 * sum;
}

// Arc length of every vertex, plus the closing edge: size is c.size() + 1 and
// the last entry is the perimeter.
std::vector<double> Cumulate(const std::vector<Pt>& c) {
    std::vector<double> cum(c.size() + 1, 0.0);
    for (size_t i = 0; i < c.size(); ++i) {
        cum[i + 1] = cum[i] + Dist(c[i], c[(i + 1) % c.size()]);
    }
    return cum;
}

Pt PointAt(const std::vector<Pt>& c, const std::vector<double>& cum, double s) {
    const double total = cum.back();
    if (total <= 0.0) {
        return c.front();
    }
    s = std::fmod(s, total);
    if (s < 0.0) {
        s += total;
    }
    const auto it = std::upper_bound(cum.begin(), cum.end(), s);
    size_t i = static_cast<size_t>(std::max<ptrdiff_t>(0, (it - cum.begin()) - 1));
    if (i >= c.size()) {
        i = c.size() - 1;
    }
    const double segLen = cum[i + 1] - cum[i];
    if (segLen <= 1e-15) {
        return c[i];
    }
    const double f = (s - cum[i]) / segLen;
    const Pt& a = c[i];
    const Pt& b = c[(i + 1) % c.size()];
    return Pt{a.x + (b.x - a.x) * f, a.y + (b.y - a.y) * f};
}

// Resamples a closed polygon to exactly `count` points, spread evenly by arc
// length but pinned to the corners: the sharp turns of a star are the points
// that must survive, or the spikes get rounded off while morphing.
bool Resample(const std::vector<Pt>& c, int count, std::vector<Pt>& out) {
    out.clear();
    if (c.size() < 3 || count < 8) {
        return false;
    }
    const std::vector<double> cum = Cumulate(c);
    const double total = cum.back();
    if (total <= 1e-9) {
        return false;
    }

    std::vector<double> corners;
    for (size_t i = 0; i < c.size(); ++i) {
        const Pt& prev = c[(i + c.size() - 1) % c.size()];
        const Pt& next = c[(i + 1) % c.size()];
        const Pt& self = c[i];
        const double ax = self.x - prev.x;
        const double ay = self.y - prev.y;
        const double bx = next.x - self.x;
        const double by = next.y - self.y;
        const double la = std::hypot(ax, ay);
        const double lb = std::hypot(bx, by);
        if (la <= 1e-12 || lb <= 1e-12) {
            continue;
        }
        const double cosine = (ax * bx + ay * by) / (la * lb);
        if (cosine < kCornerCos) {
            corners.push_back(cum[i]);
        }
    }
    if (corners.empty()) {
        corners.push_back(0.0);
    }
    if (static_cast<int>(corners.size()) >= count) {
        corners.assign(1, 0.0);   // too many corners: fall back to even spacing
    }

    const size_t m = corners.size();
    std::vector<double> gaps(m, 0.0);
    for (size_t i = 0; i < m; ++i) {
        const double next = (i + 1 < m) ? corners[i + 1] : corners[0] + total;
        gaps[i] = std::max(next - corners[i], total / (static_cast<double>(count) * 8.0));
    }
    std::vector<int> share(m, 1);
    int sum = static_cast<int>(m);
    for (size_t i = 0; i < m; ++i) {
        share[i] = std::max(1, static_cast<int>(std::lround(count * gaps[i] / total)));
        sum += share[i] - 1;
    }
    int guard = 0;
    while (sum < count && guard++ < 10000) {
        size_t best = 0;
        for (size_t i = 1; i < m; ++i) {
            if (gaps[i] / share[i] > gaps[best] / share[best]) {
                best = i;
            }
        }
        ++share[best];
        ++sum;
    }
    guard = 0;
    while (sum > count && guard++ < 10000) {
        size_t best = m;
        for (size_t i = 0; i < m; ++i) {
            if (share[i] > 1 && (best == m || gaps[i] / share[i] > gaps[best] / share[best])) {
                best = i;
            }
        }
        if (best == m) {
            break;
        }
        --share[best];
        --sum;
    }

    out.reserve(static_cast<size_t>(count));
    for (size_t i = 0; i < m; ++i) {
        for (int k = 0; k < share[i]; ++k) {
            const double s = corners[i] + gaps[i] * k / static_cast<double>(share[i]);
            PushUnique(out, PointAt(c, cum, s));
        }
    }
    if (static_cast<int>(out.size()) != count) {
        // Duplicate suppression ate a point: redo it the plain even way.
        out.clear();
        for (int i = 0; i < count; ++i) {
            out.push_back(PointAt(c, cum, total * i / static_cast<double>(count)));
        }
    }
    return true;
}

// ---------------------------------------------------------------------------
// Align: correspondence by matching corners, then sliding vertices along it.
//
// Both outlines are walked from the same place -- where the +x ray from the area
// centroid leaves the shape -- and their corners are matched monotonically: a
// corner either pairs with a corner on the other side, or is skipped and lands
// on the other side's edge. Skipping is the point. A cross has twelve corners, a
// block arrow seven; a rigid "shift one point list against the other" can only
// rotate them against each other and leaves the cross's two upright arms folding
// sideways through the body. Matching, skipping and then spreading points along
// the edges in between lets the arms collapse into the arrow's outline instead.
// ---------------------------------------------------------------------------

struct Loop {
    std::vector<Pt>     pts;
    std::vector<double> cum;     // pts.size() + 1; back() is the perimeter
    std::vector<double> corner;  // arc position of each corner, u in [0, 1)
};

double Frac(double v) {
    v -= std::floor(v);
    return v < 0.0 ? v + 1.0 : v;
}

// Rotates a polygon so that vertex 0 is the first one at or after the ray exit,
// then records perimeter and corner positions. Two shapes lined up this way have
// comparable arc positions; without it a star's first vertex and a heptagon's are
// unrelated points and "0.2 of the way round" means two different things.
bool MakeLoop(std::vector<Pt> poly, Loop& out) {
    if (poly.size() < 3) {
        return false;
    }
    const double s0 = RayStart(poly);
    const std::vector<double> cum = Cumulate(poly);
    size_t cut = 0;
    if (s0 > 0.0) {
        while (cut < poly.size() && cum[cut] < s0) {
            ++cut;
        }
        cut %= poly.size();
    }
    out.pts.assign(poly.begin() + static_cast<ptrdiff_t>(cut), poly.end());
    out.pts.insert(out.pts.end(), poly.begin(), poly.begin() + static_cast<ptrdiff_t>(cut));
    out.cum = Cumulate(out.pts);
    const double perim = out.cum.back();
    if (perim <= 1e-9) {
        return false;
    }
    out.corner.clear();
    const size_t n = out.pts.size();
    for (size_t i = 0; i < n; ++i) {
        const Pt& prev = out.pts[(i + n - 1) % n];
        const Pt& self = out.pts[i];
        const Pt& next = out.pts[(i + 1) % n];
        const double ax = self.x - prev.x;
        const double ay = self.y - prev.y;
        const double bx = next.x - self.x;
        const double by = next.y - self.y;
        const double la = std::hypot(ax, ay);
        const double lb = std::hypot(bx, by);
        if (la <= 1e-12 || lb <= 1e-12) {
            continue;
        }
        if ((ax * bx + ay * by) / (la * lb) < kCornerCos) {
            out.corner.push_back(out.cum[i] / perim);
        }
    }
    return true;
}

// Piecewise linear over a knot list sorted by its first member.
double EvalKnots(const std::vector<std::pair<double, double>>& knots, double key) {
    if (knots.empty()) {
        return key;
    }
    if (key <= knots.front().first) {
        return knots.front().second;
    }
    for (size_t i = 1; i < knots.size(); ++i) {
        if (key <= knots[i].first) {
            const double span = knots[i].first - knots[i - 1].first;
            if (span <= 1e-12) {
                return knots[i].second;
            }
            const double f = (key - knots[i - 1].first) / span;
            return knots[i - 1].second + (knots[i].second - knots[i - 1].second) * f;
        }
    }
    return knots.back().second;
}

// One skip costs about as much as putting two corners 1.5% of the perimeter
// apart on top of each other, so the matcher skips when the outline says the
// corners are unrelated.
constexpr double kSkipCost = 0.015;
// How much the two corners' distance in the box counts next to their distance
// along the outline. Arc position alone keeps the walk monotone; the box term is
// what stops a corner at the bottom of a cross pairing with the head tip of an
// arrow just because both happen to sit at the same fraction of the way round.
constexpr double kCornerDistance = 0.6;

// Monotone matching of two ascending corner lists that both start at 0 and end
// at 1. Returns the paired indices.
std::vector<std::pair<int, int>> MatchCorners(const std::vector<double>& au,
                                              const std::vector<double>& bv,
                                              const std::vector<Pt>& ca,
                                              const std::vector<Pt>& cb) {
    const int na = static_cast<int>(au.size());
    const int nb = static_cast<int>(bv.size());
    const double kFar = 1e29;
    std::vector<double> dp(static_cast<size_t>(na) * static_cast<size_t>(nb), kFar);
    std::vector<uint8_t> back(dp.size(), 0);   // 0 = pair, 1 = skip A, 2 = skip B

    const auto at = [nb](int i, int j) { return static_cast<size_t>(i) * static_cast<size_t>(nb) +
                                               static_cast<size_t>(j); };
    dp[0] = 0.0;
    for (int i = 0; i < na; ++i) {
        for (int j = 0; j < nb; ++j) {
            const double cur = dp[at(i, j)];
            if (cur >= kFar) {
                continue;
            }
            if (i + 1 < na && j + 1 < nb) {
                const double du = std::fabs(au[static_cast<size_t>(i) + 1] -
                                            bv[static_cast<size_t>(j) + 1]);
                const double apart = Dist(ca[static_cast<size_t>(i) + 1],
                                          cb[static_cast<size_t>(j) + 1]);
                const double cost = cur + du + kCornerDistance * apart;
                if (cost < dp[at(i + 1, j + 1)]) {
                    dp[at(i + 1, j + 1)] = cost;
                    back[at(i + 1, j + 1)] = 0;
                }
            }
            if (i + 1 < na && cur + kSkipCost < dp[at(i + 1, j)]) {
                dp[at(i + 1, j)] = cur + kSkipCost;
                back[at(i + 1, j)] = 1;
            }
            if (j + 1 < nb && cur + kSkipCost < dp[at(i, j + 1)]) {
                dp[at(i, j + 1)] = cur + kSkipCost;
                back[at(i, j + 1)] = 2;
            }
        }
    }

    std::vector<std::pair<int, int>> pairs;
    int i = na - 1;
    int j = nb - 1;
    while (i > 0 || j > 0) {
        const uint8_t step = back[at(i, j)];
        if (i > 0 && j > 0 && step == 0) {
            pairs.push_back({i, j});
            --i;
            --j;
        } else if (i > 0 && (j == 0 || step == 1)) {
            --i;
        } else if (j > 0) {
            --j;
        } else {
            --i;
        }
    }
    std::reverse(pairs.begin(), pairs.end());
    if (pairs.empty() || pairs.front().first != 0 || pairs.front().second != 0) {
        pairs.insert(pairs.begin(), {0, 0});
    }
    if (pairs.back().first != na - 1 || pairs.back().second != nb - 1) {
        pairs.push_back({na - 1, nb - 1});
    }
    return pairs;
}

// Walks both loops with the same parameter and returns the paired points. Every
// corner of either side is a knot, so a corner that was skipped still maps to a
// well defined spot on the other side's edge; between knots the parameter runs
// evenly with arc length.
bool Correspond(const Loop& a, const Loop& b, std::vector<Pt>& pa, std::vector<Pt>& pb) {
    if (a.corner.size() < 2 || b.corner.size() < 2) {
        // Nothing to match on one side (a circle, a smooth blob): fall back to
        // evenly spaced points from the shared start, which is what the arc
        // length parameter already gives.
        return Resample(a.pts, kResample, pa) && Resample(b.pts, kResample, pb);
    }
    const size_t na = a.corner.size();
    const size_t nb = b.corner.size();

    // Anchor: the corner pair that already sits closest on the circle. Both
    // lists are unwrapped from it, so the matcher only has to deal with 0..1.
    size_t ai = 0;
    size_t bj = 0;
    double best = 2.0;
    for (size_t i = 0; i < na; ++i) {
        for (size_t j = 0; j < nb; ++j) {
            double gap = std::fabs(a.corner[i] - b.corner[j]);
            gap = std::min(gap, 1.0 - gap);
            if (gap < best) {
                best = gap;
                ai = i;
                bj = j;
            }
        }
    }
    std::vector<double> au(na + 1, 1.0);
    std::vector<double> bv(nb + 1, 1.0);
    for (size_t i = 0; i < na; ++i) {
        au[i] = Frac(a.corner[(ai + i) % na] - a.corner[ai]);
    }
    for (size_t j = 0; j < nb; ++j) {
        bv[j] = Frac(b.corner[(bj + j) % nb] - b.corner[bj]);
    }
    au[0] = 0.0;
    bv[0] = 0.0;

    const double perimA = a.cum.back();
    const double perimB = b.cum.back();
    std::vector<Pt> ca(na + 1);
    std::vector<Pt> cb(nb + 1);
    for (size_t i = 0; i <= na; ++i) {
        const size_t k = (i < na) ? (ai + i) % na : ai;
        ca[i] = PointAt(a.pts, a.cum, a.corner[k] * perimA);
    }
    for (size_t j = 0; j <= nb; ++j) {
        const size_t k = (j < nb) ? (bj + j) % nb : bj;
        cb[j] = PointAt(b.pts, b.cum, b.corner[k] * perimB);
    }

    const std::vector<std::pair<int, int>> pairs = MatchCorners(au, bv, ca, cb);
    std::vector<bool> hitA(na + 1, false);
    std::vector<bool> hitB(nb + 1, false);
    std::vector<std::pair<double, double>> base;
    base.reserve(pairs.size());
    for (const std::pair<int, int>& p : pairs) {
        hitA[static_cast<size_t>(p.first)] = true;
        hitB[static_cast<size_t>(p.second)] = true;
        base.push_back({au[static_cast<size_t>(p.first)], bv[static_cast<size_t>(p.second)]});
    }
    std::vector<std::pair<double, double>> flipped;
    flipped.reserve(base.size());
    for (const std::pair<double, double>& k : base) {
        flipped.push_back({k.second, k.first});
    }
    std::sort(flipped.begin(), flipped.end());

    std::vector<std::pair<double, double>> knots = base;
    for (size_t i = 0; i < na; ++i) {
        if (!hitA[i]) {
            knots.push_back({au[i], EvalKnots(base, au[i])});
        }
    }
    for (size_t j = 0; j < nb; ++j) {
        if (!hitB[j]) {
            knots.push_back({EvalKnots(flipped, bv[j]), bv[j]});
        }
    }
    std::sort(knots.begin(), knots.end());
    knots.erase(std::unique(knots.begin(), knots.end(),
                            [](const std::pair<double, double>& x,
                               const std::pair<double, double>& y) {
                                return std::fabs(x.first - y.first) <= 1e-9;
                            }),
                knots.end());

    // Sample: every knot, plus enough points between them that the whole loop
    // lands near kResample points.
    const double step = 1.0 / static_cast<double>(kResample);
    std::vector<double> us;
    us.reserve(static_cast<size_t>(kResample) * 2);
    us.push_back(0.0);
    for (size_t k = 1; k < knots.size(); ++k) {
        const double u0 = knots[k - 1].first;
        const double u1 = knots[k].first;
        int n = static_cast<int>(std::ceil((u1 - u0) / step));
        if (n < 1) {
            n = 1;
        }
        for (int s = 1; s < n; ++s) {
            us.push_back(u0 + (u1 - u0) * static_cast<double>(s) / static_cast<double>(n));
        }
        us.push_back(u1);
    }
    us.pop_back();   // 1.0 is the same point as 0.0

    const double perimA2 = a.cum.back();
    const double perimB2 = b.cum.back();
    pa.clear();
    pb.clear();
    pa.reserve(us.size());
    pb.reserve(us.size());
    for (const double u : us) {
        const double v = EvalKnots(knots, u);
        pa.push_back(PointAt(a.pts, a.cum, Frac(u + a.corner[ai]) * perimA2));
        pb.push_back(PointAt(b.pts, b.cum, Frac(v + b.corner[bj]) * perimB2));
    }
    return pa.size() >= 3;
}

void EmitPolygon(std::vector<platform::PathOp>& out, const std::vector<Pt>& pts) {
    std::vector<platform::PathPoint> points;
    points.reserve(pts.size());
    for (const Pt& p : pts) {
        points.push_back(platform::PathPoint{p.x, p.y});
    }
    AppendPolygon(out, points);
}

// ---------------------------------------------------------------------------
// Align: correspondence + vertex slide.
// ---------------------------------------------------------------------------

bool BuildAlign(const std::vector<platform::PathOp>& from,
                const std::vector<platform::PathOp>& to, double t,
                std::vector<platform::PathOp>& out, std::wstring& why) {
    std::vector<std::vector<Pt>> a;
    std::vector<std::vector<Pt>> b;
    if (!Flatten(from, a, why) || !Flatten(to, b, why)) {
        return false;
    }
    if (a.size() != b.size()) {
        why = L"两边的子路径数不一样（" + std::to_wstring(a.size()) + L" 对 " +
              std::to_wstring(b.size()) + L"）";
        return false;
    }

    // Pair by area rank: the outer contour first, then the holes in the same
    // order on both sides. That is what "the same picture, drawn differently"
    // usually means.
    const auto rank = [](const std::vector<std::vector<Pt>>& list) {
        std::vector<size_t> order(list.size());
        for (size_t i = 0; i < order.size(); ++i) {
            order[i] = i;
        }
        std::sort(order.begin(), order.end(), [&list](size_t x, size_t y) {
            return std::fabs(SignedArea(list[x])) > std::fabs(SignedArea(list[y]));
        });
        return order;
    };
    const std::vector<size_t> orderA = rank(a);
    const std::vector<size_t> orderB = rank(b);

    std::vector<platform::PathOp> built;
    for (size_t i = 0; i < orderA.size(); ++i) {
        std::vector<Pt> polyA = a[orderA[i]];
        std::vector<Pt> polyB = b[orderB[i]];
        if ((SignedArea(polyA) < 0.0) != (SignedArea(polyB) < 0.0)) {
            std::reverse(polyB.begin(), polyB.end());
        }
        Loop la;
        Loop lb;
        if (!MakeLoop(std::move(polyA), la) || !MakeLoop(std::move(polyB), lb)) {
            why = L"有一条子路径围不出面积，没法插值";
            return false;
        }
        std::vector<Pt> pa;
        std::vector<Pt> pb;
        if (!Correspond(la, lb, pa, pb) || pa.size() != pb.size()) {
            why = L"两条子路径之间配不出对应点";
            return false;
        }
        std::vector<Pt> mixed(pa.size());
        for (size_t j = 0; j < pa.size(); ++j) {
            mixed[j] = Pt{pa[j].x + (pb[j].x - pa[j].x) * t,
                          pa[j].y + (pb[j].y - pa[j].y) * t};
        }
        EmitPolygon(built, mixed);
    }
    if (built.empty()) {
        why = L"插值之后没有轮廓";
        return false;
    }
    out = std::move(built);
    return true;
}

// ---------------------------------------------------------------------------
// Field: signed distance blend + marching squares.
//
// No correspondence is needed, so the two shapes may be anything at all: a ring
// grows a hole, a letter splits in two. The traced contour is then smoothed and
// resampled to a fixed number of points, so consecutive frames keep the same
// command count and can be interpolated instead of cut.
// ---------------------------------------------------------------------------

struct Grid {
    int    n = 0;
    double x0 = 0.0;
    double y0 = 0.0;
    double cell = 0.0;
    std::vector<double> sd;   // n*n, negative inside
};

// Even-odd fill of every subpath at once, which is the fill rule the painter
// uses, so a second subpath punches a hole exactly as it does on screen.
double PointSegDist(Pt p, Pt a, Pt b) {
    const double dx = b.x - a.x;
    const double dy = b.y - a.y;
    const double len2 = dx * dx + dy * dy;
    if (len2 <= 1e-18) {
        return Dist(p, a);
    }
    const double f = std::clamp(((p.x - a.x) * dx + (p.y - a.y) * dy) / len2, 0.0, 1.0);
    return std::hypot(p.x - (a.x + dx * f), p.y - (a.y + dy * f));
}

// Signed distance to the polygons, evaluated exactly at every grid node.
//
// An earlier version rasterised the shape and ran a distance transform over the
// pixels. That is fast but the field it produces is piecewise constant, so the
// contour sits on a staircase that shifts by a whole cell when the blend moves a
// fraction of a cell -- neighbouring frames then disagree by up to one cell and
// nothing downstream can interpolate them. Distances to the actual edges are
// smooth in the blend, which is what the whole method needs.
void PolySdf(const std::vector<std::vector<Pt>>& contours, int n, double x0, double y0,
             double cell, std::vector<double>& out) {
    out.assign(static_cast<size_t>(n) * static_cast<size_t>(n), 0.0);
    for (int j = 0; j < n; ++j) {
        const double y = y0 + static_cast<double>(j) * cell;
        for (int i = 0; i < n; ++i) {
            const double x = x0 + static_cast<double>(i) * cell;
            const Pt p{x, y};
            double best = 1e30;
            int crossings = 0;
            for (const std::vector<Pt>& contour : contours) {
                for (size_t k = 0; k < contour.size(); ++k) {
                    const Pt& a = contour[k];
                    const Pt& b = contour[(k + 1) % contour.size()];
                    best = std::min(best, PointSegDist(p, a, b));
                    if ((a.y > y) != (b.y > y)) {
                        const double xi = a.x + (b.x - a.x) * (y - a.y) / (b.y - a.y);
                        if (xi > x) {
                            ++crossings;
                        }
                    }
                }
            }
            out[static_cast<size_t>(j) * static_cast<size_t>(n) + static_cast<size_t>(i)] =
                (crossings & 1) != 0 ? -best : best;
        }
    }
}

// One Chaikin step on a closed polygon: each corner is replaced by two points
// at 1/4 and 3/4 of its edges. Two steps take the marching-squares staircase
// out without rounding a real corner away.
void Chaikin(const std::vector<Pt>& pts, std::vector<Pt>& out) {
    out.clear();
    if (pts.size() < 3) {
        out = pts;
        return;
    }
    for (size_t i = 0; i < pts.size(); ++i) {
        const Pt& a = pts[i];
        const Pt& b = pts[(i + 1) % pts.size()];
        out.push_back(Pt{a.x * 0.75 + b.x * 0.25, a.y * 0.75 + b.y * 0.25});
        out.push_back(Pt{a.x * 0.25 + b.x * 0.75, a.y * 0.25 + b.y * 0.75});
    }
}

// Arc length at which the +x ray from the area centroid leaves the polygon, or
// -1 when the centroid is degenerate. This is the point every traced loop starts
// from. A "rightmost vertex" would do for one frame but not for a sequence: the
// vertex it picks hops from corner to corner, and two neighbours that start at
// different corners cannot be interpolated -- they would swing through each
// other. The ray exit point moves continuously, so the samples line up.
double RayStart(const std::vector<Pt>& c) {
    if (c.size() < 3) {
        return -1.0;
    }
    double area = 0.0;
    double cx = 0.0;
    double cy = 0.0;
    for (size_t i = 0; i < c.size(); ++i) {
        const Pt& p = c[i];
        const Pt& q = c[(i + 1) % c.size()];
        const double cross = p.x * q.y - q.x * p.y;
        area += cross;
        cx += (p.x + q.x) * cross;
        cy += (p.y + q.y) * cross;
    }
    if (std::fabs(area) < 1e-12) {
        return -1.0;
    }
    area *= 0.5;
    cx /= 6.0 * area;
    cy /= 6.0 * area;

    const std::vector<double> cum = Cumulate(c);
    double bestX = -1e30;
    double bestS = -1.0;
    for (size_t i = 0; i < c.size(); ++i) {
        const Pt& p = c[i];
        const Pt& q = c[(i + 1) % c.size()];
        if ((p.y <= cy) == (q.y <= cy)) {
            continue;
        }
        const double f = (cy - p.y) / (q.y - p.y);
        const double x = p.x + (q.x - p.x) * f;
        if (x > bestX) {
            bestX = x;
            bestS = cum[i] + (cum[i + 1] - cum[i]) * f;
        }
    }
    return bestS;
}

bool ResampleFrom(const std::vector<Pt>& c, double startS, int count,
                  std::vector<Pt>& out) {
    out.clear();
    if (c.size() < 3 || count < 8) {
        return false;
    }
    // A repeated vertex would make two samples identical and skew the spacing;
    // drop them first so the arc length means what it says.
    std::vector<Pt> clean;
    clean.reserve(c.size());
    for (const Pt& p : c) {
        if (clean.empty() || Dist(clean.back(), p) > 1e-12) {
            clean.push_back(p);
        }
    }
    while (clean.size() > 1 && Dist(clean.front(), clean.back()) <= 1e-12) {
        clean.pop_back();
    }
    if (clean.size() < 3) {
        return false;
    }

    const std::vector<double> cum = Cumulate(clean);
    const double total = cum.back();
    if (total <= 1e-9) {
        return false;
    }
    if (startS < 0.0) {
        startS = 0.0;
    }
    out.reserve(static_cast<size_t>(count));
    for (int k = 0; k < count; ++k) {
        const double s = startS + total * k / static_cast<double>(count);
        PushUnique(out, PointAt(clean, cum, s));
    }
    return static_cast<int>(out.size()) == count;
}

struct Segment {
    Pt a{};
    Pt b{};
};

bool TraceLoops(const Grid& grid, std::vector<std::vector<Pt>>& loops) {
    const int n = grid.n;
    const double cell = grid.cell;
    std::vector<Segment> segments;
    const auto at = [&grid](int i) {
        return grid.x0 + static_cast<double>(i) * grid.cell;
    };
    const auto sd = [&grid, n](int i, int j) {
        return grid.sd[static_cast<size_t>(j) * static_cast<size_t>(n) + static_cast<size_t>(i)];
    };
    const auto cross = [](Pt p, Pt q, double vp, double vq) {
        const double f = vp / (vp - vq);
        return Pt{p.x + (q.x - p.x) * f, p.y + (q.y - p.y) * f};
    };

    for (int j = 0; j < n - 1; ++j) {
        for (int i = 0; i < n - 1; ++i) {
            const double v[4] = {sd(i, j), sd(i + 1, j), sd(i + 1, j + 1), sd(i, j + 1)};
            const Pt p[4] = {Pt{at(i), grid.y0 + static_cast<double>(j) * cell},
                             Pt{at(i + 1), grid.y0 + static_cast<double>(j) * cell},
                             Pt{at(i + 1), grid.y0 + static_cast<double>(j + 1) * cell},
                             Pt{at(i), grid.y0 + static_cast<double>(j + 1) * cell}};
            Pt hits[4];
            int count = 0;
            for (int e = 0; e < 4; ++e) {
                const int f = (e + 1) % 4;
                if ((v[e] < 0.0) == (v[f] < 0.0)) {
                    continue;
                }
                if (count < 4) {
                    hits[count] = cross(p[e], p[f], v[e], v[f]);
                }
                ++count;
            }
            if (count == 2) {
                segments.push_back(Segment{hits[0], hits[1]});
            } else if (count == 4) {
                const double center = 0.25 * (v[0] + v[1] + v[2] + v[3]);
                if (center < 0.0) {
                    segments.push_back(Segment{hits[0], hits[1]});
                    segments.push_back(Segment{hits[2], hits[3]});
                } else {
                    segments.push_back(Segment{hits[1], hits[2]});
                    segments.push_back(Segment{hits[3], hits[0]});
                }
            }
        }
    }
    if (segments.empty()) {
        return false;
    }

    const auto keyOf = [](Pt p) {
        const long long x = static_cast<long long>(std::llround(p.x * 1000000.0));
        const long long y = static_cast<long long>(std::llround(p.y * 1000000.0));
        return std::make_pair(x, y);
    };
    std::map<std::pair<long long, long long>, std::vector<size_t>> ends;
    for (size_t s = 0; s < segments.size(); ++s) {
        ends[keyOf(segments[s].a)].push_back(s);
        ends[keyOf(segments[s].b)].push_back(s);
    }

    std::vector<char> used(segments.size(), 0);
    loops.clear();
    for (size_t s = 0; s < segments.size(); ++s) {
        if (used[s] != 0) {
            continue;
        }
        used[s] = 1;
        std::vector<Pt> loop;
        loop.push_back(segments[s].a);
        loop.push_back(segments[s].b);
        Pt head = segments[s].b;
        while (true) {
            const auto found = ends.find(keyOf(head));
            if (found == ends.end()) {
                break;
            }
            size_t next = segments.size();
            for (size_t candidate : found->second) {
                if (used[candidate] == 0) {
                    next = candidate;
                    break;
                }
            }
            if (next == segments.size()) {
                break;
            }
            used[next] = 1;
            const Pt& other = (Dist(head, segments[next].a) < Dist(head, segments[next].b))
                                  ? segments[next].b
                                  : segments[next].a;
            if (Dist(other, loop.front()) < 1e-9) {
                break;   // closed
            }
            loop.push_back(other);
            head = other;
        }
        if (loop.size() >= 8) {
            loops.push_back(std::move(loop));
        }
    }
    return !loops.empty();
}

bool BuildField(const std::vector<platform::PathOp>& from,
                const std::vector<platform::PathOp>& to, double t,
                std::vector<platform::PathOp>& out, std::wstring& why,
                FieldCache* cache) {
    std::vector<std::vector<Pt>> a;
    std::vector<std::vector<Pt>> b;
    if (!Flatten(from, a, why) || !Flatten(to, b, why)) {
        return false;
    }

    Grid grid;
    grid.n = kGrid;
    grid.x0 = -kGridPad;
    grid.y0 = -kGridPad;
    grid.cell = (1.0 + 2.0 * kGridPad) / static_cast<double>(kGrid - 1);

    const size_t nodes = static_cast<size_t>(grid.n) * static_cast<size_t>(grid.n);
    std::vector<double> ownA;
    std::vector<double> ownB;
    const std::vector<double>* sdA = nullptr;
    const std::vector<double>* sdB = nullptr;
    if (cache != nullptr && cache->n == grid.n && cache->from.size() == nodes &&
        cache->to.size() == nodes && cache->x0 == grid.x0 && cache->y0 == grid.y0 &&
        cache->cell == grid.cell && cache->fromOps == from.size() &&
        cache->toOps == to.size()) {
        sdA = &cache->from;
        sdB = &cache->to;
    } else {
        if (cache != nullptr) {
            cache->n = grid.n;
            cache->x0 = grid.x0;
            cache->y0 = grid.y0;
            cache->cell = grid.cell;
            cache->fromOps = from.size();
            cache->toOps = to.size();
            PolySdf(a, grid.n, grid.x0, grid.y0, grid.cell, cache->from);
            PolySdf(b, grid.n, grid.x0, grid.y0, grid.cell, cache->to);
            sdA = &cache->from;
            sdB = &cache->to;
        } else {
            PolySdf(a, grid.n, grid.x0, grid.y0, grid.cell, ownA);
            PolySdf(b, grid.n, grid.x0, grid.y0, grid.cell, ownB);
            sdA = &ownA;
            sdB = &ownB;
        }
    }

    grid.sd.resize(nodes);
    for (size_t i = 0; i < nodes; ++i) {
        grid.sd[i] = (*sdA)[i] + ((*sdB)[i] - (*sdA)[i]) * t;
    }

    std::vector<std::vector<Pt>> loops;
    if (!TraceLoops(grid, loops)) {
        why = L"距离场里找不到轮廓（形状太小或两边的场抵消了）";
        return false;
    }

    std::vector<platform::PathOp> built;
    std::vector<std::vector<Pt>> builtLoops;
    const double minArea = grid.cell * grid.cell;
    for (std::vector<Pt>& loop : loops) {
        if (loop.size() < 8 || std::fabs(SignedArea(loop)) < minArea) {
            continue;
        }
        // The trace already lies on the true outline (the crossings are linear
        // interpolations of an exact field), so there is nothing to simplify
        // away; only the last of the staircase needs softening.
        std::vector<Pt> smoothed;
        std::vector<Pt> simplified;
        Chaikin(loop, smoothed);
        Chaikin(smoothed, simplified);
        if (simplified.size() < 8) {
            continue;
        }
        if (SignedArea(simplified) < 0.0) {
            std::reverse(simplified.begin(), simplified.end());
        }
        const double startS = RayStart(simplified);
        std::vector<Pt> uniform;
        if (!ResampleFrom(simplified, startS, kLoopPoints, uniform)) {
            continue;
        }
        builtLoops.push_back(std::move(uniform));
    }
    // Outer contour first, holes after, ordered by area so the sequence stays
    // stable while the shapes grow and shrink.
    std::stable_sort(builtLoops.begin(), builtLoops.end(),
                     [](const std::vector<Pt>& lhs, const std::vector<Pt>& rhs) {
                         return std::fabs(SignedArea(lhs)) > std::fabs(SignedArea(rhs));
                     });
    for (const std::vector<Pt>& loop : builtLoops) {
        EmitPolygon(built, loop);
    }
    if (built.empty()) {
        why = L"距离场的轮廓太小，插不出形状";
        return false;
    }
    out = std::move(built);
    return true;
}

} // namespace

bool ParseMethod(std::wstring_view text, Method& out) {
    std::wstring key;
    key.reserve(text.size());
    for (wchar_t c : text) {
        if (c == L' ' || c == L'\t') {
            continue;
        }
        key.push_back(static_cast<wchar_t>(std::towlower(c)));
    }
    if (key.empty() || key == L"auto" || key == L"default") {
        out = Method::Auto;
        return true;
    }
    if (key == L"align" || key == L"linear" || key == L"vertex" || key == L"pair") {
        out = Method::Align;
        return true;
    }
    if (key == L"field" || key == L"sdf" || key == L"distance" || key == L"blob") {
        out = Method::Field;
        return true;
    }
    return false;
}

const wchar_t* MethodName(Method method) {
    switch (method) {
    case Method::Align:
        return L"align";
    case Method::Field:
        return L"field";
    case Method::Auto:
    default:
        return L"auto";
    }
}

bool Alignable(const std::vector<platform::PathOp>& from,
               const std::vector<platform::PathOp>& to) {
    const auto subpaths = [](const std::vector<platform::PathOp>& ops) {
        int count = 0;
        for (const platform::PathOp& op : ops) {
            if (op.cmd == platform::PathCmd::Move) {
                ++count;
            }
        }
        return count;
    };
    const int a = subpaths(from);
    const int b = subpaths(to);
    return a > 0 && a == b;
}

Method Resolve(const std::vector<platform::PathOp>& from,
               const std::vector<platform::PathOp>& to, Method requested) {
    if (requested != Method::Auto) {
        return requested;
    }
    return Alignable(from, to) ? Method::Align : Method::Field;
}

bool Build(const std::vector<platform::PathOp>& from,
           const std::vector<platform::PathOp>& to, double blend, Method requested,
           std::vector<platform::PathOp>& out, std::wstring& why,
           FieldCache* cache) {
    out.clear();
    if (from.empty() || to.empty()) {
        why = L"morph 的起点或终点是空的";
        return false;
    }
    const double t = std::min(1.0, std::max(0.0, blend));
    if (t <= 0.0) {
        out = from;   // the written outline, untouched
        return true;
    }
    if (t >= 1.0) {
        out = to;
        return true;
    }

    if (Resolve(from, to, requested) == Method::Align) {
        if (BuildAlign(from, to, t, out, why)) {
            return true;
        }
        if (requested != Method::Auto) {
            return false;
        }
        why.clear();   // auto: fall through to the field
    }
    return BuildField(from, to, t, out, why, cache);
}

} // namespace wmove::shapemorph