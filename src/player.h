#pragma once

#include <memory>
#include <string>
#include <vector>

#include "chart.h"
#include "compiled.h"
#include "cursor.h"
#include "framesource.h"
#include "platform/stage.h"
#include "platform/types.h"
#include "platform/window.h"

namespace wmove {

// One chart window and the real window it was bound to.
struct WindowTarget {
    int               index = 0;                    // createWindow / bindWindow index
    platform::WindowId hwnd = platform::kNoWindow;  // real top-level window
    // The chart said `bindWindow(target: self)`: the player spawns a stage
    // window for this index and destroys it when playback ends.
    bool selfHosted = false;
};

// Plays a chart across its bound windows: every frame is reached at its exact
// time, each window's centre follows the curve written for it. Windows that are
// not bound are simply not driven; the chart keeps whatever it says about them.
//
// The player owns no timer: the host loop calls Tick() once per displayed
// frame (right after platform::WaitForFrame()), and position comes from a
// monotonic clock. The player knows nothing about the OS: windows go through
// platform::, painting through platform::Stage and platform::Canvas.
// Stacking order of chart windows, bottom first: a bigger layer sits higher,
// and for equal layers the smaller index sits higher (that is the order the
// score asks for). Indices whose window is not declared count as layer 0.
std::vector<int> StackOrder(const Chart& chart, const std::vector<int>& indices);

class WindowPlayer {
public:
    // Defined in the .cpp, where the stage painter is a complete type.
    WindowPlayer();
    ~WindowPlayer();
    WindowPlayer(const WindowPlayer&) = delete;
    WindowPlayer& operator=(const WindowPlayer&) = delete;
    // `keepAbove` is a window the chart's windows must stay under (the control
    // panel, so the panel does not disappear behind them); kNoWindow means "no
    // ceiling", and the top of the stack goes to the top of the desktop.
    bool Start(const Chart* chart, const std::vector<WindowTarget>& targets,
               double speedScale = 1.0,
               platform::WindowId keepAbove = platform::kNoWindow);
    // Compiled form: the chart has already been resolved into a table, so a
    // frame is a lookup instead of curve evaluation. The player keeps a copy.
    bool Start(const CompiledChart& chart, const std::vector<WindowTarget>& targets,
               double speedScale = 1.0,
               platform::WindowId keepAbove = platform::kNoWindow);
    void Stop();

    bool Active() const { return source_ != nullptr; }
    // Pause freezes the clock where it is; Resume continues from that instant
    // instead of restarting the score. Stop is still the one that rewinds.
    bool Paused() const { return paused_; }
    void Pause();
    void Resume();
    // Jump the timeline to an absolute millisecond, playing or paused.
    void Seek(double ms);
    void Tick();

    double PositionMs() const;
    double DurationMs() const { return duration_; }
    double SpeedScale() const { return speed_; }
    void SetSpeedScale(double scale);

    bool Looping() const { return loop_; }

    // The first thing that went wrong at playback and stopped it, already
    // formatted as a RUN30xx line. Empty while the run is clean.
    const std::wstring& RuntimeError() const { return runError_; }

    size_t BoundCount() const { return wins_.size(); }

private:
    struct StageHost;

    struct WindowState {
        int                        index = 0;
        platform::WindowId         hwnd = platform::kNoWindow;
        // Declared in this order so destruction removes the stage before the
        // painter it points at.
        std::unique_ptr<StageHost>          host;
        std::unique_ptr<platform::Stage>    stage;
        int  curW = 0;
        int  curH = 0;
        bool hasApplied = false;
        int  lastX = 0;
        int  lastY = 0;
        int  lastW = 0;
        int  lastH = 0;
        bool lastSized = false;
    };

    bool   Begin(const std::vector<WindowTarget>& targets, double speedScale,
                 platform::WindowId keepAbove);
    // Folds what handlers wrote this frame into writes_: last value wins per
    // (window, property), so a handler that writes every frame does not grow the
    // list without bound. Returns false -- with runError_ filled -- when a write
    // has nowhere to land.
    bool   FoldWrites();
    bool   InitialRect(int windowIndex, platform::Rect& out) const;
    double LayerOf(int windowIndex) const;
    ChartSample SampleAt(double positionMs, int windowIndex) const;
    // Everything chart window `index` should paint at this instant (objects and
    // their animateParameter values), in ascending object index.
    std::vector<DrawnObject> ObjectsAt(double positionMs, int windowIndex) const;
    void   Apply(double positionMs);
    // Places every window at `positionMs` with what is already in hand. The
    // cursor has stepped this instant by the time it is called -- by Apply when
    // time moved, by Seek right after its own rebuild -- so a seek must not walk
    // the table a second time: that would drive every running span twice for the
    // same `nowMs`.
    void   Draw(double positionMs);
    void   ApplyTo(WindowState& st, double positionMs);
    // Refresh the objects painted inside the player-made stage windows. Static
    // objects compare equal every frame, so only real changes repaint.
    void   ApplyObjects(double positionMs);
    bool   HasObjects() const;
    // Push the real windows into the chart's stacking order. Cheap no-op while
    // the order is already in place.
    void   ApplyZOrder(bool force);
    double RealPositionMs() const;
    double AudioOffsetMs() const;

    // The mode the player is running right now. Program mode wraps the Chart the
    // caller still owns; table mode wraps compiledStore_, which the player keeps a
    // copy of so a .wmb does not depend on whoever loaded it.
    std::unique_ptr<FrameSource> source_;
    CompiledChart         compiledStore_;
    EventCursor           cursor_;
    CursorOutcome         cursorOutcome_;
    // What handlers have written so far, one value per (window, property). The
    // ABI says a write lasts for the rest of the session, so the list survives
    // frames and a seek; Start clears it with everything else.
    std::vector<NumberEmit> writes_;
    std::wstring          runError_;
    std::vector<WindowState> wins_;
    double                startSeconds_ = 0.0;
    double                speed_ = 1.0;
    double                duration_ = 0.0;
    bool                  loop_ = false;
    bool                  paused_ = false;
    double                pausedMs_ = 0.0;
    std::vector<int>      zApplied_;   // last stacking order pushed, bottom first
    platform::WindowId    keepAbove_ = platform::kNoWindow;
};

} // namespace wmove