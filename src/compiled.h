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

// v16: one row of the event table. A row answers three questions and nothing
// else:
//
//   timeMs   when
//   action   what happens, to which target, with which arguments
//   opcode   how it is carried out: land at once, interpolate, read rows, evaluate
//
// The split matters because "what" and "how" used to share one number, and the
// two are decided in different places: the statement picks the action, the chart
// picks the opcode with <compile=...>, and a plugin only ever knows about the
// former. `id` is stable across compiles because it doubles as the salt of every
// random draw the event makes (`R(seed, id, n)`); renumbering it would change a
// chart's animation.
//
// v17 says the content out loud instead of burying it in the payload. A kernel
// event now names the parameter it writes (`property`) and, when rows back it,
// the two rows it means (`rowFrom`, `rowTo`). Before this, "which parameter, from
// which row to which row" was three i32s inside an opaque TLV blob -- the player
// had to parse a payload to learn what it was about to do, and every kernel verb
// that grew an argument grew a parser. The payload is now what its name says:
// the plugin's private bytes.
struct CompiledEvent {
    std::uint32_t id = 0;          // 1-based, unique in the file, 0 = none
    std::uint16_t action = 0;      // KernelAction, or 0x0100+ for a plugin
    std::uint8_t  opcode = 0;      // EventOpcode: how the action is carried out
    std::uint8_t  flags = 0;       // EventFlags below
    std::uint8_t  targetKind = 0;  // EventTargetKind below
    double        timeMs = 0.0;    // master timeline, absolute
    std::uint32_t targetIndex = 0;  // row of the table targetKind names
    std::uint32_t property = 0;     // which parameter this writes (see SampleProperty)
    std::uint32_t rowFrom = 0;      // first sample row it owns, 0 when no rows
    std::uint32_t rowTo = 0;        // last sample row it owns
    std::uint32_t payload = 0;      // offset into CompiledChart::payloadPool
    std::uint32_t payloadLen = 0;   // 0 = no arguments
    // v18: where it stops. Equal to timeMs for a way of being carried out that
    // happens at one moment. A span is what makes a per-frame method possible at
    // all: without it the player knows when to start and never when to stop, and
    // a plugin method would either run forever or guess.
    double        endMs = 0.0;
};

// How an action is carried out. This is what <compile=...> sets; it says nothing
// about what the event does. once is the fallback for everything the other three
// cannot express -- a window appearing, a clock being set, a call being dispatched.
enum EventOpcode : int {
    kOpkNone = 0,
    kOpkOnce = 1,     // land at the moment, no duration
    kOpkTween = 2,    // start and end only; the player interpolates
    kOpkSample = 3,   // the rows are baked; the player reads the table
    kOpkEval = 4,     // no rows, no endpoints: recompute at every t
};

// Where a method number the kernel did not write starts. 1..4 above are the
// kernel's own ways and keep those numbers forever, because files already say so;
// 0x10 upward are handed out per file to the plugin methods that file reaches,
// and a file that carries one says which plugin in its method table.
constexpr std::uint8_t kOpkPluginBase = 0x10;
constexpr std::uint8_t kOpkPluginLast = 0xFF;

// What an event does to the timeline. pure and stateful are exclusive: the first
// can be recomputed at any t, the second has to be replayed to get there.
// external may ride on either -- it means the event touches the world outside
// the kernel, so a seek rebuilds the state but does not live through the action.
enum EventFlags : int {
    kEventPure = 1,
    kEventStateful = 2,
    kEventExternal = 4,
};

enum EventTargetKind : int {
    kTargetNone = 0,
    kTargetWindow = 1,
    kTargetObject = 2,
    kTargetShape = 3,
    kTargetColor = 4,
    kTargetStage = 5,
    kTargetClock = 6,
    kTargetEvent = 7,   // targetIndex is another event's id (`call`)
};

// Which parameter a `set` event writes. Position and size are separate spans in
// the score and separate flags in a sample row, so they stay separate here; a
// reader that has the event does not need to parse anything to know which half
// of a window it is about. Object parameters take their own numbers from the same
// space (the object table's parameter index plus a base), which is why this is a
// plain integer rather than an enum-only field.
enum SampleProperty : int {
    kSamplePropNone = 0,
    kSamplePropPosition = 1,
    kSamplePropSize = 2,
    kSamplePropObjectBase = 0x1000,
};

// The kernel's own actions. The numbering is fixed and the gaps are deliberate:
// a plugin's actions start at kActPluginBase, so a new kernel verb never moves an
// installed plugin's number. Note what is *not* here: the way an action is
// carried out lives in EventOpcode, so "set now" and "set over 500 ms" are the
// same action with different opcodes rather than two verbs.
enum KernelAction : int {
    kActNone = 0x0000,
    kActSet = 0x0001,     // write a parameter (position, size, object, colour)
    kActSpawn = 0x0002,   // a window or object starts existing
    kActRemove = 0x0003,  // it stops existing
    kActShow = 0x0004,
    kActHide = 0x0005,
    kActStage = 0x0006,
    kActClock = 0x0007,   // clock parameters (bpm and the like)
    kActCall = 0x0008,    // dispatch another event by id
    kActNop = 0x0009,
    kActPluginBase = 0x0100,
};

// One binding of the file's handler table: the action number the file uses, and
// who answers it. Resolved to a function pointer at load time, so playback never
// looks a name up.
//
// The number belongs to the file, not to the plugin: `AssignHandlers` hands out
// 0x0100 upward while the chart is being compiled, and that decision is written
// down. Two charts may give one verb different numbers; neither cares, because
// each carries its own table.
struct CompiledHandler {
    std::uint16_t action = 0;
    std::wstring  plugin;
    std::wstring  verb;
    int           version = 0;   // plugin version the compile used
};

// One handler a chart reaches, in the order the statements reach it. The compile
// pass fills this while walking the preprocessed text; nothing else may reorder it.
struct HandlerUse {
    std::wstring plugin;
    std::wstring verb;
    int          version = 0;
};

// Hands out plugin opcodes for one file: 0x0100, 0x0101, ... in first-use order,
// which is what makes one chart compile to the same bytes twice. Asking again for
// the same (plugin, verb) returns the number already given -- a verb on ten lines
// costs one row.
//
// Fails when the space runs out (65279 verbs in one chart, which means the chart
// is generated and something has gone wrong upstream) and reports `WM6012`.
bool AssignHandlers(const std::vector<HandlerUse>& uses,
                    std::vector<CompiledHandler>& table, std::wstring& error);

// One row of the file's method table: a method number the events carry, and who
// answers it. The number is the compiler's, handed out 0x10 upward in first-use
// order -- 1..4 belong to the kernel's own four ways and are never written here.
struct CompiledMethod {
    std::uint8_t code = 0;
    std::wstring plugin;
    std::wstring name;
    int          version = 0;
};

// One method a chart reaches, in the order the statements reach it.
struct MethodUse {
    std::wstring plugin;
    std::wstring name;
    int          version = 0;
};

// The same bargain as AssignHandlers, for the other half of "how": 0x10, 0x11, …
// in first-use order, one row per (plugin, method). Fails with `WM6013` when a
// chart asks for more than 240 methods, which is a generated chart too.
bool AssignMethods(const std::vector<MethodUse>& uses,
                   std::vector<CompiledMethod>& table, std::wstring& error);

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
    // v15: how the timeline is played back. 0 = bake: the sample tables below are
    // the authority and events only add what samples cannot say. 1 = live: the
    // tables may be missing and `eval`/`tween` events carry everything, to be
    // evaluated while playing. v16 only ever writes 0; the field is here so a
    // later version can add the evaluator without touching the layout again.
    int  mode = 0;
    // v15: where the per-session random seed comes from. 0 = generated once when
    // playback starts, 1 = fixed by the chart (seedValue), which is what makes a
    // bake reproducible.
    int  seedMode = 0;
    std::uint64_t seedValue = 0;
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

    // v15: the instruction layer. Ascending by timeMs, ties already broken at
    // compile time -- a compiled file carries no dependency edges, because the
    // sort that resolved them happened before it was written.
    std::vector<CompiledEvent>   events;
    std::vector<std::uint8_t>    payloadPool;   // the events' arguments, TLV
    std::vector<std::wstring>    stringPool;    // expressions and names, by offset
    std::vector<CompiledHandler> handlers;      // plugin opcodes this file uses
    std::vector<CompiledMethod>  methods;       // v18: ways this file carries events out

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
