#pragma once

// Parsers for the two written forms of an arbitrary outline. Both produce the
// same thing: path commands in 0..1 space of the shape box, which is what
// ChartShape stores and what every later stage consumes.
//
//   path:   "M0,0 L1,0 C1,0.6 0.6,1 0.5,1 L0,1 Z"     (SVG-ish commands)
//   points: ((0,0), (1,0), (0.5,1))                    (closed polygon)

#include <string>
#include <vector>

#include "platform/canvas.h"

namespace wmove {

// Parses SVG-style path data. Supported: M/m, L/l, H/h, V/v, Q/q, C/c, Z/z.
// Coordinates are fractions of the box, so 0.5 means the middle. Returns false
// and fills `why` (pointing at the offending character) on any syntax error.
bool ParsePathData(const std::wstring& text, std::vector<platform::PathOp>& out,
                   std::wstring& why);

// Parses a list of points written as `((x,y), (x,y), ...)`; the outline is
// closed automatically. Also accepts a flat `(x,y, x,y, ...)` run.
bool ParsePointList(const std::wstring& text, std::vector<platform::PathOp>& out,
                    std::wstring& why);

// Shared helpers for both parsers and for shape generators.
void AppendPolygon(std::vector<platform::PathOp>& out,
                   const std::vector<platform::PathPoint>& points);
void AppendLine(std::vector<platform::PathOp>& out, platform::PathPoint from,
                platform::PathPoint to);

} // namespace wmove