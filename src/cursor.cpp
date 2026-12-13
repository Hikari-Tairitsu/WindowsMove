#include "cursor.h"

#include <cmath>
#include <cstdint>

#include "plugins.h"

namespace wmove {

namespace {

// Tolerance for "this row is due". Events carry absolute milliseconds as f64, and
// a frame lands wherever the clock says, so a row must not be skipped because the
// playhead came in 1e-9 short of it.
constexpr double kDueSlack = 1e-6;

// What a handler writes through `WmOut::emit_number`. The cursor collects, the
// player decides what a property name means for the thing on screen.
struct EmitSink {
    std::uint8_t      targetKind = 0;
    std::uint32_t     targetIndex = 0;
    std::vector<NumberEmit>* out = nullptr;
};

void EmitNumber(void* user, const wchar_t* property, double value) {
    EmitSink* sink = static_cast<EmitSink*>(user);
    if (sink == nullptr || sink->out == nullptr || property == nullptr) {
        return;
    }
    NumberEmit item;
    item.targetKind = sink->targetKind;
    item.targetIndex = sink->targetIndex;
    item.property = property;
    item.value = value;
    sink->out->push_back(std::move(item));
}

std::wstring Number(std::uint32_t v) { return std::to_wstring(v); }

// Case-folded comparison: a handler may write `X` on one frame and `x` on the
// next, and both mean the same window edge.
bool SameText(const std::wstring& a, const wchar_t* b) {
    std::size_t i = 0;
    for (; i < a.size(); ++i) {
        if (b[i] == L'\0') {
            return false;
        }
        wchar_t x = a[i];
        wchar_t y = b[i];
        if (x >= L'A' && x <= L'Z') x = static_cast<wchar_t>(x + 32);
        if (y >= L'A' && y <= L'Z') y = static_cast<wchar_t>(y + 32);
        if (x != y) {
            return false;
        }
    }
    return b[i] == L'\0';
}

}  // namespace

bool WindowPropertyKnown(const std::wstring& property) {
    return SameText(property, L"x") || SameText(property, L"y") ||
           SameText(property, L"width") || SameText(property, L"w") ||
           SameText(property, L"height") || SameText(property, L"h");
}

std::wstring ApplyWindowWrites(const std::vector<NumberEmit>& writes, int window,
                               ChartSample& sample) {
    for (const NumberEmit& w : writes) {
        if (w.targetIndex != static_cast<std::uint32_t>(window)) {
            continue;
        }
        if (SameText(w.property, L"x")) {
            sample.hasX = true;
            sample.x = w.value;
        } else if (SameText(w.property, L"y")) {
            sample.hasY = true;
            sample.y = w.value;
        } else if (SameText(w.property, L"width") || SameText(w.property, L"w")) {
            sample.hasSize = true;
            sample.size.cx = static_cast<int>(std::lround(w.value));
            sample.hasExactSize = false;
        } else if (SameText(w.property, L"height") || SameText(w.property, L"h")) {
            sample.hasSize = true;
            sample.size.cy = static_cast<int>(std::lround(w.value));
            sample.hasExactSize = false;
        } else {
            // The player has already refused unknown names; this is the second
            // line of defence, and it reports rather than swallows.
            return w.property;
        }
    }
    return std::wstring();
}

void EventCursor::Bind(const CompiledChart* chart) {
    chart_ = chart;
    Reset();
}

void EventCursor::Reset() {
    index_ = 0;
    lastMs_ = 0.0;
}

bool EventCursor::Advance(double positionMs, CursorOutcome& out) {
    if (chart_ == nullptr) {
        return true;
    }
    if (positionMs < lastMs_) {
        return Seek(positionMs, out);
    }
    return Walk(positionMs, false, out);
}

bool EventCursor::Seek(double positionMs, CursorOutcome& out) {
    if (chart_ == nullptr) {
        return true;
    }
    index_ = 0;
    lastMs_ = 0.0;
    return Walk(positionMs, true, out);
}

bool EventCursor::Walk(double positionMs, bool rebuild, CursorOutcome& out) {
    const std::vector<CompiledEvent>& rows = chart_->events;

    // The table has to be a walk in time order. A file that is not sorted would
    // make "already played" a guess, so say so instead of guessing.
    for (std::size_t i = 1; i < rows.size(); ++i) {
        if (rows[i].timeMs + kDueSlack < rows[i - 1].timeMs) {
            out.ok = false;
            out.code = L"RUN3001";
            out.text = L"RUN3001 事件表没有按时间排好：第 " + Number(static_cast<std::uint32_t>(i + 1)) +
                       L" 条在 " + std::to_wstring(rows[i].timeMs) + L" ms，前一条在 " +
                       std::to_wstring(rows[i - 1].timeMs) + L" ms";
            return false;
        }
    }

    while (index_ < rows.size() && rows[index_].timeMs <= positionMs + kDueSlack) {
        const CompiledEvent& ev = rows[index_++];
        if (rebuild) {
            // Rebuilding is not replaying the experience: an action that touches
            // the outside world must not happen twice, and a pure one has no
            // state to restore because any t recomputes it.
            if ((ev.flags & kEventExternal) != 0) {
                continue;
            }
            if ((ev.flags & kEventPure) != 0 && ev.opcode != kOpkOnce) {
                continue;
            }
        }
        if (!Fire(ev, positionMs, rebuild, out)) {
            return false;
        }
    }
    lastMs_ = positionMs;
    return out.ok;
}

bool EventCursor::Fire(const CompiledEvent& ev, double nowMs, bool rebuild, CursorOutcome& out) {
    if (ev.action >= static_cast<std::uint16_t>(kActPluginBase)) {
        const plugins::HandlerBinding* binding = plugins::HandlerAt(ev.action);
        if (binding == nullptr) {
            out.ok = false;
            out.code = L"RUN3002";
            out.text = L"RUN3002 事件要的动作 " + Number(ev.action) +
                       L" 没有绑定：这份 .wmb 的 handler 表里没有它";
            return false;
        }

        WmEvent event{};
        event.id = ev.id;
        event.action = ev.action;
        event.opcode = ev.opcode;
        event.flags = ev.flags;
        event.targetKind = ev.targetKind;
        event.targetIndex = ev.targetIndex;
        event.timeMs = ev.timeMs;
        if (ev.payloadLen > 0 &&
            static_cast<std::size_t>(ev.payload) + ev.payloadLen <= chart_->payloadPool.size()) {
            event.payload = chart_->payloadPool.data() + ev.payload;
            event.payloadLen = ev.payloadLen;
        }

        WmClock clock{};
        clock.nowMs = nowMs;
        clock.deltaMs = 0.0;
        clock.durationMs = 0.0;
        clock.seed = chart_->seedValue;

        EmitSink sink;
        sink.targetKind = ev.targetKind;
        sink.targetIndex = ev.targetIndex;
        sink.out = &out.emitted;
        WmOut writer{};
        writer.user = &sink;
        writer.emit_number = &EmitNumber;
        writer.emit_chunk = nullptr;

        wchar_t why[512] = L"";
        WmError error{};
        error.text = why;
        error.capacity = 512;
        error.code = nullptr;

        ++out.called;
        const int carried = binding->fn(binding->user, &event, &clock, &writer, &error);
        if (carried == 0) {
            ++out.failed;
            out.ok = false;
            out.code = L"RUN3003";
            out.text = L"RUN3003 插件 “" + binding->plugin + L"” 的动词 “" + binding->verb +
                       L"” 执行失败" + (why[0] != L'\0' ? (L"：" + std::wstring(why)) : L"");
            return false;
        }
        return true;
    }

    switch (ev.action) {
    case kActNop:
        return true;
    case kActCall:
        return FireById(ev.targetIndex, nowMs, rebuild, out, 1);
    case kActSet:
        // Everything a set event says is already where playback reads it: a
        // sample row is in the table, a tween carries its endpoints, an eval has
        // an expression. A *once* set is the one shape with nowhere to live yet
        // -- the compiler does not emit it, so there is nothing to do.
        return true;
    default:
        // spawn / remove / show / hide / stage / clock are carried by the window
        // and object tables the compiler wrote; the cursor steps over them.
        return true;
    }
}

bool EventCursor::FireById(std::uint32_t id, double nowMs, bool rebuild, CursorOutcome& out,
                           int depth) {
    if (depth > 8) {
        out.ok = false;
        out.code = L"RUN3005";
        out.text = L"RUN3005 事件调用的嵌套超过 8 层：id " + Number(id) + L" 附近有环";
        return false;
    }
    for (const CompiledEvent& ev : chart_->events) {
        if (ev.id == id) {
            return Fire(ev, nowMs, rebuild, out);
        }
    }
    out.ok = false;
    out.code = L"RUN3004";
    out.text = L"RUN3004 事件要调用的目标不存在：id " + Number(id);
    return false;
}

}  // namespace wmove