#pragma once

#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <utility>
#include <vector>

#include "platform/canvas.h"
#include "platform/types.h"
#include "plugin.h"
#include "shapemorph.h"
#include "wmove_plugin.h"

namespace wmove {

// How time is counted in the chart file.
enum class ChartUnits {
    Milliseconds,   // t values are ms
    Beats,          // t values are beats, needs BPM:
};

// How x/y and w/h are written.
enum class CoordUnits {
    Pixels,         // physical pixels
    Percent,        // 0..1 fraction of the virtual desktop
};

// A number written in a chart can carry its own unit suffix, overriding the
// chart-wide Units / CoordUnits for that one value: 1000ms, 2s, 1.5m, 4bt,
// 100px, 0.5pt. `Chart` means "no suffix, use the chart default".
enum class InlineUnit {
    Chart,
    Milliseconds,
    Seconds,
    Minutes,
    Beats,
    Pixels,
    Percent,
};

const wchar_t* UnitsName(ChartUnits units);
const wchar_t* CoordUnitsName(CoordUnits units);

// A coordinate system, written <transform:(start, end)> or `(window,N)` /
// `(object,N)`. `Screen` is the absolute one: values are virtual-screen
// coordinates (percent = a fraction of the virtual desktop). Window and Object
// are relative: the origin is that window's / object's centre at the given
// instant, and values are offsets measured in the chart's units.
enum class CoordKind {
    Screen,
    Window,
    Object,
};

// Internal id of `window(-1)` / `<reference=screen>` / `<reference=-1>`.
// Window ids are 0..255, so 256 cannot collide. The screen frame is fixed at
// the virtual desktop and its origin is always the top-left corner.
constexpr int kScreenRef = 256;

struct CoordSystem {
    CoordKind kind = CoordKind::Screen;
    int       index = 0;
};

std::wstring CoordSystemText(const CoordSystem& system);

// Easing applied to a whole operation group (=[group:N]).
//
// The kernel owns exactly one curve: linear. Every other name -- sine, cubic,
// back, elastic, bounce, the transform/crossfade family -- comes from a plugin
// (function.*) and is sampled while the chart is compiled, so a .wmb carries the
// rows and never the curve. GroupCurve is therefore a name plus a function
// pointer, and an empty name means "no easing" everywhere it is tested.
struct GroupCurve {
    std::wstring name;             // as the chart wrote it; empty = linear
    WmCurveFn    fn = nullptr;     // null = linear
    void*        user = nullptr;   // handed to fn untouched
};

// One operation group: statements tagged with =[group:N]. The group carries a
// timeline of its own on the master clock: easing is applied once over
// [startMs, endMs) and every member is looked up at the eased time, so members
// of different lengths still move as one gesture. Without an explicit range the
// group spans the union of its members.
struct Group {
    int        number = 0;
    size_t     line = 0;
    GroupCurve curve;
    bool       hasRange = false;   // written as =[group:N, t1, t2]
    double     startMs = 0.0;      // master timeline, after unit conversion
    double     endMs = 0.0;
    double     startRaw = 0.0;     // as written, before the chart unit is known
    double     endRaw = 0.0;
    InlineUnit startUnit = InlineUnit::Chart;
    InlineUnit endUnit = InlineUnit::Chart;
};

// movePosition(t1, t2, x0,y0, x1,y1, ...): over [t1, t2] the window centre
// follows a Bezier curve whose control polygon is the given points; the
// parameter advances uniformly with time.
struct MoveSegment {
    size_t            line = 0;      // where it was written, for error messages
    double            startMs = 0.0; // local to the owning clock
    double            endMs = 0.0;
    double            masterStartMs = 0.0;  // same span on the master clock
    double            masterEndMs = 0.0;
    int               group = 0;     // =[group:N] it belongs to, 0 = none
    // =[operation:N]: statements sharing a number are one step -- at one moment
    // their events stay in the order they were written instead of being ordered
    // by the compiler's rules. 0 = none, i.e. the compiler decides.
    int               operation = 0;
    std::vector<int>  windows;  // <window=(A,B,…)> targets; empty = not specified
    int               reference = -1;  // <reference=N>: local frame, -1 = absolute
    // <transform:(A,B)>: at t1 the values are read in system A, at t2 in B.
    // When both are Screen it is plain absolute coordinates.
    bool              hasTransform = false;
    CoordSystem       fromCoord{};
    CoordSystem       toCoord{};
    std::vector<platform::Point> points;  // >= 2
};

// controlSize(t1, t2, w0,h0, w1,h1): over [t1, t2] the window size eases
// linearly from the first pair to the second.
struct SizeSegment {
    size_t line = 0;
    double startMs = 0.0;   // local to the owning clock
    double endMs = 0.0;
    double masterStartMs = 0.0;  // same span on the master clock
    double masterEndMs = 0.0;
    int    group = 0;       // =[group:N] it belongs to, 0 = none
    int    operation = 0;   // =[operation:N], see MoveSegment
    std::vector<int> windows;   // <window=(A,B,…)> targets; empty = not specified
    int    reference = -1;      // <reference=N>: sizes scale with window N, -1 = absolute
    platform::Size   from{};
    platform::Size   to{};
};

// animateParameter(t1, t2, window: (A,B), x: (from, to), …):
// over [t1, t2] one property of one or more windows ramps from `from` to `to`.
enum class WindowParamProp { X, Y, Width, Height };

struct WindowParamSegment {
    size_t           line = 0;
    double           startMs = 0.0;   // local to the owning clock
    double           endMs = 0.0;
    double           masterStartMs = 0.0;
    double           masterEndMs = 0.0;
    int              group = 0;
    int              operation = 0;   // =[operation:N]: a step, ordered as written
    int              window = 0;
    WindowParamProp  prop = WindowParamProp::X;
    int              reference = -1;  // <reference=N>: coordinates in window N's frame
    bool             hasTransform = false;   // <transform:(A,B)>, x / y only
    CoordSystem      fromCoord{};
    CoordSystem      toCoord{};
    double           from = 0.0;      // already converted to px / centre coords
    double           to = 0.0;
};

// adjustClock(t1, t2, number: N, bpm: (from, to)): over [t1, t2] (master timeline)
// the clock's bpm ramps from `from` to `to`.
struct ParamSegment {
    size_t line = 0;
    double startMs = 0.0;
    double endMs = 0.0;
    double from = 0.0;
    double to = 0.0;
};

// showObject(t1, t2, object: N [, window: W | (A, B, …)])
// During [t1, t2) this object is on screen inside the listed windows; several
// showObject statements may overlap, and the visible window set is their union.
// Without a `window` the object's own default window is used, and an object
// with no showObject at all is shown for the whole chart.
// Timed like every other statement: local to the <clock=N> scope it sits in.
struct ObjectShowSegment {
    size_t           line = 0;
    double           startMs = 0.0;   // local to the owning clock
    double           endMs = 0.0;
    double           masterStartMs = 0.0;
    double           masterEndMs = 0.0;
    int              object = 0;
    std::vector<int> windows;   // empty = the object's default window
};

// animateParameter(t1, t2, object: obj(N), parameter: x|y|width|height,
//                  value: (from, to))
// One property of one object ramps over the span, in that field's own unit
// (percent stays percent, px stays px). Paths may also target a window or an
// object directly, e.g. `parameter: window[0].x` or `object[1].shape.radius`.
enum class ObjectParamProp {
    X,
    Y,
    Width,
    Height,
    Scale,
    Degree,
    Transparent,
    ShapeWidth,
    ShapeHeight,
    ShapeRadius,
    ShapeGen,         // one parameter of the shape's generator (v12)
    ShapeGroup        // the whole shape: `parameter: object.shape` (v14)
};

struct ObjectParamSegment {
    size_t           line = 0;
    double           startMs = 0.0;   // local to the owning clock
    double           endMs = 0.0;
    double           masterStartMs = 0.0;
    double           masterEndMs = 0.0;
    int              group = 0;
    int              operation = 0;   // =[operation:N]: a step, ordered as written
    int              object = 0;
    ObjectParamProp  prop = ObjectParamProp::X;
    // ShapeGen only: which generator parameter (`inner`, `points`, ...).
    std::wstring     genParam;
    // ShapeGroup only: the two shape states this span runs between, as indices
    // into Chart::shapeStates, and how the two outlines are blended.
    int              stateA = -1;
    int              stateB = -1;
    shapemorph::Method method = shapemorph::Method::Auto;
    std::shared_ptr<shapemorph::FieldCache> cache;   // shared by every sample
    bool             hasTransform = false;   // x / y only
    CoordSystem      fromCoord{};
    CoordSystem      toCoord{};
    double           from = 0.0;
    double           to = 0.0;
    // `identity` stood in for one end of the pair: the value the object had at
    // the instant the statement starts. The parser resolves it against whatever
    // earlier statement was still running then, so these two flags only record
    // that it happened (the resolved numbers are already in from / to).
    bool             fromIdentity = false;
    bool             toIdentity = false;
    // Unit of this one property's values: true = fraction of the object's
    // reference box, false = pixels. A segment animates exactly one property,
    // so one flag is enough even when the object itself mixes units.
    bool             percent = false;
};

// One timer. Clock 0 is the master: it starts at 0, runs the whole chart and its
// parameters are the baseline. Sub clocks are introduced by createClock and get
// their own start / duration / bpm.
//
// A clock's local time runs at `bpm / master bpm`, so a clock with a higher bpm
// plays its own statements faster. Statements inside a clock are written in the
// chart's units, relative to the clock's start.
struct Clock {
    int     number = 0;
    size_t  line = 0;
    double  startMs = 0.0;     // when it starts, master ms
    double  endMs = 0.0;       // when it stops existing, master ms
    double  lifeMs = -1.0;     // declared duration; < 0 means "until the chart ends"
    double  bpm = 0.0;
    double  priority = 0.0;    // higher priority wins when two clocks overlap
    std::vector<ParamSegment> params;   // bpm ramps, sorted, in master ms
    std::vector<MoveSegment>  moves;    // stored in the clock's own time
    std::vector<SizeSegment>  sizes;
    std::vector<WindowParamSegment> winParams;
    std::vector<ObjectParamSegment> objParams;   // animateParameter(object: …)
    std::vector<ObjectShowSegment>  shows;       // showObject visibility spans
};

// transform(overlay: o, offset: f [, group: N])
//   { movePosition(…) }
// <window=(1), transform=(screen, window(0)), overlay=0.4, offset=0.5, group=2>{
//     movePosition(…)          // first trajectory, written in the first system
// }~>{
//     movePosition(…)          // second trajectory, written in the second system
// }
//
// A position animation written twice, in two coordinate systems, joined by a
// blend: the second is what the chart enters as the first leaves. Over the
// group's span the result leaves trajectory A and enters trajectory B; the blend
// zone has width `overlay` (0 = hard switch at `offset`, 1 = the whole span) and
// is centred at `offset` (0 = early, 1 = late). The blend curve is whatever curve
// the group asked for; no curve means a linear blend.
//
// A block holds as many position statements as it likes, and "position" means
// every position animation the chart has: anything that writes a window path
// (movePosition, a plugin's track, controlState's position), a window's x or y
// through animateParameter, and an object's x/y. Two statements are one track
// when they drive the same thing -- the same window's position, the same window's
// same axis, or the same object's same axis -- so the pairing never depends on the
// order the two blocks were written in. One axis may appear on its own: only what
// the pair names is blended, and the other axis keeps its value.

enum class BlendKind { WindowPosition, WindowAxis, ObjectParam };

// One side of a track: the segment as written, and the system it is read in.
struct BlendSide {
    bool                filled = false;
    MoveSegment         move;   // BlendKind::WindowPosition
    WindowParamSegment  win;    // BlendKind::WindowAxis
    ObjectParamSegment  param;  // BlendKind::ObjectParam
};

struct BlendTrack {
    BlendKind       kind = BlendKind::WindowPosition;
    int             index = 0;                    // window index, or object index
    ObjectParamProp prop = ObjectParamProp::X;    // WindowAxis / ObjectParam: which axis
    CoordSystem     coordA{};                     // system the left side lives in
    CoordSystem     coordB{};                     // system the right side lives in
    // An object's side may name no system at all, in which case its numbers are
    // read in the object's own home frame. Windows always carry one.
    bool            sysA = false;
    bool            sysB = false;
    BlendSide       a;                            // written in the left block
    BlendSide       b;                            // written in the right block
};

struct TransformSegment {
    size_t                  line = 0;
    int                     clock = 0;
    int                     group = 0;
    double                  overlay = 0.25;   // 0..1, width of the blend zone
    double                  offset = 0.5;     // 0..1, where the zone sits
    std::vector<BlendTrack> tracks;
};

// createWindow(index: N, x: …, y: …, width: …, height: …, layer: …)
// A window that the chart may drive, declared with its initial geometry and its
// layer (a float z axis: bigger layer draws on top; equal layers are ordered by
// index, smaller index on top). Units follow CoordUnits.
struct ChartWindow {
    int    index = 0;     // 1..255, unique within the chart
    size_t line = 0;
    int    x = 0;         // initial left edge (px, already converted)
    int    y = 0;         // initial top edge
    double width = 0.0;   // initial size (px, already converted)
    double height = 0.0;
    double layer = 0.0;   // z axis, may be negative
    // Reference anchor, a fraction of the window box: (0.5, 0.5) = centre
    // (the historical default), (0, 0) = top-left, (1, 1) = bottom-right.
    double anchorX = 0.5;
    double anchorY = 0.5;
};

// bindWindow(index: N, target: "窗口标题" [, match: fuzzy|exact])
// Ties a chart window to a real top-level window by title. Without a binding the
// window simply stays empty: its statements are parsed but never played.
// `target: self` (or 自行生成) asks the player to spawn a window of its own for
// this index instead of borrowing one from the desktop.
struct WindowBinding {
    int          index = -1;
    size_t       line = 0;
    std::wstring title;
    bool         exact = false;   // false = title contains the text
    bool         self = false;    // player-generated window, title ignored
};

// Shape kinds understood by the painter. `round` is an ellipse inscribed in the
// object box; when an explicit radius is given it becomes a circle of that
// radius (centred in the shape box). `rounded` is a rectangle with a corner
// radius. `path` is an arbitrary outline built from commands in 0..1 box space.
// `none` means "no fill" (text-only object, the legacy behaviour).
enum class ObjectShapeKind : int {
    None = 0,
    Rectangle = 1,
    Round = 2,
    Rounded = 3,
    Path = 4,
};

// A colour resource is either one solid colour or a gradient. Gradient stops
// keep their own alpha so a colour ramp can fade out independently of the
// object's `transparent`.
enum class ColorKind : int {
    Pure = 0,
    Linear = 1,
    Radial = 2,
    Surround = 3,
};

struct ColorStop {
    double  ratio = 0.0;   // 0..1, strictly increasing
    uint8_t r = 255;
    uint8_t g = 255;
    uint8_t b = 255;
    uint8_t a = 255;       // 0 = fully transparent, 255 = opaque
};

// A resolved paint: what a painter needs for one brush. Solid colours fill
// `r/g/b/a`; gradients fill `stops` and the geometry hint. `controlX/Y` are a
// fraction of the painted shape's local bounding box and are unrelated to the
// object's own position.center.
struct ColorPaint {
    ColorKind            kind = ColorKind::Pure;
    uint8_t              r = 255;
    uint8_t              g = 255;
    uint8_t              b = 255;
    uint8_t              a = 255;
    double               direction = 0.0;   // degrees, 0 = left -> right
    double               controlX = 0.5;
    double               controlY = 0.5;
    std::vector<ColorStop> stops;
};

// createColor(index: N, type: pure, rgb: "#RRGGBB", transparent: 0)
// createColor(index: N, type: gradient, gradientType: linear, direction: 90,
//          colorGroup((0.0, "#1F1E33", 0), (1.0, "#FFE8A3", 0)))
// A reusable colour resource. Objects refer to it by index. `r/g/b/a` hold the
// resolved colour of a pure colour; gradients fill `stops`.
struct ChartColor {
    int      index = 0;     // 0..65535, unique within the whole chart
    size_t   line = 0;
    ColorKind kind = ColorKind::Pure;
    uint8_t  r = 255;
    uint8_t  g = 255;
    uint8_t  b = 255;
    uint8_t  a = 255;       // 0 = fully transparent, 255 = opaque
    double   direction = 0.0;     // linear: degrees, 0 = left -> right
    double   controlX = 0.5;      // radial / surround: local box fraction
    double   controlY = 0.5;
    std::vector<ColorStop> stops;
};

enum class FillKind : int {
    None = 0,
    Color = 1,
    Image = 2,
};

enum class BorderKind : int {
    None = 0,
    Line = 1,
};

enum class BorderLine : int {
    Solid = 0,
    Dashed = 1,
    Dotted = 2,
    DashDot = 3,
    DashDotDot = 4,
};

enum class TextAlign : int {
    Left = 0,
    Center = 1,
    Right = 2,
};

enum class TextDirection : int {
    Horizontal = 0,
    Vertical = 1,
};

// createShape(index: N, type: rectangle | round | rounded, radius: R) — a shape is
// an object in its own right, so a chart can name one and every createObject that
// says `shape: N` (or `shape: core::pill`) shares it. `shape` is also still the
// sixth parameter group of createObject, for one-off shapes.
// `radius` only matters for `rounded`: a bare number is a fraction of the
// shorter side (0.1 = 10%), a `px` value is absolute pixels, `pt` also means a
// fraction.
// `kind: path` keeps the outline in `path`: commands whose points are fractions
// of the shape box (0,0 top-left .. 1,1 bottom-right), so any scale animation
// stretches the outline together with the box. The first subpath is the fill,
// every extra `Move` opens a hole. `polygon` and the parametric generators all
// compile down to this, so the painter only ever sees one representation.
// Morphing between two outlines is not a property of a shape (v14): a shape stays
// what it was declared as, and the blend lives in the track that
// `animateParameter(..., parameter: object.shape)` compiles into.

struct ChartShape {
    int              index = 0;
    size_t           line = 0;
    ObjectShapeKind  kind = ObjectShapeKind::Rectangle;
    double           radius = 0.0;
    bool             radiusPercent = true;   // true = fraction of min(w, h)
    std::vector<platform::PathOp> path;      // kind == Path, 0..1 space
    // A parametric generator keeps its name and the parameters as written, so
    // `ShapeOutlineAt` can rebuild the same curve at another parameter value.
    // Both are empty for a literal outline (`path:` / `points:`).
    std::wstring                 generator;
    std::vector<std::pair<std::wstring, std::wstring>> genParams;
};

// createObject(index: N,
//           size: (width, height, degree, scale, fixed),
//           position: (x, y, layer, anchor, center),
//           fill: (type: none | color | img, color, path),
//           border: (type: none | line, lineType, color, thick),
//           text: (content, align, margin, direction, font, color),
//           shape: (type: rect | round | rounded, radius, width, height))
// An object of the score, like a shape on a PowerPoint slide. It belongs to the
// screen, not to a window: no `window` argument is needed. Its geometry lives in
// absolute screen coordinates, and the windows listed by showObject are only
// viewports that clip a slice of it. `window` is an optional default viewport;
// omitted, the object appears in every stage window unless showObject narrows it
// down. `space: view` lays the object out in the client area of whichever window
// is showing it (and follows that window when it moves or resizes); it therefore
// needs `window`. Only self-generated stage windows can show objects — a borrowed
// desktop window belongs to another process and cannot be painted into.
// Coordinates and sizes follow CoordUnits: in screen space `percent` is a
// fraction of the virtual screen; in `space: view` it is a fraction of the
// window client rectangle captured at t=0 (a fixed viewport, not a parent).
// Objects are painted by ascending layer, then ascending index.
//
// anchor is the point pinned to position (x, y); centre (spelled `center` in the
// chart) is the pivot for degree / scale. Both are fractions of the object box.
// Text is optional when a shape is present, so a pure shape is valid.
struct ChartObject {
    int          index = 0;     // 0..65535, unique within the whole chart
    int          window = -1;   // optional default viewport; -1 = all stage windows
    size_t       line = 0;
    double       x = 0.0;      // left edge (screen fraction/px, or view fraction/px)
    double       y = 0.0;      // top edge
    double       width = 0.0;
    double       height = 0.0;
    // Z axis, shared with ChartWindow::layer. Windows are the special case
    // (their layer positions them among each other); objects normally sit
    // below a window, hence the negative default. Bigger layer is on top;
    // equal layers keep index order (smaller index on top).
    double       layer = -1.0;
    // Per-field coordinate unit. In screen space every field is normally the
    // chart's CoordUnits; `space: view` may mix pt and px (x may be a fraction
    // of the client width while width is a pixel count, for example).
    bool         xPercent = false;   // true = fraction, false = pixels
    bool         yPercent = false;
    bool         wPercent = false;
    bool         hPercent = false;
    // Default true = screen absolute (world space). false = legacy view space:
    // laid out in the client area of the window currently showing it. An explicit
    // <transform:(screen,screen)> or (window,N)/(object,N) implies world space.
    bool         freeSpace = true;
    CoordSystem  space{};
    std::wstring text;

    // Style. `colorIndex` / `textColorIndex` are -1 until the text group or the
    // fill group names an createColor. `shapeKind` None means no fill shape at all
    // (a text-only object). `transparent` 0..1, `degree` clockwise.
    int              colorIndex = -1;
    int              textColorIndex = -1;   // -1 = default (see painter rules)
    ObjectShapeKind  shapeKind = ObjectShapeKind::None;
    double           shapeRadius = 0.0;
    bool             shapeRadiusPercent = true;
    bool             hasShapeRadius = false;   // radius was written on the object
    int              shapeIndex = -1;          // the createShape it borrowed, -1 = inline
    double           transparent = 0.0;
    double           degree = 0.0;
    // Uniform scale around the object-box centre. 1 = original size. Shape-only
    // width/height overrides (when written) keep the text box unchanged and
    // centre the fill inside it.
    double           scale = 1.0;
    double           shapeWidth = 0.0;
    double           shapeHeight = 0.0;
    bool             shapeWidthPercent = true;
    bool             shapeHeightPercent = true;
    bool             hasShapeWidth = false;
    bool             hasShapeHeight = false;

    // ---- The six parameter groups -------------------------------------------
    // Anchor and centre are both fractions of the object box: anchor is the
    // point pinned to position (x, y), centre is the pivot for scale / degree.
    // Anchor defaults to the top-left; centre defaults to the geometric centre.
    double           anchorX = 0.0;
    double           anchorY = 0.0;
    double           centerX = 0.5;
    double           centerY = 0.5;
    bool             fixed = false;   // height follows width when only width is given
    FillKind         fillKind = FillKind::None;
    std::wstring     imagePath;       // fill.type:img, relative to the chart file
    BorderKind       borderKind = BorderKind::None;
    BorderLine       borderLine = BorderLine::Solid;
    int              borderColorIndex = -1;
    double           borderThick = 1.0;
    bool             borderThickPercent = false;
    // Text typography. `fontSize` 0 with `hasFontSize` false means auto-fit to
    // the box; a percent size is a fraction of the object box height.
    std::wstring     fontFamily;
    double           fontSize = 0.0;
    bool             fontSizePercent = false;
    bool             hasFontSize = false;
    int              fontWeight = 0;   // 0 = normal, 1 = bold
    bool             italic = false;
    TextAlign        textAlign = TextAlign::Center;
    TextDirection    textDirection = TextDirection::Horizontal;
    double           marginTop = 0.0;
    double           marginRight = 0.0;
    double           marginBottom = 0.0;
    double           marginLeft = 0.0;
    bool             marginPercent = true;
};

// showObject(t1, t2, object: N [, window: W | (A, B, …)]) is declared next to
// Clock, because visibility is a timed track like movePosition.

// One statement the compiler could not reduce: a verb only a plugin's handler
// answers. It becomes one row of the file's event table, and that row is all the
// player will ever know about it -- so everything the handler needs is decided
// here, at parse time.
//
// "When" is the start of the scope the statement was written in (a block's first
// moment, a step's moment, or 0 ms at the top level). A handler verb carries no
// time argument of its own: the language decides when, the plugin decides what.
//
// `payload` is the file's ordinary TLV run, written from the signature the plugin
// declared -- the compiler is the reader of the statement, not the plugin. A text
// argument cannot be interned yet (the string pool belongs to the compiled file),
// so its record carries an index into `texts` and CompileChart patches it.
struct HandlerEvent {
    std::size_t   line = 0;
    double        timeMs = 0.0;
    // Where it stops. Equal to the start for a way that happens at one moment;
    // the end of the scope for a method that runs, because a span has to come from
    // somewhere and the block is the only thing in the language that already says
    // how long something lasts.
    double        endMs = 0.0;
    int           operation = 0;
    // Which block it sat in, so the moment can be resolved once every other
    // statement has been timed. 0 = top level (and therefore 0 ms).
    int           block = 0;
    std::wstring  plugin;
    std::wstring  verb;
    int           versionCode = 0;   // major * 100 + minor, as the file records it
    std::uint8_t  opcode = 0;        // how it is carried out: 1 once / 2 tween / 3 sample / 4 eval
    // …or a plugin method, when <compile=…> named one. The number is not known
    // here: the compiler hands out 0x10 upward while it builds the method table.
    std::wstring  methodPlugin;
    std::wstring  methodName;
    int           methodVersion = 0;
    std::uint8_t  flags = 0;         // the declaration's seek behaviour
    std::uint8_t  targetKind = 0;
    std::uint32_t targetIndex = 0;
    std::vector<std::uint8_t> payload;
    std::vector<std::wstring> texts;   // string arguments, in payload order
};

struct Chart {
    std::wstring sourcePath;
    std::wstring targetTitle;
    double       audioOffsetMs = 0.0;
    double       bpm = 0.0;
    ChartUnits   units = ChartUnits::Milliseconds;
    CoordUnits   coords = CoordUnits::Pixels;
    bool         loop = false;
    double       durationMs = 0.0;   // decided by the master clock
    std::vector<Clock> clocks;       // clocks[0] is the master (number 0)
    // Plugins this chart (and every module it pulled in) declared with #plugin.
    // Copied from the preprocessor: the parser itself never loads anything.
    std::vector<PluginRequirement> plugins;
    // Bytes plugins asked the compiled file to carry (see WmSink::emit_chunk).
    // Still opaque here: the parser only moves them from the host into the Chart.
    std::vector<PluginChunk> pluginChunks;
    std::vector<Group> groups;       // operation groups mentioned by =[group:N]
    std::vector<TransformSegment> transforms;   // transform(…) { … } { … } blocks
    std::vector<ChartWindow> windows;   // createWindow declarations, in file order
    std::vector<ChartColor> colors;     // createColor declarations, in file order
    std::vector<ChartShape> shapes;     // createShape declarations, in file order
    // Shapes that exist only as the two ends of a `parameter: object.shape` span.
    // They are never drawn on their own; their `path` is already resolved.
    std::vector<ChartShape> shapeStates;
    std::vector<ChartObject> objects;   // createObject declarations, in file order
    std::vector<WindowBinding> bindings;   // bindWindow declarations, in file order
    // Statements that became events instead of rows: a handler verb, in the order
    // they were written. The compiler numbers them per file; nothing else sees
    // them, because nothing else can carry them.
    std::vector<HandlerEvent> handlerEvents;

    // Objects borrowed from a module (#define in an included library) get a
    // chart-local number the first time the chart mentions them, which is where
    // they land in `colors` / `shapes` / `windows` / `objects`. The chart owns
    // the numbers; the module only owns the definition.
    std::map<std::wstring, int> moduleSlots;   // "core::purple" -> colour index
    std::map<std::wstring, int> moduleShapes;  // "core::pill" -> shape index

    bool   Empty() const;
    size_t MoveCount() const;
    size_t SizeCount() const;
    size_t ObjectCount() const;
    size_t ShowCount() const;                  // showObject statements
    size_t GroupMemberCount(int group) const;   // statements tagged with this group
    size_t ParamAnimCount() const;
    const Group* FindGroup(int number) const;   // nullptr when the group is unused
    size_t WindowCount() const;
    const ChartWindow* WindowAt(int index) const;   // nullptr when undeclared
    const ChartColor* FindColor(int index) const;     // nullptr when undeclared
    const ChartShape* FindShape(int index) const;     // nullptr when undeclared
    ChartShape*       FindShape(int index);           // ditto, for parse-time edits
    const ChartObject* FindObject(int index) const;   // nullptr when undeclared
    const WindowBinding* FindBinding(int index) const;   // nullptr when unbound
    // Every window index the chart can touch, sorted: declarations, bindings and
    // the targets of each statement. Empty window lists mean the main window 0.
    std::vector<int> NeededWindows() const;
};

// What the chart says about a moment in time. Fields are independent tracks:
// a chart may move the window without ever resizing it, or vice versa.
struct ChartSample {
    bool  hasPosition = false;   // both axes are from one move statement
    platform::Point center{};
    bool  hasSize = false;
    platform::Size  size{};
    // Per-axis values in window-centre px. animateParameter may drive only one
    // of them, so a consumer that needs both should fall back to what it last used.
    bool  hasX = false;
    bool  hasY = false;
    double x = 0.0;
    double y = 0.0;
    // Sub-pixel geometry before the legacy integer fields above were rounded.
    // Compilation stores these so a fixed edge does not acquire whole-pixel
    // jitter from rounding; consumers that need smooth resizing use them.
    bool  hasExactCenter = false;
    double exactCenterX = 0.0;
    double exactCenterY = 0.0;
    bool  hasExactSize = false;
    double exactSizeW = 0.0;
    double exactSizeH = 0.0;
};

// One object as it should be painted at a given moment: the declaration merged
// with whatever animateParameter has done to it so far. Units are still those of
// the declaration (percent or px relative to the showing window).
struct DrawnObject {
    int          index = 0;
    double       layer = -1.0;   // z order inside the stage window
    double       x = 0.0;
    double       y = 0.0;
    double       width = 0.0;
    double       height = 0.0;
    // Per-field units for space=0 (client-relative) rows. In space=1 rows every
    // geometry value is already screen pixels and all four flags are false.
    bool         xPercent = false;
    bool         yPercent = false;
    bool         wPercent = false;
    bool         hPercent = false;
    // 0 = client-relative (x/y/w/h follow the showing window, percent of its
    // client box); 1 = absolute screen pixels already resolved at this instant.
    int          space = 0;
    std::wstring text;
    // Resolved style. `shapeKind` None means "text only"; otherwise the box is
    // filled with `fillPaint` (or the image at `imagePath`).
    int              shapeKind = 0;   // ObjectShapeKind
    double           shapeRadius = 0.0;
    bool             shapeRadiusPercent = true;
    bool             shapeRadiusSet = false;   // round + explicit radius = circle
    // Optional per-object shape box. When unset the painter uses the object box.
    double           shapeWidth = 0.0;
    double           shapeHeight = 0.0;
    bool             shapeWidthPercent = true;
    bool             shapeHeightPercent = true;
    bool             hasShapeWidth = false;
    bool             hasShapeHeight = false;
    // Arbitrary outline (shapeKind == Path), still in 0..1 box space; the painter
    // scales it to the box it is about to fill.
    std::vector<platform::PathOp> shapePath;
    double           degree = 0.0;
    double           centerX = 0.5;
    double           centerY = 0.5;

    // Paints are final: alpha already includes the object's `transparent`.
    int              fillKind = static_cast<int>(FillKind::None);
    ColorPaint       fillPaint;
    ColorPaint       textPaint;   // default = near white
    std::wstring     imagePath;
    int              borderKind = static_cast<int>(BorderKind::None);
    int              borderLine = static_cast<int>(BorderLine::Solid);
    double           borderThick = 1.0;
    bool             borderThickPercent = false;
    ColorPaint       borderPaint;
    std::wstring     fontFamily;
    double           fontSize = 0.0;
    bool             fontSizePercent = false;
    bool             hasFontSize = false;
    int              fontWeight = 0;
    bool             italic = false;
    int              textAlign = static_cast<int>(TextAlign::Center);
    int              textDirection = static_cast<int>(TextDirection::Horizontal);
    double           marginTop = 0.0;
    double           marginRight = 0.0;
    double           marginBottom = 0.0;
    double           marginLeft = 0.0;
    bool             marginPercent = true;
};

// Geometry of one object on the master timeline, in declaration units. The box
// fields are the same geometry already resolved to virtual-screen pixels; they
// are only meaningful when `hasBox` is true (a relative object needs its origin
// to exist at this instant).
struct ObjectGeometry {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
    bool   xPercent = false;   // unit of x/width etc at this instant
    bool   yPercent = false;
    bool   wPercent = false;
    bool   hPercent = false;

    // Animated style state. Geometry above is the unscaled object box; the
    // consumer applies `scale` (and the shape-only box below) when painting.
    double scale = 1.0;
    double degree = 0.0;
    double transparent = 0.0;
    double centerX = 0.5;   // pivot fraction for scale / degree
    double centerY = 0.5;
    double shapeWidth = 0.0;       // unset = object box width
    double shapeHeight = 0.0;      // unset = object box height
    bool   shapeWidthPercent = true;
    bool   shapeHeightPercent = true;
    bool   hasShapeWidth = false;
    bool   hasShapeHeight = false;
    double shapeRadius = 0.0;
    bool   shapeRadiusPercent = true;
    bool   shapeRadiusSet = false;

    // Generator parameters moved by `animateParameter(object[N].shape.<param>)`,
    // in declaration order. Empty means "the shape is drawn as written".
    std::vector<std::pair<std::wstring, double>> genParams;

    // `animateParameter(..., parameter: object.shape)`: the object morphs between
    // two stored shapes, and morphT says where along that run it is. The states
    // live in Chart::shapeStates; morphCache is owned by the segment.
    bool   morphOn = false;
    int    morphA = -1;
    int    morphB = -1;
    double morphT = 0.0;
    shapemorph::Method morphMethod = shapemorph::Method::Auto;
    shapemorph::FieldCache* morphCache = nullptr;

    bool   hasBox = false;
    double boxX = 0.0;      // left edge, screen px
    double boxY = 0.0;
    double boxWidth = 0.0;
    double boxHeight = 0.0;
};

// One object on screen at tMs, already resolved to virtual-screen pixels. Used
// when the object has an explicit coordinate system (screen / window / object).
struct ObjectScreenBox {
    bool   ok = false;
    double x = 0.0;      // left edge, screen px
    double y = 0.0;      // top edge
    double width = 0.0;
    double height = 0.0;
};

// The outline of `shape` at one instant: the generator is re-run with the values
// in `params` (what SampleObject reported at the same time) laid over the ones
// the chart wrote. A literal outline ignores `params` and copies `shape.path`.
// Both playback modes call this, so a moving shape is the same curve everywhere.
bool ShapeOutlineAt(const ChartShape& shape,
                    const std::vector<std::pair<std::wstring, double>>& params,
                    std::vector<platform::PathOp>& out, std::wstring& why);

// The outline an object actually draws at the instant `g` describes: either the
// shape as written with its generator parameters applied, or the blend of the two
// states a `parameter: object.shape` span is running between.
bool ObjectOutlineAt(const Chart& chart, const ObjectGeometry& g, const ChartShape& shape,
                     std::vector<platform::PathOp>& out, std::wstring& why);

// The object's geometry at tMs, with every animateParameter track applied
// (later clocks win, exactly like window parameters).
ObjectGeometry SampleObject(const Chart& chart, double tMs, int objectIndex);

// The object resolved to screen pixels. `ok` is false for a client-relative
// object when its home window cannot be resolved.
ObjectScreenBox ObjectScreenBoxAt(const Chart& chart, double tMs, int objectIndex);

// Which windows show this object at tMs, sorted and deduplicated. Empty means it
// is not on screen right now; an object without showObject is always at home.
std::vector<int> ObjectWindowsAt(const Chart& chart, double tMs, int objectIndex);

// Everything window `windowIndex` should paint at tMs, ascending by index.
std::vector<DrawnObject> ObjectsForWindow(const Chart& chart, double tMs, int windowIndex);

// Parses chart text. `error` receives a message that always carries the 1-based
// line number. Returns false on any structural problem.
bool ParseChartText(const std::wstring& text, Chart& chart, std::wstring& error);

// The whole front end for text already in memory: runs the preprocessor
// (#module / #include / #define / using) against `path` as the entry name, then
// parses the flattened result. Use this when the source did not come from a file.
bool ParseChartSource(const std::wstring& text, const std::wstring& path,
                      Chart& chart, std::wstring& error);

// Reads a file (UTF-8 with or without BOM, or the ANSI code page), then parses it.
// On failure a "<name>.error.txt" file is written next to the chart; on success
// a stale one is removed.
bool LoadChartFile(const std::wstring& path, Chart& chart, std::wstring& error);

// Collects the statements of every clock that exists at timeline position t (ms)
// and lets later clocks override earlier ones. Statements longer than a clock's
// lifetime are simply cut where the clock stops existing.
// windowIndex picks whose geometry to sample: statements only speak for the
// windows they target, so each window gets its own timeline.
ChartSample SampleChart(const Chart& chart, double tMs, int windowIndex = 0);

} // namespace wmove
