#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "chart.h"

namespace wmove {

// A chart, resolved once and stored as a table: the "machine code" the player
// runs. Text parsing, curve evaluation, easing and clock mapping all happen at
// compile time, so playback is a lookup plus linear interpolation and never
// touches the score again.

// Sample flag bits (the same meanings as ChartSample).
enum CompiledFlags : int {
    kSamplePosition = 1,
    kSampleSize = 2,
    kSampleX = 4,
    kSampleY = 8,
};

struct CompiledSample {
    int32_t flags = 0;   // bit mask above; 0 = this window says nothing here
    double  x = 0.0;     // window centre x, when kSamplePosition / kSampleX
    double  y = 0.0;     // window centre y, when kSamplePosition / kSampleY
    double  w = 0.0;     // size, when kSampleSize
    double  h = 0.0;
};

// A visibility span baked from showObject, on the master timeline.
struct CompiledShow {
    double           startMs = 0.0;
    double           endMs = 0.0;
    std::vector<int> windows;   // empty = the object's default window
};

// One row of an object's animation: absolute geometry in declaration units
// (percent stays percent, px stays px), so playback is pure interpolation.
// v9 rows also carry the animated style state.
struct CompiledObjectSample {
    double x = 0.0;
    double y = 0.0;
    double w = 0.0;
    double h = 0.0;
    bool   hasStyle = false;
    double degree = 0.0;
    double transparent = 0.0;
    double shapeWidth = 0.0;      // already scaled, same unit as the object
    double shapeHeight = 0.0;     // already scaled
    double shapeRadius = 0.0;     // already scaled for px radii
};

// A reusable colour of the score (see ChartColor). The object table stores only
// the index, so a later gradient extension can grow this row into stops without
// changing every object.
struct CompiledColor {
    int index = 0;
    int r = 255;
    int g = 255;
    int b = 255;
    int a = 255;
    // v10: gradients. Pure colours keep r/g/b/a authoritative.
    int kind = 0;   // ColorKind
    double direction = 0.0;
    double controlX = 0.5;
    double controlY = 0.5;
    std::vector<ColorStop> stops;
};

// v12: one baked sample of a parametric shape whose parameters move. `topology`
// hashes the command sequence (count and kinds), so playback only interpolates
// between keys that share it -- vertex by vertex -- and holds the previous key
// otherwise, because half of a five-pointed star is not a shape.
struct ShapeKey {
    double                        timeMs = 0.0;   // master ms
    std::uint64_t                 topology = 0;
    // Arriving at this key is a cut: hold the previous shape until timeMs, then
    // jump. Set where the command sequence changes kind and where an animated
    // track starts or ends -- the two places program mode does not slide either.
    bool                          hardCut = false;
    std::vector<platform::PathOp> ops;            // 0..1 box space
};

// A reusable shape (see ChartShape). Radius is kept symbolic because it may be
// a fraction of the object box; the painter resolves it per object.
// v11: `path` carries an arbitrary outline (kind 4) in 0..1 box space, so one
// table entry serves every object that borrows it.
// v12: `track` is non-empty when a generator parameter is animated; `path` then
// holds the outline at t=0 and the track is the authority.
struct CompiledShape {
    int index = 0;
    int kind = 1;              // ObjectShapeKind
    double radius = 0.0;
    bool radiusPercent = true;
    std::vector<platform::PathOp> path;
    std::vector<ShapeKey> track;
};

// A display object of the score (see ChartObject). It belongs to the chart, not
// to a window: `window` is just where it is shown by default. `samples` is empty
// for a static object and otherwise has one row per stepMs plus the exact end.
struct CompiledObject {
    int          index = 0;
    int          window = 0;
    bool         xPercent = false;
    bool         yPercent = false;
    bool         wPercent = false;
    bool         hPercent = false;
    // 0 = declaration units relative to the showing window's client box;
    // 1 = screen pixels, already resolved (window / object relative objects
    // depend on other things moving, so they are baked per row).
    int          space = 0;
    double       x = 0.0;      // base geometry, declaration units (or px when space=1)
    double       y = 0.0;
    double       width = 0.0;
    double       height = 0.0;
    std::wstring text;
    // Style: -1 = default. `shapeKind` is resolved from createShape or an inline
    // keyword at compile time, with the object's optional radius override.
    int          color = -1;       // index into CompiledChart::colors
    int          textColor = -1;    // -1 = derive from color / default
    int          shapeKind = 0;    // ObjectShapeKind; 0 = no fill
    double       shapeRadius = 0.0;
    bool         shapeRadiusPercent = true;
    bool         shapeRadiusSet = false;
    // v11: which createShape supplied the outline (kind 4). -1 = none, i.e. a
    // basic rectangle / round / rounded that lives entirely in the fields above.
    int          shapeSlot = -1;
    double       transparent = 0.0;
    double       degree = 0.0;
    double       scale = 1.0;
    double       shapeWidth = 0.0;
    double       shapeHeight = 0.0;
    bool         shapeWidthPercent = true;
    bool         shapeHeightPercent = true;
    bool         hasShapeWidth = false;
    bool         hasShapeHeight = false;
    std::vector<CompiledShow> shows;
    std::vector<CompiledObjectSample> samples;

    // v10 grouped-syntax style. Legacy tables leave these at their defaults.
    double       layer = -1.0;
    double       anchorX = 0.0;
    double       anchorY = 0.0;
    double       centerX = 0.5;
    double       centerY = 0.5;
    int          fillKind = -1;   // FillKind
    std::wstring imagePath;
    int          borderKind = 0;
    int          borderLine = 0;
    int          borderColor = -1;
    double       borderThick = 1.0;
    bool         borderThickPercent = false;
    std::wstring fontFamily;
    double       fontSize = 0.0;
    bool         fontSizePercent = false;
    bool         hasFontSize = false;
    int          fontWeight = 0;
    bool         italic = false;
    int          textAlign = 1;
    int          textDirection = 0;
    double       marginTop = 0.0;
    double       marginRight = 0.0;
    double       marginBottom = 0.0;
    double       marginLeft = 0.0;
    bool         marginPercent = true;
};

struct CompiledWindow {
    int index = 0;
    double layer = 0.0;
    bool hasRect = false;   // createWindow declared its initial geometry
    platform::Rect rect{};
    std::wstring bindingTitle;   // bindWindow target (empty = none)
    bool bindingExact = false;
    bool bindingSelf = false;    // bindWindow asked the player to spawn this window
};

// One entry of the plugin manifest recorded in a ".wmb" (v13). A compiled file
// must stand on its own, so it carries the manifest rather than re-reading the
// text score: the player needs to know what it has to load before it can paint.
struct CompiledPlugin {
    std::wstring name;
    std::wstring version;      // exactly as written after the name, may be empty
    int abi = 0;               // ABI the compile used, 0 = built in / not loaded
    std::wstring fingerprint;  // of what the plugin contributed, empty when none
    // The plugin's own bytes, in the order the bake emitted them. The kernel
    // stores and carries them verbatim; only the plugin can read them back.
    std::vector<PluginChunk> chunks;
};

struct CompiledChart {
    double durationMs = 0.0;
    // Table resolution, and the kernel's decision alone. 4 ms is the convention
    // (250 rows per second); a chart may ask for 8 or 16 to trade size for
    // smoothness, and that is the only say anyone gets. A plugin can never
    // dictate precision: it hands over geometry, text or bytes, and if it hands
    // over a curve the kernel is the one that turns it into rows, at this step.
    // Bundling a sampler into the player would put the same curve at two
    // different precisions depending on who produced it, which is exactly the
    // kind of quiet inconsistency playback must not have.
    double stepMs = 4.0;       // table resolution
    bool subpixelSamples = false;   // v7 rows carry fractional centre/size
    bool loop = false;
    int units = 0;             // ChartUnits as stored by the parser, display only
    int coords = 0;            // CoordUnits, display only
    int moves = 0;
    int sizes = 0;
    int clocks = 0;
    int params = 0;
    int objects = 0;
    int shows = 0;
    std::wstring targetTitle;
    std::vector<CompiledWindow> windows;
    std::vector<CompiledColor> colors;
    std::vector<CompiledShape> shapes;
    std::vector<CompiledObject> objectTable;            // ascending index
    std::vector<std::vector<CompiledSample>> samples;   // one row per window
    std::vector<CompiledPlugin> plugins;                // v13 manifest, in chart order

    bool Empty() const { return windows.empty() || durationMs <= 0.0; }
    int SlotOf(int windowIndex) const;
    const CompiledWindow* WindowAt(int windowIndex) const;
    const CompiledShape* FindShape(int index) const;   // nullptr when absent
};

// Resolve the whole timeline. `stepMs` is the table resolution (default 4 ms,
// i.e. 250 rows per second per window).
//
// This is the single place the number lives. `kDefaultStepMs` is what a plugin is
// told when it asks the kernel how finely a table is sampled (WmRequest::stepMs):
// the kernel decides it, the plugin never does.
constexpr double kDefaultStepMs = 4.0;
CompiledChart CompileChart(const Chart& chart, double stepMs = kDefaultStepMs);

// Binary round trip for the compiled table (".wmb").
bool SaveCompiled(const CompiledChart& chart, const std::wstring& path, std::wstring& error);
bool LoadCompiled(const std::wstring& path, CompiledChart& chart, std::wstring& error);

// Playback-side lookup: nearest row, linearly interpolated when both sides say
// the same kind of thing. `ms` is master time, already clamped / looped.
ChartSample SampleCompiled(const CompiledChart& chart, double ms, int windowIndex);

// Everything window `windowIndex` should paint at ms, ascending by index.
std::vector<DrawnObject> ObjectsForWindow(const CompiledChart& chart, double ms,
                                          int windowIndex);

// Layer lookup, shared with the player's z-order pass.
double CompiledLayerOf(const CompiledChart& chart, int windowIndex);

} // namespace wmove
