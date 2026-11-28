#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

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
    int32_t x = 0;       // window centre x, when kSamplePosition / kSampleX
    int32_t y = 0;       // window centre y, when kSamplePosition / kSampleY
    int32_t w = 0;       // size, when kSampleSize
    int32_t h = 0;
};

// A text object owned by one compiled window (see ChartObject). Coordinates are
// host-relative: percent means a fraction of the window's client rect, px means
// pixels from its top-left corner. Kept as doubles because the host window is
// resized every frame and the text has to follow it.
struct CompiledObject {
    int          index = 0;
    double       x = 0.0;
    double       y = 0.0;
    double       width = 0.0;
    double       height = 0.0;
    bool         percent = false;
    std::wstring text;
};

struct CompiledWindow {
    int index = 0;
    double layer = 0.0;
    bool hasRect = false;   // addWindow declared its initial geometry
    RECT rect{};
    std::wstring bindingTitle;   // bindWindow target (empty = none)
    bool bindingExact = false;
    bool bindingSelf = false;    // bindWindow asked the player to spawn this window
    std::vector<CompiledObject> objects;   // addObject, ascending index
};

struct CompiledChart {
    double durationMs = 0.0;
    double stepMs = 4.0;       // table resolution
    bool loop = false;
    int units = 0;             // ChartUnits as stored by the parser, display only
    int coords = 0;            // CoordUnits, display only
    int moves = 0;
    int sizes = 0;
    int clocks = 0;
    int params = 0;
    int objects = 0;
    std::wstring targetTitle;
    std::vector<CompiledWindow> windows;
    std::vector<std::vector<CompiledSample>> samples;   // one row per window

    bool Empty() const { return windows.empty() || durationMs <= 0.0; }
    int SlotOf(int windowIndex) const;
    const CompiledWindow* FindWindow(int windowIndex) const;
};

// Resolve the whole timeline. `stepMs` is the table resolution (default 4 ms,
// i.e. 250 rows per second per window).
CompiledChart CompileChart(const Chart& chart, double stepMs = 4.0);

// Binary round trip for the compiled table (".wmb").
bool SaveCompiled(const CompiledChart& chart, const std::wstring& path, std::wstring& error);
bool LoadCompiled(const std::wstring& path, CompiledChart& chart, std::wstring& error);

// Playback-side lookup: nearest row, linearly interpolated when both sides say
// the same kind of thing. `ms` is master time, already clamped / looped.
ChartSample SampleCompiled(const CompiledChart& chart, double ms, int windowIndex);

// Layer lookup, shared with the player's z-order pass.
double CompiledLayerOf(const CompiledChart& chart, int windowIndex);

} // namespace wmove
