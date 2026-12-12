#pragma once

// Turning one outline into another -- the algorithm behind
// `animateParameter(..., parameter: object.shape, value: (identity, cross))`.
//
// Two ways to do it, because they fail in different places:
//
//   Align  Builds a correspondence and slides the vertices along it. Both
//          outlines are flattened and resampled to the same number of points,
//          with corners kept as points of their own; the corners are then
//          matched by a monotone (needleman-wunsch style) alignment that may
//          skip one on either side, and the rest follows by arc length. Sharp
//          corners stay sharp, the result is exactly A at blend 0 and exactly B
//          at blend 1, and it is *linear* in blend -- which is why the compiled
//          track needs only a few keys. Needs the same number of subpaths on
//          both sides.
//
//   Field  Turns both into signed distance fields, blends the fields and traces
//          the zero contour. It never builds a correspondence, so a hole may
//          appear, vanish or split; the price is rounder corners, a fixed
//          polyline per loop, and a track that has to be baked densely.
//
// Everything here is path commands in the same 0..1 box space that `path:` and
// the generators use: no pixels, no platform, no chart.

#include <string>
#include <string_view>
#include <vector>

#include "platform/canvas.h"

namespace wmove::shapemorph {

enum class Method {
    Auto = 0,    // Align when the pair allows it, Field otherwise
    Align = 1,
    Field = 2,
};

// `align` (also `linear`) / `field` (also `sdf`) / `auto`. False on anything else.
bool ParseMethod(std::wstring_view text, Method& out);
const wchar_t* MethodName(Method method);

// Which method actually runs for this pair. `requested` Auto resolves here.
Method Resolve(const std::vector<platform::PathOp>& from,
               const std::vector<platform::PathOp>& to, Method requested);

// Whether `from` -> `to` can be done by Align at all (same subpath count, every
// subpath a real polygon). Auto falls back to Field when this is false.
bool Alignable(const std::vector<platform::PathOp>& from,
               const std::vector<platform::PathOp>& to);

// The blend of two outlines. `blend` 0 = `from`, 1 = `to`, clamped outside that
// range; the two ends are the written outlines themselves, untouched.
//
// Field mode solves a distance field for each side, which costs far more than
// blending two fields does. Pass a cache and the pair is solved once and reused
// for every frame -- chart evaluation asks for the same pair thousands of times.
struct FieldCache {
    int n = 0;
    double x0 = 0.0;
    double y0 = 0.0;
    double cell = 0.0;
    size_t fromOps = 0;   // the pair this was solved for
    size_t toOps = 0;
    std::vector<double> from;
    std::vector<double> to;
};

bool Build(const std::vector<platform::PathOp>& from,
           const std::vector<platform::PathOp>& to, double blend, Method requested,
           std::vector<platform::PathOp>& out, std::wstring& why,
           FieldCache* cache = nullptr);

} // namespace wmove::shapemorph