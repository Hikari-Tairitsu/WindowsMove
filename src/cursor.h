#pragma once

#include <string>
#include <vector>

#include "compiled.h"

namespace wmove {

// One scalar a handler wrote during a call: `out.emit_number(L"rotation", 15.0)`
// against the event's target. Collected by the cursor and handed back with the
// outcome -- injecting it into the picture is the player's business, not the
// cursor's, because only the player knows what is on screen.
struct NumberEmit {
    std::uint8_t   targetKind = 0;   // EventTargetKind of the event that wrote it
    std::uint32_t  targetIndex = 0;
    std::wstring   property;
    double         value = 0.0;
};

// What a window can be told to do by a handler: the four numbers a sample row
// carries, in pixels (centre and size), because that is the unit the rest of the
// playback path speaks. A name outside this list has nowhere to land, and the
// player says so rather than dropping it.
bool WindowPropertyKnown(const std::wstring& property);

// Turns what handlers wrote this frame into changes on one window's sample,
// exactly as if a sample row had carried them. Returns the first property name
// it could not place (empty when everything landed).
std::wstring ApplyWindowWrites(const std::vector<NumberEmit>& writes, int window,
                               ChartSample& sample);

// What one Advance() or Seek() did, or why it stopped. `code` is empty when the
// run was clean; otherwise it is a RUN30xx from the kernel's table, already
// formatted with its reason in `text`.
struct CursorOutcome {
    bool                   ok = true;
    std::wstring           code;
    std::wstring           text;
    int                    called = 0;    // plugin handlers reached
    int                    failed = 0;    // of those, how many returned 0
    // True when this step rebuilt the table instead of walking forward. The host
    // uses it to forget what the previous playhead had written: a rebuild is not
    // a replay, and a value from an event the rebuild suppressed -- or from one
    // that has not happened yet at the new moment -- must not stay on screen.
    bool                   rebuilt = false;
    std::vector<NumberEmit> emitted;
};

// The event table's cursor: the only authority on *who* wakes up *when*.
//
// The table is sorted at compile time (time, then the compiler's dependency
// order), so advancing is a walk, not a search. Each row is dispatched by its
// opcode -- and only by its opcode, because that is the field that says how an
// action is carried out:
//
//   once    run it now (kernel verbs through a switch, plugin verbs by calling
//           the bound handler)
//   tween   the row carries the endpoints; interpolation is the player's, so the
//           cursor only steps over it after marking the span
//   sample  the rows are already in the sample table; SampleAt reads them, so
//           the cursor has nothing to execute
//   eval    recompute at every t; there is no evaluator yet, so this is stepped
//           over the same way
//   0x10+   a method: the row's number names a plugin's driver, called once per
//           frame while the playhead is inside [timeMs, endMs). Nothing is
//           written at the moment it starts -- the frame that crosses the start
//           is already inside the span, so the first call happens then.
//
// Seek is not "advance backwards". The table says how each action behaves when
// the playhead has to be rebuilt (EventFlags): pure actions are skipped, because
// any t recomputes them; stateful ones are replayed from the start in file order;
// external ones are suppressed, because seeking must not repeat a side effect the
// world has already seen.
class EventCursor {
public:
    // The chart must outlive the cursor. Events are assumed sorted; Advance
    // reports RUN3001 rather than trusting it.
    void   Bind(const CompiledChart* chart);
    void   Reset();

    // Walk forward to `positionMs`. Going backwards is a seek: the same call
    // handles it, so the host does not have to know which one it is doing.
    bool   Advance(double positionMs, CursorOutcome& out);
    // Rebuild as if playback had just arrived at `positionMs`.
    bool   Seek(double positionMs, CursorOutcome& out);

    std::size_t Index() const { return index_; }
    std::size_t Count() const { return chart_ != nullptr ? chart_->events.size() : 0; }
    bool        AtEnd() const { return chart_ == nullptr || index_ >= chart_->events.size(); }
    double      LastMs() const { return lastMs_; }

private:
    bool   Walk(double positionMs, bool rebuild, CursorOutcome& out);
    bool   Fire(const CompiledEvent& ev, double nowMs, bool rebuild, CursorOutcome& out);
    bool   FireById(std::uint32_t id, double nowMs, bool rebuild, CursorOutcome& out,
                    int depth);
    // One call into a plugin, whether it is the handler of a `once` event or the
    // driver of a span. Shared so the clock, the sink and the failure report read
    // the same for both -- a method is not a second kind of plugin call, it is the
    // same call asked again a frame later.
    bool   Deliver(const CompiledEvent& ev, double nowMs, WmHandlerFn fn, void* user,
                   const std::wstring& plugin, const std::wstring& name, bool isMethod,
                   CursorOutcome& out);
    // Drives every span the playhead is still inside, this frame.
    bool   DriveActive(double positionMs, CursorOutcome& out);

    const CompiledChart* chart_ = nullptr;
    std::size_t          index_ = 0;
    double               lastMs_ = 0.0;
    // Rows the playhead is inside of: indices into chart_->events, in table order,
    // added when the walk crosses their start and dropped once it reaches their
    // end. Only span events (a plugin method today) ever enter it.
    std::vector<std::size_t> active_;
};

}  // namespace wmove