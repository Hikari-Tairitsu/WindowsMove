#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <string>
#include <vector>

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

const wchar_t* UnitsName(ChartUnits units);
const wchar_t* CoordUnitsName(CoordUnits units);

// Easing applied to a whole operation group (=<group:N>).
// Every family has in / out / inout; the bare name means inout.
enum class GroupMod {
    None,           // linear
    SineIn, SineOut, SineInOut,
    QuadIn, QuadOut, QuadInOut,
    CubicIn, CubicOut, CubicInOut,
    QuartIn, QuartOut, QuartInOut,
    QuintIn, QuintOut, QuintInOut,
    ExpoIn, ExpoOut, ExpoInOut,
    CircIn, CircOut, CircInOut,
    BackIn, BackOut, BackInOut,
    ElasticIn, ElasticOut, ElasticInOut,
    BounceIn, BounceOut, BounceInOut,
};

// Chart syntax name of a mod, e.g. "sine", "cubic-out", "back". Empty for None.
const char* GroupModName(GroupMod mod);

// One operation group: statements tagged with =<group:N>. The group carries a
// timeline of its own on the master clock: easing is applied once over
// [startMs, endMs) and every member is looked up at the eased time, so members
// of different lengths still move as one gesture. Without an explicit range the
// group spans the union of its members.
struct Group {
    int      number = 0;
    size_t   line = 0;
    GroupMod mod = GroupMod::None;
    bool     hasRange = false;   // written as =<group:N, t1, t2>
    double   startMs = 0.0;      // master timeline
    double   endMs = 0.0;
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
    int               group = 0;     // =<group:N> it belongs to, 0 = none
    std::vector<int>  windows;  // <window=(A,B,…)> targets; empty = not specified
    int               reference = -1;  // <reference=N>: local frame, -1 = absolute
    std::vector<POINT> points;  // >= 2
};

// controlSize(t1, t2, w0,h0, w1,h1): over [t1, t2] the window size eases
// linearly from the first pair to the second.
struct SizeSegment {
    size_t line = 0;
    double startMs = 0.0;   // local to the owning clock
    double endMs = 0.0;
    double masterStartMs = 0.0;  // same span on the master clock
    double masterEndMs = 0.0;
    int    group = 0;       // =<group:N> it belongs to, 0 = none
    std::vector<int> windows;   // <window=(A,B,…)> targets; empty = not specified
    int    reference = -1;      // <reference=N>: sizes scale with window N, -1 = absolute
    SIZE   from{};
    SIZE   to{};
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
    int              window = 0;
    WindowParamProp  prop = WindowParamProp::X;
    int              reference = -1;  // <reference=N>: coordinates in window N's frame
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

// One timer. Clock 0 is the master: it starts at 0, runs the whole chart and its
// parameters are the baseline. Sub clocks are introduced by addClock and get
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
};

// addWindow(index: N, x: …, y: …, width: …, height: …, layer: …)
// A window that the chart may drive, declared with its initial geometry and its
// layer (a float z axis: bigger layer draws on top; equal layers are ordered by
// index, smaller index on top). Units follow CoordUnits.
struct ChartWindow {
    int    index = 0;     // 1..255, unique within the chart
    size_t line = 0;
    LONG   x = 0;         // initial left edge (px, already converted)
    LONG   y = 0;         // initial top edge
    double width = 0.0;   // initial size (px, already converted)
    double height = 0.0;
    double layer = 0.0;   // z axis, may be negative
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

// addObject(index: N, window: W, x: …, y: …, width: …, height: …, text: "…")
// A text object drawn inside a chart window's client area (only self-generated
// stage windows can show it — a borrowed desktop window belongs to another
// process and cannot be painted into). Coordinates and sizes follow CoordUnits:
// percent means a fraction of the host window's client rectangle, px means
// pixels from its top-left corner. Several objects in one window are painted in
// ascending index order.
struct ChartObject {
    int          index = 0;
    int          window = 0;   // host chart window (addWindow index)
    size_t       line = 0;
    double       x = 0.0;      // left edge (fraction of the host, or px)
    double       y = 0.0;      // top edge
    double       width = 0.0;
    double       height = 0.0;
    bool         percent = false;   // how x/y/w/h should be read
    std::wstring text;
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
    std::vector<Group> groups;       // operation groups mentioned by =<group:N>
    std::vector<ChartWindow> windows;   // addWindow declarations, in file order
    std::vector<ChartObject> objects;   // addObject declarations, in file order
    std::vector<WindowBinding> bindings;   // bindWindow declarations, in file order

    bool   Empty() const;
    size_t MoveCount() const;
    size_t SizeCount() const;
    size_t ObjectCount() const;
    size_t ObjectsOf(int windowIndex) const;   // objects hosted by one window
    size_t GroupMemberCount(int group) const;   // statements tagged with this group
    size_t ParamAnimCount() const;
    const Group* FindGroup(int number) const;   // nullptr when the group is unused
    size_t WindowCount() const;
    const ChartWindow* FindWindow(int index) const;   // nullptr when undeclared
    const WindowBinding* FindBinding(int index) const;   // nullptr when unbound
    // Every window index the chart can touch, sorted: declarations, bindings and
    // the targets of each statement. Empty window lists mean the main window 0.
    std::vector<int> NeededWindows() const;
};

// What the chart says about a moment in time. Fields are independent tracks:
// a chart may move the window without ever resizing it, or vice versa.
struct ChartSample {
    bool  hasPosition = false;   // both axes are from one move statement
    POINT center{};
    bool  hasSize = false;
    SIZE  size{};
    // Per-axis values in window-centre px. animateParameter may drive only one
    // of them, so a consumer that needs both should fall back to what it last used.
    bool  hasX = false;
    bool  hasY = false;
    double x = 0.0;
    double y = 0.0;
};

// Parses chart text. `error` receives a message that always carries the 1-based
// line number. Returns false on any structural problem.
bool ParseChartText(const std::wstring& text, Chart& chart, std::wstring& error);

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
