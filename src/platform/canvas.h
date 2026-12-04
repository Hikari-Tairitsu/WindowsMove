#pragma once

// Drawing surface, phrased without any OS header.
//
// The core layers only lay out boxes and say "fill this shape with this paint,
// write this text here". Everything device specific — path building, gradient
// brushes, font lookup, text measuring, image decoding — lives behind this
// interface, so a backend for another OS implements Canvas and nothing above
// changes.

#include <string>
#include <vector>

#include "platform/types.h"

namespace wmove {
namespace platform {

// A box with sub-pixel geometry; layout maths stays in doubles until the
// backend decides how to rasterise it.
struct Box {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;
};

struct GradStop {
    double ratio = 0.0;   // 0 = start of the ramp, 1 = end
    Rgba   color{};
};

enum class PaintKind {
    Solid,     // a single colour
    Linear,    // linear ramp along `directionDeg`
    Radial,    // ramp from the centre outwards
    Surround,  // ramp swept around the shape, like a colour wheel
};

struct Paint {
    PaintKind            kind = PaintKind::Solid;
    Rgba                 color{255, 255, 255, 255};
    double               directionDeg = 0.0;   // linear only, 0 = left -> right
    double               centerX = 0.5;        // radial only, fraction of box
    double               centerY = 0.5;
    std::vector<GradStop> stops;               // empty = plain `color`
};

// An arbitrary outline: a list of commands in the shape's own coordinate space
// (the core layer hands them over already scaled to pixels). Holes are simply
// further subpaths opened with another Move, the way SVG does it.
enum class PathCmd {
    Move,
    Line,
    Quad,     // p[0] control, p[1] end
    Cubic,    // p[0] p[1] controls, p[2] end
    Close,
};

struct PathPoint {
    double x = 0.0;
    double y = 0.0;
};

struct PathOp {
    PathCmd   cmd = PathCmd::Line;
    PathPoint p[3];
};

enum class ShapeKind {
    None,      // no outline or fill at all
    Rectangle,
    Ellipse,
    Rounded,   // rectangle with `radius` corners
    Path,      // fill `path`, which already sits inside `box`
};

struct Shape {
    ShapeKind kind = ShapeKind::Rectangle;
    Box       box{};
    double    radius = 0.0;        // corners / stipple circle, px or fraction
    bool      radiusPercent = false;
    bool      radiusSet = false;
    std::vector<PathOp> path;      // only for ShapeKind::Path, in pixels
};

enum class LineStyle {
    Solid,
    Dashed,
    Dotted,
    DashDot,
    DashDotDot,
};

struct StrokeStyle {
    Paint     paint{};
    double    widthPx = 1.0;
    LineStyle line = LineStyle::Solid;
};

enum class TextAlign { Left, Center, Right };

struct TextStyle {
    std::wstring family = L"Segoe UI";
    double       sizePx = 0.0;      // 0 with autoFit = derive from the box
    bool         autoFit = true;    // shrink until the run fits the box width
    bool         bold = false;
    bool         italic = false;
    TextAlign    align = TextAlign::Center;
    bool         vertical = false;  // top-to-bottom glyph flow
    // Margins already resolved to px by the caller.
    double       marginLeft = 0.0;
    double       marginTop = 0.0;
    double       marginRight = 0.0;
    double       marginBottom = 0.0;
    Box          box{};             // text area before the margins are applied
};

// A surface to paint on. States nest: Save() pushes clip and transform,
// Restore() pops both, so a rotated object cannot leak into the next one.
class Canvas {
public:
    virtual ~Canvas() = default;

    virtual int Width() const = 0;
    virtual int Height() const = 0;

    virtual void Save() = 0;
    virtual void Restore() = 0;

    // Rotate the following drawing by `degrees` around (pivotX, pivotY).
    virtual void Rotate(double degrees, double pivotX, double pivotY) = 0;

    virtual void Fill(const Shape& shape, const Paint& paint) = 0;
    virtual void Stroke(const Shape& shape, const StrokeStyle& stroke) = 0;
    // Draw an image file, clipped to `clip`.
    virtual void DrawImage(const std::wstring& path, const Shape& clip) = 0;
    virtual void DrawText(const std::wstring& text, const TextStyle& style,
                          const Paint& paint) = 0;
};

} // namespace platform
} // namespace wmove