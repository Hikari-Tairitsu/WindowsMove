#include <algorithm>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "chart.h"
#include "compiled.h"
#include "cursor.h"
#include "diagnostics.h"
#include "player.h"
#include "plugins.h"
#include "preproc.h"
#include "shapemorph.h"
#include "platform/file.h"
#include "platform/probe.h"
#include "platform/system.h"
#include "platform/window.h"
#include "selftest.h"

using wmove::platform::WriteStdout;

namespace {

wmove::platform::Rect FrameOf(wmove::platform::WindowId id) {
    return wmove::platform::Frame(id);
}

// An entry's bake callback, for the tests that only care whether a kind is
// accepted. Never called: those plugins are refused before anyone can use them.
int DummyExpand(void*, const WmRequest*, const WmSink*, WmError*) { return 1; }

// Charts are written as strings in this file, so most of them go straight to the
// parser. A chart that declares a plugin cannot: `#plugin` is the preprocessor's
// line, and handing it to the parser would be an unknown directive. These go
// through the same front end a file on disk does.
bool ParseCase(const std::wstring& text, wmove::Chart& chart, std::wstring& error) {
    return wmove::ParseChartSource(text, L"selftest.wmc", chart, error);
}

// A track entry that writes one cubic Bezier and remembers the step the kernel
// told it about, so the test can check both sides of the bargain.
bool gTrackSawStep = false;
double gTrackStep = 0.0;

int TrackExpand(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    if (request == nullptr || sink == nullptr || sink->emit_motion == nullptr) {
        return 0;
    }
    gTrackStep = request->stepMs;
    gTrackSawStep = request->stepMs > 0.0;
    // 0 ms -> 1000 ms, from (100,100) through two control points to (500,100):
    // numbers in the chart's own units, exactly what movePosition takes.
    const double numbers[] = { 0.0, 1000.0, 100.0, 100.0, 200.0, 0.0, 400.0, 0.0, 500.0, 100.0 };
    sink->emit_motion(sink->user, WM_MOTION_POSITION, numbers,
                      static_cast<int>(std::size(numbers)));
    (void)error;
    return 1;
}

// A track entry that writes a size ramp: six numbers, from/to, no control
// points. The kernel owns the other channel's meaning, so this only has to say
// which one it means.
int SizeTrackExpand(void*, const WmRequest*, const WmSink* sink, WmError*) {
    if (sink == nullptr || sink->emit_motion == nullptr) {
        return 0;
    }
    const double ramp[] = { 0.0, 1000.0, 400.0, 300.0, 800.0, 600.0 };
    sink->emit_motion(sink->user, WM_MOTION_SIZE, ramp, 6);
    return 1;
}

// A handler entry for the playback-side test: it writes one number back into the
// object it is addressed to, and remembers what it was asked, so the test can
// tell a real call through a bound pointer from a stale one.
int gHandlerCalls = 0;
unsigned int gHandlerLastId = 0;
double gHandlerLastNow = 0.0;

void HandlerNumber(void* user, const wchar_t* property, double value) {
    if (user != nullptr) {
        *static_cast<double*>(user) = value;
    }
    (void)property;
}

int PingHandler(void* user, const WmEvent* event, const WmClock* clock, WmOut* out,
                WmError* error) {
    if (user == nullptr || event == nullptr || clock == nullptr || out == nullptr ||
        out->emit_number == nullptr) {
        return 0;
    }
    ++gHandlerCalls;
    gHandlerLastId = event->id;
    gHandlerLastNow = clock->nowMs;
    out->emit_number(out->user, L"probe", clock->nowMs + static_cast<double>(event->id));
    (void)error;
    return 1;
}

// A handler that refuses. The cursor has to report that as an error with the
// plugin's own words, not swallow it and keep drawing.
int FailHandler(void* user, const WmEvent* event, const WmClock* clock, WmOut* out,
                WmError* error) {
    (void)user;
    (void)event;
    (void)clock;
    (void)out;
    if (error != nullptr && error->text != nullptr && error->capacity > 8) {
        const wchar_t why[] = L"refused on purpose";
        int n = 0;
        while (why[n] != L'\0' && n + 1 < error->capacity) {
            error->text[n] = why[n];
            ++n;
        }
        error->text[n] = L'\0';
    }
    return 0;
}

// A method: called once per frame, not once per event. It writes the fraction of
// the span the playhead is through, so the test can tell "driven" from "driven
// the right number of times at the right moments" -- a driver called every frame
// with the same time would pass the first check and fail this one.
int gDriveCalls = 0;
double gDriveLastNow = 0.0;
double gDriveLastSpan = 0.0;
double gDriveLastValue = 0.0;

int WobbleDrive(void* user, const WmEvent* event, const WmClock* clock, WmOut* out,
                WmError* error) {
    (void)user;
    (void)error;
    if (event == nullptr || clock == nullptr || out == nullptr || out->emit_number == nullptr) {
        return 0;
    }
    ++gDriveCalls;
    gDriveLastNow = clock->nowMs;
    gDriveLastSpan = clock->durationMs;
    const double u = clock->durationMs > 0.0
                         ? (clock->nowMs - event->timeMs) / clock->durationMs
                         : 0.0;
    gDriveLastValue = u;
    out->emit_number(out->user, L"x", u);
    return 1;
}

// The same thing for a plugin verb: a handler whose event runs across a span is
// called once per frame, and the fraction it writes proves it was handed a span
// and a playhead, not a single moment.
int gSpanCalls = 0;
double gSpanLastNow = 0.0;
double gSpanLastSpan = 0.0;

int SpanHandler(void* user, const WmEvent* event, const WmClock* clock, WmOut* out,
                WmError* error) {
    (void)user;
    (void)error;
    if (event == nullptr || clock == nullptr || out == nullptr || out->emit_number == nullptr) {
        return 0;
    }
    ++gSpanCalls;
    gSpanLastNow = clock->nowMs;
    gSpanLastSpan = clock->durationMs;
    const double u = clock->durationMs > 0.0
                         ? (clock->nowMs - event->timeMs) / clock->durationMs
                         : 0.0;
    out->emit_number(out->user, L"u", u);
    return 1;
}

} // namespace

// A curve entry for the tests. It is the same arithmetic the kernel used to
// carry in its own easing table, kept here so the group tests below still assert
// the numbers they always asserted -- what changed is where the curve comes
// from: `tangent(mod: …)` now has to find a plugin, and this is that plugin.
namespace {

constexpr double kTestPi = 3.14159265358979323846;

double TestSineIn(double t) { return 1.0 - std::cos(t * kTestPi * 0.5); }
double TestSineOut(double t) { return std::sin(t * kTestPi * 0.5); }

// inout of a symmetric pair: first half is "in" played twice as fast.
double TestSineInOut(double t) {
    if (t < 0.5) {
        return TestSineIn(2.0 * t) * 0.5;
    }
    return 1.0 - TestSineOut(2.0 - 2.0 * t) * 0.5;
}

double TestSineCurve(void*, double u) { return TestSineInOut(u); }

// The one-sided in curve: at half progress it is already past half time, which is
// what makes a halfway sample visibly lag a linear one.
double TestEaseInCurve(void*, double u) { return TestSineIn(u); }

// The crossfade curve a transform block blends on: smoothstep, the same shape
// the kernel's own transform family had before the table moved out.
double TestCrossfadeCurve(void*, double u) { return u * u * (3.0 - 2.0 * u); }

// Registers the test's own curve plugin. Called once, before the first chart
// that eases anything; registration is by name, so a second call would be a
// duplicate and is skipped.
bool RegisterTestCurves(std::wstring& why) {
    static bool registered = false;
    static bool ok = false;
    if (registered) {
        return ok;
    }
    registered = true;
    const WmEntry entries[] = {
        { L"sine", WM_ENTRY_FUNCTION, nullptr, nullptr, nullptr, &TestSineCurve },
        { L"easein", WM_ENTRY_FUNCTION, nullptr, nullptr, nullptr, &TestEaseInCurve },
        { L"crossfade", WM_ENTRY_FUNCTION, nullptr, nullptr, nullptr, &TestCrossfadeCurve },
    };
    const WmPluginInfo info{ WMOVE_PLUGIN_ABI, L"selftest-curves", L"1.0", entries,
                             static_cast<int>(std::size(entries)), nullptr };
    ok = wmove::plugins::AddPlugin(info, L"selftest", why);
    return ok;
}

} // namespace

int RunSelfTest() {
    int failures = 0;
    std::wstring error;

    auto fail = [&](const char* what) {
        printf("[FAIL] %s\n", what);
        ++failures;
    };

// 1) movePosition with two points is a straight line, uniform in parameter space.
    const wchar_t* lineChart =
        L"Units:ms\n"
        L"movePosition(0, 1000, 100, 100, 500, 100)\n";
    wmove::Chart lineChartObj;
    if (!wmove::ParseChartText(lineChart, lineChartObj, error)) {
        printf("[FAIL] line chart: ");
        WriteStdout(error);
        printf("\n");
        return 1;
    }
    printf("[OK] movePosition parsed: %zu segment(s), %.0f ms\n", lineChartObj.MoveCount(),
           lineChartObj.durationMs);

    {
        const wmove::ChartSample s0 = wmove::SampleChart(lineChartObj, 0.0);
        const wmove::ChartSample sm = wmove::SampleChart(lineChartObj, 500.0);
        const wmove::ChartSample s1 = wmove::SampleChart(lineChartObj, 1000.0);
        const wmove::ChartSample s2 = wmove::SampleChart(lineChartObj, 1400.0);
        if (!s0.hasPosition || s0.center.x != 100 || s0.center.y != 100) {
            fail("line start");
        } else if (!sm.hasPosition || sm.center.x != 300 || sm.center.y != 100) {
            fail("line midpoint should be (300,100)");
        } else if (!s1.hasPosition || s1.center.x != 500 || s1.center.y != 100) {
            fail("line end");
        } else if (!s2.hasPosition || s2.center.x != 500 || s2.center.y != 100) {
            fail("line should hold after the end");
        } else {
            printf("[OK] straight line: (100,100) -> (300,100) -> (500,100), holds after\n");
        }
    }

    // 2) cubic Bezier: with symmetric control points B(0.5) = (150,225).
    const wchar_t* cubicChart =
        L"Units:ms\n"
        L"movePosition(0, 1000, 0, 0, 0, 300, 300, 300, 300, 0)\n";
    {
        wmove::Chart c;
        if (!wmove::ParseChartText(cubicChart, c, error)) {
            printf("[FAIL] cubic chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else {
            const wmove::ChartSample sm = wmove::SampleChart(c, 500.0);
            if (!sm.hasPosition || sm.center.x != 150 || sm.center.y != 225) {
                printf("[FAIL] cubic midpoint: (%ld,%ld), expected (150,225)\n",
                       static_cast<long>(sm.center.x), static_cast<long>(sm.center.y));
                ++failures;
            } else {
                printf("[OK] cubic Bezier midpoint at 500 ms -> (%ld,%ld)\n",
                       static_cast<long>(sm.center.x), static_cast<long>(sm.center.y));
            }
        }
    }

    // 3) Nothing happens before the first segment starts.
    {
        const wchar_t* lateChart = L"Units:ms\nmovePosition(500, 1000, 10, 20, 30, 40)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(lateChart, c, error)) {
            printf("[FAIL] late chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else {
            const wmove::ChartSample before = wmove::SampleChart(c, 200.0);
            const wmove::ChartSample at = wmove::SampleChart(c, 500.0);
            if (before.hasPosition) {
                fail("position must not exist before 500 ms");
            } else if (!at.hasPosition || at.center.x != 10 || at.center.y != 20) {
                fail("first control point not hit at 500 ms");
            } else {
                printf("[OK] before the first movePosition nothing is reported\n");
            }
        }
    }

    // 4) controlSize: linear between the two declared sizes, then held.
    {
        const wchar_t* sizeChart = L"Units:ms\ncontrolSize(0, 1000, 400, 300, 800, 600)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(sizeChart, c, error)) {
            printf("[FAIL] size chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else {
            const wmove::ChartSample mid = wmove::SampleChart(c, 500.0);
            const wmove::ChartSample end = wmove::SampleChart(c, 1000.0);
            const wmove::ChartSample after = wmove::SampleChart(c, 1500.0);
            if (!mid.hasSize || mid.size.cx != 600 || mid.size.cy != 450) {
                printf("[FAIL] size midpoint: %ld x %ld, expected 600 x 450\n",
                       static_cast<long>(mid.size.cx), static_cast<long>(mid.size.cy));
                ++failures;
            } else if (!end.hasSize || end.size.cx != 800 || end.size.cy != 600) {
                fail("size end should be 800 x 600");
            } else if (!after.hasSize || after.size.cx != 800 || after.size.cy != 600) {
                fail("size should hold after the end");
            } else {
                printf("[OK] controlSize: 400x300 -> 600x450 -> 800x600, holds after\n");
            }
            if (mid.hasPosition) {
                fail("size-only chart must not report a position");
            }
        }
    }

    // 5) CoordUnits:percent scales positions and sizes by the virtual desktop.
    {
        const wchar_t* pctChart =
            L"Units:ms\n"
            L"CoordUnits:percent\n"
            L"movePosition(0, 1000, 0.25, 0.25, 0.75, 0.75)\n"
            L"controlSize(0, 1000, 0.25, 0.25, 0.5, 0.5)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(pctChart, c, error)) {
            printf("[FAIL] percent chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else {
            const wmove::platform::Rect vs = wmove::platform::VirtualScreenRect();
            const long vw = vs.right - vs.left;
            const long vh = vs.bottom - vs.top;
            const wmove::ChartSample sm = wmove::SampleChart(c, 1000.0);
            const long ex = static_cast<long>(std::llround(vs.left + 0.75 * vw));
            const long ey = static_cast<long>(std::llround(vs.top + 0.75 * vh));
            if (!sm.hasPosition || sm.center.x != ex || sm.center.y != ey ||
                !sm.hasSize || std::abs(static_cast<long>(sm.size.cx) - vw / 2) > 1 ||
                std::abs(static_cast<long>(sm.size.cy) - vh / 2) > 1) {
                printf("[FAIL] percent end: (%ld,%ld) %ldx%ld, expected (%ld,%ld) %ldx%ld\n",
                       static_cast<long>(sm.center.x), static_cast<long>(sm.center.y),
                       static_cast<long>(sm.size.cx), static_cast<long>(sm.size.cy), ex, ey,
                       vw / 2, vh / 2);
                ++failures;
            } else {
                printf("[OK] percent chart: (%ld,%ld) %ldx%ld on a %ldx%ld desktop\n", ex, ey,
                       vw / 2, vh / 2, vw, vh);
            }
        }
    }

    // 6) Beats only change how time is written.
    {
        const wchar_t* beatChart =
            L"Units:beat\nBPM:120\nmovePosition(0, 4, 100, 100, 900, 100)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(beatChart, c, error)) {
            printf("[FAIL] beat chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else {
            const wmove::ChartSample end = wmove::SampleChart(c, 2000.0);
            if (std::fabs(c.durationMs - 2000.0) > 0.5 || !end.hasPosition ||
                end.center.x != 900) {
                fail("4 beats at 120 BPM should be 2000 ms and reach x=900");
            } else {
                printf("[OK] beats: 4 beats at 120 BPM = %.0f ms\n", c.durationMs);
            }
        }
        // Duration is written in beats too, so it has to be scaled as well.
        const wchar_t* beatDuration =
            L"Units:beat\nBPM:120\nDuration:8\nmovePosition(0, 2, 100, 100, 200, 100)\n";
        wmove::Chart d;
        if (!wmove::ParseChartText(beatDuration, d, error)) {
            printf("[FAIL] beat Duration: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else if (std::fabs(d.durationMs - 4000.0) > 0.5) {
            fail("Duration 8 beats at 120 BPM should be 4000 ms");
        } else {
            printf("[OK] beat Duration: 8 beats at 120 BPM = %.0f ms\n", d.durationMs);
        }
    }

    // 7) Broken charts are rejected with reasons.
    {
        struct Bad { const wchar_t* text; const char* what; };
        const Bad bad[] = {
            { L"Units:ms\nmovePosition(0, 1000, 10, 10, 20, 20)\nmovePosition(500, 1500, 30, 30, 40, 40)\n",
              "overlapping movePosition" },
            { L"Units:ms\ncontrolSize(0, 1000, 400, 300)\n", "controlSize arity" },
            { L"Units:ms\nmovePosition(0, 1000, 10, 10, 20, 20\n", "unclosed parenthesis" },
            { L"Units:ms\nmovePosition(1000, 0, 10, 10, 20, 20)\n", "end before start" },
            { L"Units:ms\nflyTo(0, 1000)\n", "unknown function" },
            { L"Units:ms\n12,34\n", "garbage line" },
        };
        for (const Bad& b : bad) {
            wmove::Chart c;
            std::wstring err;
            if (wmove::ParseChartText(b.text, c, err)) {
                printf("[FAIL] accepted bad chart: %s\n", b.what);
                ++failures;
            } else {
                printf("[OK] rejected (%s): ", b.what);
                WriteStdout(err);
                printf("\n");
            }
        }
    }

    // 7b) createClock + the <clock=N> marker: a sub clock only contributes while it
    //     exists, and statements without a marker belong to the master (clock 0).
    {
        const wchar_t* clockChart =
            L"Units:ms\n"
            L"Duration:3000\n"
            L"movePosition(0, 3000, 100, 500, 900, 500)\n"
            L"createClock(number: 2, start: 1000, duration: 1000)\n"
            L"<clock=2>\n"
            L"controlSize(0, 1000, 300, 200, 600, 400)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(clockChart, c, error)) {
            printf("[FAIL] clock chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else {
            const wmove::ChartSample before = wmove::SampleChart(c, 500.0);
            const wmove::ChartSample during = wmove::SampleChart(c, 1500.0);
            const wmove::ChartSample after = wmove::SampleChart(c, 2500.0);
            if (c.clocks.size() != 2 || c.clocks[0].number != 0 || c.clocks[1].startMs != 1000.0 ||
                before.hasSize || after.hasSize || !during.hasSize ||
                during.size.cx != 450 || during.size.cy != 300 || during.center.x != 500) {
                fail("sub clock should only contribute inside its window");
            } else {
                printf("[OK] createClock + <clock=2>: size only inside 1000-2000 ms, "
                       "midpoint 450x300\n");
            }
        }
    }

    // 7c) A sub clock with its own bpm runs its own timeline faster.
    {
        const wchar_t* fastClock =
            L"Units:beat\nBPM:120\nDuration:4000\n"
            L"createClock(number: 2, start: 0, bpm: 240)\n"
            L"<clock=2>\n"
            L"movePosition(0, 4, 100, 500, 900, 500)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(fastClock, c, error)) {
            printf("[FAIL] bpm clock: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else {
            // 4 beats at 240 bpm on a 120 bpm master = 1000 master ms.
            const wmove::ChartSample half = wmove::SampleChart(c, 500.0);
            const wmove::ChartSample done = wmove::SampleChart(c, 1000.0);
            if (!half.hasPosition || half.center.x >= 900 || done.center.x != 900) {
                fail("a 240 bpm clock should finish its 4 beats in 1000 master ms");
            } else {
                printf("[OK] clock bpm 240 on a 120 bpm master: 4 beats done at 1000 ms\n");
            }
        }
    }

    // 7c2) Clock priority decides who wins when two clocks cover the same master time.
    {
        const wchar_t* highChart =
            L"Units:ms\nDuration:1000\n"
            L"createClock(number: 1, priority: 5)\n"
            L"movePosition(0, 500, 100, 100, 300, 100)\n"
            L"<clock=1>\n"
            L"movePosition(0, 500, 500, 400, 700, 400)\n";
        wmove::Chart high;
        wmove::Chart low;
        const wchar_t* lowChart =
            L"Units:ms\nDuration:1000\n"
            L"createClock(number: 1, priority: -5)\n"
            L"movePosition(0, 500, 100, 100, 300, 100)\n"
            L"<clock=1>\n"
            L"movePosition(0, 500, 500, 400, 700, 400)\n";
        if (!wmove::ParseChartText(highChart, high, error) ||
            !wmove::ParseChartText(lowChart, low, error)) {
            printf("[FAIL] clock priority chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else {
            const wmove::ChartSample hi = wmove::SampleChart(high, 250.0);
            const wmove::ChartSample lo = wmove::SampleChart(low, 250.0);
            if (high.clocks[1].priority != 5.0 || lo.center.x != 200 ||
                !hi.hasPosition || hi.center.x < 500) {
                fail("priority 5 clock should win over the master, priority -5 should lose");
            } else {
                printf("[OK] clock priority: 5 beats the master, -5 is covered by it\n");
            }
        }
    }

    // 7d) Master parameters are the baseline: adjusting clock 0 or its identity
    //     parameters is rejected. Statements longer than their clock are cut, not
    //     rejected.
    {
        // 13) bindWindow: script-side binding and the window bookkeeping it drives.
        {
            const wchar_t* bindChart =
                L"Units:ms\nDuration:2000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.2, height: 0.2, layer: 0)\n"
                L"createWindow(index: 1, x: 0.5, y: 0.5, width: 0.2, height: 0.2, layer: 1)\n"
                L"bindWindow(index: 0, target: \"MoveTarget\")\n"
                L"bindWindow(index: 1, target: \"Note - Pad\", match: exact)\n"
                L"controlSize(0, 2000, 0.2, 0.2, 0.4, 0.3)\n"
                L"<window=(1)>\nmovePosition(0, 2000, 0.6, 0.6, 0.8, 0.5)\n";
            wmove::Chart bc;
            std::wstring err;
            if (!wmove::ParseChartText(bindChart, bc, err)) {
                printf("[FAIL] bindWindow chart: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                const wmove::WindowBinding* b0 = bc.FindBinding(0);
                const wmove::WindowBinding* b1 = bc.FindBinding(1);
                const std::vector<int> need = bc.NeededWindows();
                const bool okBind = b0 != nullptr && b0->title == L"MoveTarget" && !b0->exact &&
                                    b1 != nullptr && b1->title == L"Note - Pad" && b1->exact &&
                                    bc.FindBinding(7) == nullptr;
                const bool okNeed = need.size() == 2 && need[0] == 0 && need[1] == 1;
                if (!okBind || !okNeed) {
                    printf("[FAIL] bindWindow: b0=%d b1=%d needs=%zu\n", b0 ? 1 : 0, b1 ? 1 : 0,
                           need.size());
                    ++failures;
                } else {
                    printf("[OK] bindWindow: titles + exact flag parsed, needs 0,1\n");
                }
            }
        }

        // 13b) bindWindow target: self — the player spawns its own window.
        {
            const wchar_t* selfChart =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.1, height: 0.1, layer: 0)\n"
                L"bindWindow(index: 0, target: self)\n"
                L"movePosition(0, 1000, 0.5, 0.5, 0.6, 0.5)\n";
            wmove::Chart sc;
            std::wstring err;
            if (!wmove::ParseChartText(selfChart, sc, err)) {
                printf("[FAIL] bindWindow self: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                const wmove::WindowBinding* b = sc.FindBinding(0);
                if (!b || !b->self || !b->title.empty()) {
                    printf("[FAIL] bindWindow self: flag not set\n");
                    ++failures;
                } else {
                    printf("[OK] bindWindow self: player-generated window flag parsed\n");
                }
            }
        }

        // 13c) createObject — a text object hosted by a chart window.
        {
            const wchar_t* objChart =
                L"Units:ms\nDuration:2000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.2, y: 0.2, width: 0.4, height: 0.3, layer: 0)\n"
                L"createObject(index: 1, window: 0, size: (width: 0.8, height: 0.2), "
                L"position: (x: 0.1, y: 0.1), text: (content: \"hello, world\"))\n"
                L"createObject(index: 2, window: 0, space: view, size: (width: 0.8, height: 0.2), "
                L"position: (x: 0.1, y: 0.4), text: (content: \"view\"))\n"
                L"bindWindow(index: 0, target: self)\n"
                L"movePosition(0, 2000, 0.5, 0.5, 0.6, 0.5)\n";
            wmove::Chart oc;
            std::wstring err;
            if (!wmove::ParseChartText(objChart, oc, err)) {
                printf("[FAIL] createObject: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                const bool okObj = oc.objects.size() == 2 && oc.objects[0].window == 0 &&
                                   oc.objects[0].index == 1 && oc.objects[0].xPercent &&
                                   oc.objects[0].yPercent && oc.objects[0].wPercent &&
                                   oc.objects[0].hPercent && oc.objects[0].freeSpace &&
                                   !oc.objects[1].freeSpace &&
                                   oc.objects[0].text == L"hello, world";
                const wmove::CompiledChart cc = wmove::CompileChart(oc);
                const bool okComp = cc.objects == 2 && cc.objectTable.size() == 2 &&
                                    cc.objectTable[0].text == L"hello, world" &&
                                    cc.objectTable[0].window == 0;
                if (!okObj || !okComp) {
                    printf("[FAIL] createObject: parsed=%d compiled=%d\n", okObj ? 1 : 0,
                           okComp ? 1 : 0);
                    ++failures;
                } else {
                    printf("[OK] createObject: position/size/text parsed and compiled (%zu object)\n",
                           oc.objects.size());
                }
            }
        }

        // 13c2) object style: reusable colours / shapes, opacity and rotation.
        {
            const wchar_t* styleChart =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.4, height: 0.3, layer: 0)\n"
                L"createColor(index: 0, type: pure, rgb: \"#3366CC\", transparent: 0)\n"
                L"createColor(index: 1, type: pure, rgb: \"#FF0000\", transparent: 0.5)\n"
                L"createColor(index: 2, type: pure, rgb: \"#0A141E\", transparent: 0.25)\n"
                L"createObject(index: 0, size: (width: 0.8, height: 0.3, degree: 30), "
                L"position: (x: 0.1, y: 0.1), fill: (type: color, color: 0), "
                L"text: (content: \"style\", color: 1), "
                L"shape: (type: rounded, radius: 0.2))\n"
                L"createObject(index: 1, size: (width: 0.8, height: 0.3), "
                L"position: (x: 0.1, y: 0.6), fill: (type: color, color: 1), "
                L"text: (content: \"ellipse\"), shape: (type: round))\n"
                L"bindWindow(index: 0, target: self)\n"
                L"movePosition(0, 1000, 0.5, 0.5, 0.6, 0.5)\n";
            wmove::Chart style;
            std::wstring err;
            if (!wmove::ParseChartText(styleChart, style, err)) {
                printf("[FAIL] object style: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                const wmove::CompiledChart cc = wmove::CompileChart(style);
                const bool tables = cc.colors.size() == 3 && cc.shapes.empty() &&
                                    cc.colors[0].r == 0x33 && cc.colors[0].g == 0x66 &&
                                    cc.colors[0].b == 0xCC && cc.colors[1].a == 128 &&
                                    cc.colors[2].r == 10 && cc.colors[2].g == 20 &&
                                    cc.colors[2].b == 30 && cc.colors[2].a == 191;
                const bool fields = cc.objectTable.size() == 2 &&
                                    cc.objectTable[0].color == 0 &&
                                    cc.objectTable[0].textColor == 1 &&
                                    cc.objectTable[0].shapeKind == static_cast<int>(
                                                                    wmove::ObjectShapeKind::Rounded) &&
                                    cc.objectTable[0].shapeRadiusPercent &&
                                    std::fabs(cc.objectTable[0].shapeRadius - 0.2) < 1e-9 &&
                                    std::fabs(cc.objectTable[0].degree - 30.0) < 1e-9 &&
                                    cc.objectTable[1].shapeKind == static_cast<int>(
                                                                    wmove::ObjectShapeKind::Round);
                const wmove::DrawnObject a = wmove::ObjectsForWindow(cc, 0.0, 0)[0];
                const bool drawn = a.shapeKind == static_cast<int>(
                                                       wmove::ObjectShapeKind::Rounded) &&
                                   a.fillPaint.r == 0x33 && a.fillPaint.g == 0x66 &&
                                   a.fillPaint.b == 0xCC && a.fillPaint.a == 255 &&
                                   a.textPaint.r == 0xFF && a.textPaint.a == 128 &&
                                   std::fabs(a.degree - 30.0) < 1e-9;
                if (!tables || !fields || !drawn) {
                    printf("[FAIL] object style: tables=%d fields=%d drawn=%d\n", tables ? 1 : 0,
                           fields ? 1 : 0, drawn ? 1 : 0);
                    ++failures;
                } else {
                    printf("[OK] object style: color/shape tables, opacity & rotation compiled\n");
                }

                const std::wstring tempDir = wmove::platform::TempDirectory();
                bool roundtrip = false;
                if (!tempDir.empty()) {
                    std::wstring path = tempDir + L"wmove-object-style-selftest.wmb";
                    std::wstring fileErr;
                    if (wmove::SaveCompiled(cc, path, fileErr)) {
                        wmove::CompiledChart loaded;
                        if (wmove::LoadCompiled(path, loaded, fileErr)) {
                            roundtrip = loaded.colors.size() == 3 && loaded.shapes.empty() &&
                                        loaded.colors[2].r == 10 && loaded.colors[2].a == 191 &&
                                        loaded.objectTable.size() == 2 &&
                                        loaded.objectTable[0].color == 0 &&
                                        loaded.objectTable[0].textColor == 1 &&
                                        std::fabs(loaded.objectTable[0].shapeRadius - 0.2) < 1e-9 &&
                                        std::fabs(loaded.objectTable[0].degree - 30.0) < 1e-9 &&
                                        std::fabs(loaded.objectTable[0].transparent) < 1e-9;
                        }
                    }
                    wmove::platform::RemoveFile(path);
                }
                if (!roundtrip) {
                    printf("[FAIL] object style: v8 save/load roundtrip lost style fields\n");
                    ++failures;
                } else {
                    printf("[OK] object style: v8 save/load roundtrip keeps style fields\n");
                }
            }

            const wchar_t* badRadius =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.4, height: 0.3, layer: 0)\n"
                L"createObject(index: 0, size: (width: 0.8, height: 0.3), position: (x: 0.1, y: 0.1), "
                L"fill: (type: none), shape: (type: rect, radius: 0.1), "
                L"text: (content: \"x\"))\n"
                L"bindWindow(index: 0, target: self)\n"
                L"movePosition(0, 1000, 0.5, 0.5, 0.6, 0.5)\n";
            wmove::Chart bad;
            std::wstring badErr;
            const bool rejected = !wmove::ParseChartText(badRadius, bad, badErr) &&
                                  badErr.find(L"radius") != std::wstring::npos;
            if (!rejected) {
                printf("[FAIL] object style: radius on non-rounded shape was accepted\n");
                ++failures;
            } else {
                printf("[OK] object style: radius rejected for non-rounded shape\n");
            }

            const wchar_t* badColor =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.4, height: 0.3, layer: 0)\n"
                L"createColor(index: 0, type: pure, transparent: 0)\n"
                L"bindWindow(index: 0, target: self)\n"
                L"movePosition(0, 1000, 0.5, 0.5, 0.6, 0.5)\n";
            const bool colorRejected =
                !wmove::ParseChartText(badColor, bad, badErr) &&
                badErr.find(L"rgb") != std::wstring::npos;
            if (!colorRejected) {
                printf("[FAIL] object style: pure colour without rgb was accepted\n");
                ++failures;
            } else {
                printf("[OK] object style: createColor pure requires rgb\n");
            }
        }

        // 13c3) animateParameter dot paths: window[0].x, object.scale,
        // object.shape.radius / width, plus per-sample style baking.
        {
            const wchar_t* pathChart =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.4, height: 0.3, layer: 0)\n"
                L"bindWindow(index: 0, target: self)\n"
                L"createColor(index: 0, type: pure, rgb: \"#3366CC\", transparent: 0)\n"
                L"createObject(index: 0, window: 0, space: view, "
                L"size: (width: 0.2pt, height: 0.4pt), "
                L"position: (x: 0.1pt, y: 0.1pt), fill: (type: color, color: 0), "
                L"text: (content: \"a\"), shape: (type: round, radius: 0.05pt))\n"
                L"createObject(index: 1, window: 0, space: view, "
                L"size: (width: 0.3pt, height: 0.3pt), "
                L"position: (x: 0.5pt, y: 0.1pt), fill: (type: color, color: 0), "
                L"text: (content: \"b\"), "
                L"shape: (type: rect, width: 0.3pt, height: 0.2pt))\n"
                L"animateParameter(0, 1000, parameter: window[0].x, value: (0.1, 0.2))\n"
                L"animateParameter(0, 1000, object: object[0], parameter: object.scale, "
                L"value: (1, 2))\n"
                L"animateParameter(0, 1000, object: object[0], parameter: object.shape.radius, "
                L"value: (0.05, 0.15))\n"
                L"animateParameter(0, 1000, object: object[0], parameter: object.degree, "
                L"value: (0, 90))\n"
                L"animateParameter(0, 1000, object: object[0], parameter: object.transparent, "
                L"value: (0, 0.5))\n"
                L"animateParameter(0, 1000, object: object[1], parameter: object[1].shape.width, "
                L"value: (0.3, 0.1))\n"
                L"movePosition(0, 1000, 0.5, 0.5, 0.5, 0.5)\n";
            wmove::Chart path;
            std::wstring err;
            if (!wmove::ParseChartText(pathChart, path, err)) {
                printf("[FAIL] param path: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                const wmove::ObjectGeometry a = wmove::SampleObject(path, 500, 0);
                const wmove::ObjectGeometry b = wmove::SampleObject(path, 500, 1);
                const std::vector<wmove::DrawnObject> dr = wmove::ObjectsForWindow(path, 900, 0);
                const bool drawOk = dr.size() == 2 && dr[0].shapeRadiusSet &&
                                    dr[0].shapeRadius > 0.1;
                if (!drawOk) {
                    printf("[FAIL] param path: DrawnObject radius set=%d value=%.3f\n",
                           dr.empty() ? -1 : dr[0].shapeRadiusSet,
                           dr.empty() ? -1.0 : dr[0].shapeRadius);
                    ++failures;
                }
                const bool stateOk =
                    std::fabs(a.scale - 1.5) < 1e-9 &&
                    std::fabs(a.width - 0.3) < 1e-9 &&
                    std::fabs(a.shapeRadius - 0.1) < 1e-9 && a.shapeRadiusSet &&
                    std::fabs(a.degree - 45.0) < 1e-9 &&
                    std::fabs(a.transparent - 0.25) < 1e-9 &&
                    b.hasShapeWidth && std::fabs(b.shapeWidth - 0.2) < 1e-9;
                if (!stateOk) {
                    printf("[FAIL] param path: sampled style state is wrong\n");
                    ++failures;
                } else {
                    printf("[OK] param path: window / object.scale / shape props sampled\n");
                }

                const wmove::CompiledChart cc = wmove::CompileChart(path);
                bool bakeOk = cc.objectTable.size() == 2 &&
                              cc.objectTable[0].samples.size() > 1 &&
                              cc.objectTable[0].samples[0].hasStyle &&
                              std::fabs(cc.objectTable[0].samples[0].degree) < 1e-9 &&
                              std::fabs(cc.objectTable[0].samples[0].shapeRadius - 0.05) < 1e-9 &&
                              cc.objectTable[1].hasShapeWidth;
                const std::wstring tempDir = wmove::platform::TempDirectory();
                if (bakeOk && !tempDir.empty()) {
                    std::wstring file = tempDir + L"wmove-path-selftest.wmb";
                    std::wstring fileErr;
                    wmove::CompiledChart loaded;
                    bakeOk = wmove::SaveCompiled(cc, file, fileErr) &&
                             wmove::LoadCompiled(file, loaded, fileErr) &&
                             loaded.objectTable.size() == 2 &&
                             loaded.objectTable[0].samples.size() > 1 &&
                             loaded.objectTable[0].samples[0].hasStyle &&
                             std::fabs(loaded.objectTable[0].samples[0].degree) < 1e-9 &&
                             loaded.objectTable[1].hasShapeWidth;
                    wmove::platform::RemoveFile(file);
                }
                if (!bakeOk) {
                    printf("[FAIL] param path: v9 style samples did not roundtrip\n");
                    ++failures;
                } else {
                    printf("[OK] param path: v9 style samples roundtrip\n");
                }
            }
        }

        // 13d) showObject + animateParameter(object: obj(N)) — an object that
        // lives on the chart, appears in different windows over time and moves.
        {
            const wchar_t* showChart =
                L"Units:ms\nDuration:2000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.3, height: 0.2, layer: 0)\n"
                L"createWindow(index: 1, x: 0.5, y: 0.1, width: 0.3, height: 0.2, layer: 0)\n"
                L"createObject(index: 1, size: (width: 0.8, height: 0.2), position: (x: 0.1, y: 0.1), "
                L"text: (content: \"hi\"))\n"
                L"showObject(0, 1000, object: 1, window: 0)\n"
                L"showObject(1000, 2000, object: 1, window: (1))\n"
                L"animateParameter(0, 1000, object: obj(1), parameter: x, value: (0.1, 0.3))\n"
                L"bindWindow(index: 0, target: self)\n"
                L"bindWindow(index: 1, target: self)\n"
                L"movePosition(0, 2000, 0.5, 0.5, 0.6, 0.5)\n";
            wmove::Chart sc;
            std::wstring err;
            if (!wmove::ParseChartText(showChart, sc, err)) {
                printf("[FAIL] showObject: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                const bool okShows = sc.ShowCount() == 2 && sc.clocks[0].shows.size() == 2 &&
                                     sc.clocks[0].shows[1].windows.size() == 1 &&
                                     sc.clocks[0].shows[1].windows[0] == 1 &&
                                     sc.clocks[0].objParams.size() == 1 &&
                                     sc.clocks[0].objParams[0].object == 1;
                const wmove::CompiledChart cc = wmove::CompileChart(sc);
                const bool okCompiled =
                    cc.shows == 2 && cc.objectTable.size() == 1 &&
                    cc.objectTable[0].shows.size() == 2 && !cc.objectTable[0].samples.empty();
                const std::vector<wmove::DrawnObject> w0 = wmove::ObjectsForWindow(cc, 500.0, 0);
                const std::vector<wmove::DrawnObject> w1 = wmove::ObjectsForWindow(cc, 500.0, 1);
                const std::vector<wmove::DrawnObject> late = wmove::ObjectsForWindow(cc, 1500.0, 1);
                const wmove::platform::Rect vs = wmove::platform::VirtualScreenRect();
                const double screenW = static_cast<double>(vs.right - vs.left);
                const bool okPlay = w0.size() == 1 && w1.empty() && late.size() == 1 &&
                                    w0[0].space == 1 &&
                                    std::fabs(w0[0].x - 0.2 * screenW) < 2.0;
                if (!okShows || !okCompiled || !okPlay) {
                    printf("[FAIL] showObject: parsed=%d compiled=%d play=%d x=%.4f\n",
                           okShows ? 1 : 0, okCompiled ? 1 : 0, okPlay ? 1 : 0,
                           w0.empty() ? -1.0 : w0[0].x);
                    ++failures;
                } else {
                    printf("[OK] showObject/obj animate: 2 spans, x ramps 0.1->0.3, "
                           "window switch at 1.0 s\n");
                }
            }
        }

        // 13d2) six-group syntax: colour resource, template + override, layer,
        // anchor/center, border, font.
        {
            const wchar_t* groupedChart =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.4, height: 0.3, layer: 0)\n"
                L"bindWindow(index: 0, target: self)\n"
                L"createColor(index: 0, type: pure, rgb: \"#3366CC\", transparent: 0)\n"
                L"createColor(index: 1, colorTemplate: sunset)\n"
                L"createColor(index: 2, type: gradient, gradientType: linear, direction: 90, "
                L"colorGroup((0.0, \"#000000\", 0), (1.0, \"#FFFFFF\", 1)))\n"
                L"createObject(index: 0, template: rect, x: 0.05, y: 0.05, width: 0.3, "
                L"height: 0.2, color: 0)\n"
                L"createObject(index: 1, size: (width: 0.2, height: 0.2), "
                L"position: (x: 0.5, y: 0.5, layer: -5, anchor: (0.5, 0.5), "
                L"center: (0.25, 0.25)), "
                L"fill: (type: color, color: 2), "
                L"border: (type: line, lineType: dashed, color: 0, thick: 2px), "
                L"text: (content: \"六组\", align: left, margin: (0.01, 0.02), color: 0, "
                L"font: (family: \"Segoe UI\", size: 0.1pt, weight: bold, italic: true)), "
                L"shape: (type: rounded, radius: 0.1), space: view, window: 0)\n"
                L"createObject(index: 2, template: round, x: 0.8, y: 0.3, width: 0.1, "
                L"height: 0.1, color: 1, "
                L"override: (position: (x: 0.7, y: 0.3), size: (width: 0.12, "
                L"height: 0.12)))\n";
            wmove::Chart gc;
            std::wstring err;
            if (!wmove::ParseChartText(groupedChart, gc, err)) {
                printf("[FAIL] six-group syntax: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                int stage = 0;
                bool ok = gc.objects.size() == 3 && gc.colors.size() == 3;
                if (ok) {
                    stage = 1;
                    const wmove::ChartColor& lin = gc.colors[2];
                    ok = lin.kind == wmove::ColorKind::Linear &&
                         std::fabs(lin.direction - 90.0) < 1e-9 && lin.stops.size() == 2 &&
                         lin.stops[1].a == 0;
                    const wmove::ChartColor& sun = gc.colors[1];
                    ok = ok && sun.kind == wmove::ColorKind::Linear &&
                         sun.stops.size() == 4 &&
                         std::fabs(sun.stops[0].ratio - 0.0) < 1e-9;
                }
                if (ok) {
                    stage = 2;
                    const wmove::ChartObject* o1 = gc.FindObject(1);
                    ok = o1 != nullptr && std::fabs(o1->layer + 5.0) < 1e-9 &&
                         std::fabs(o1->anchorX - 0.5) < 1e-9 &&
                         std::fabs(o1->centerX - 0.25) < 1e-9 &&
                         o1->fillKind == wmove::FillKind::Color &&
                         o1->borderKind == wmove::BorderKind::Line &&
                         o1->borderLine == wmove::BorderLine::Dashed &&
                         std::fabs(o1->borderThick - 2.0) < 1e-9 &&
                         o1->fontFamily == L"Segoe UI" && o1->hasFontSize &&
                         o1->fontSizePercent && o1->italic && o1->fontWeight > 0 &&
                         o1->textAlign == wmove::TextAlign::Left;
                }
                if (ok) {
                    stage = 3;
                    const wmove::ChartObject* o2 = gc.FindObject(2);
                    ok = o2 != nullptr && std::fabs(o2->x - 0.7) < 1e-9 &&
                         std::fabs(o2->width - 0.12) < 1e-9;
                }
                const wmove::CompiledChart cc = wmove::CompileChart(gc);
                const std::vector<wmove::DrawnObject> drawn =
                    wmove::ObjectsForWindow(cc, 0.0, 0);
                if (ok) {
                    stage = 4;
                    ok = drawn.size() == 3 && std::fabs(drawn[0].layer + 5.0) < 1e-9 &&
                         std::fabs(drawn[0].x - 0.4) < 1e-9 &&
                         std::fabs(drawn[0].centerX - 0.25) < 1e-9 &&
                         drawn[0].fillKind == static_cast<int>(wmove::FillKind::Color) &&
                         drawn[0].borderLine == static_cast<int>(wmove::BorderLine::Dashed) &&
                         drawn[0].fontFamily == L"Segoe UI";
                }
                if (!ok) {
                    printf("[FAIL] six-group object: stage %d (drawn=%zu x=%.4f layer=%.2f "
                           "center=%.2f fill=%d line=%d)\n",
                           stage, drawn.size(), drawn.empty() ? -1.0 : drawn[0].x,
                           drawn.empty() ? 0.0 : drawn[0].layer,
                           drawn.empty() ? 0.0 : drawn[0].centerX,
                           drawn.empty() ? -9 : drawn[0].fillKind,
                           drawn.empty() ? -9 : drawn[0].borderLine);
                    ++failures;
                } else {
                    printf("[OK] six-group object: groups, colour gradient, template + override, "
                           "layer/anchor sampled\n");
                }
            }
        }

        // 13e) transform(…) { A } { B }: two trajectories in different systems,
        // blended around offset with an overlay zone.
        {
            std::wstring curveWhy;
            RegisterTestCurves(curveWhy);
            const wchar_t* pairChart =
                L"#plugin selftest-curves(1.0)\n"
                L"Units:ms\nDuration:4000\nCoordUnits:px\n"
                L"createWindow(index: 0, x: 100, y: 100, width: 200, height: 100, layer: 0)\n"
                L"createWindow(index: 1, x: 900, y: 400, width: 200, height: 100, layer: 1)\n"
                L"tangent(group: 2, mod: crossfade)\n"
                L"transform(overlay: 0.4, offset: 0.5, group: 2)\n"
                L"{\n"
                L"    <transform:(screen, screen)>\n"
                L"    movePosition(0, 4000, 300, 300, 900, 300)\n"
                L"}\n"
                L"{\n"
                L"    <transform:((window,1), (window,1))>\n"
                L"    movePosition(0, 4000, -100, 0, 0, 0)\n"
                L"}\n";
            wmove::Chart pc;
            std::wstring err;
            if (!ParseCase(pairChart, pc, err)) {
                printf("[FAIL] transform blocks: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else if (pc.transforms.size() != 1 || pc.transforms[0].group != 2) {
                printf("[FAIL] transform blocks: %zu pair(s)\n", pc.transforms.size());
                ++failures;
            } else {
                const wmove::ChartSample s0 = wmove::SampleChart(pc, 0.0, 0);
                const wmove::ChartSample sm = wmove::SampleChart(pc, 2000.0, 0);
                const wmove::ChartSample s1 = wmove::SampleChart(pc, 4000.0, 0);
                const bool ok =
                    s0.hasPosition && std::fabs(s0.x - 300.0) < 2.0 &&
                    std::fabs(s0.y - 300.0) < 2.0 && sm.hasPosition &&
                    std::fabs(sm.x - 775.0) < 30.0 && std::fabs(sm.y - 375.0) < 30.0 &&
                    s1.hasPosition && std::fabs(s1.x - 1000.0) < 2.0 &&
                    std::fabs(s1.y - 450.0) < 2.0;
                if (!ok) {
                    printf("[FAIL] transform blend: (%.1f,%.1f) (%.1f,%.1f) (%.1f,%.1f)\n",
                           s0.x, s0.y, sm.x, sm.y, s1.x, s1.y);
                    ++failures;
                } else {
                    printf("[OK] transform blocks: leaves screen path and enters window(1) path\n");
                }
            }
        }

        // 13f) new block syntax: <window=(1), transform=(screen, window(0))>{ … }~>{ … }
        {
            std::wstring curveWhy;
            RegisterTestCurves(curveWhy);
            const wchar_t* pairChart =
                L"#plugin selftest-curves(1.0)\n"
                L"Units:ms\nDuration:4000\nCoordUnits:px\n"
                L"createWindow(index: 0, x: 100, y: 100, width: 200, height: 100, layer: 0)\n"
                L"createWindow(index: 1, x: 900, y: 400, width: 200, height: 100, layer: 1)\n"
                L"tangent(group: 2, mod: crossfade)\n"
                L"<window=(0), transform=(screen, window(1)), overlay=0.4, offset=0.5>{ =[group:2]\n"
                L"    movePosition(0, 4000, 300, 300, 900, 300)\n"
                L"}~>{\n"
                L"    movePosition(0, 4000, -100, 0, 0, 0)\n"
                L"}\n";
            wmove::Chart pc;
            std::wstring err;
            if (!ParseCase(pairChart, pc, err)) {
                printf("[FAIL] transform blocks (new syntax): ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else if (pc.transforms.size() != 1 || pc.transforms[0].group != 2 ||
                       pc.transforms[0].tracks.size() != 1 ||
                       pc.transforms[0].tracks[0].index != 0 ||
                       pc.transforms[0].tracks[0].coordA.kind != wmove::CoordKind::Screen ||
                       pc.transforms[0].tracks[0].coordB.kind != wmove::CoordKind::Window ||
                       pc.transforms[0].tracks[0].coordB.index != 1) {
                printf("[FAIL] transform blocks (new syntax): %zu pair(s)\n",
                       pc.transforms.size());
                ++failures;
            } else {
                const wmove::ChartSample s0 = wmove::SampleChart(pc, 0.0, 0);
                const wmove::ChartSample sm = wmove::SampleChart(pc, 2000.0, 0);
                const wmove::ChartSample s1 = wmove::SampleChart(pc, 4000.0, 0);
                const bool ok =
                    s0.hasPosition && std::fabs(s0.x - 300.0) < 2.0 &&
                    std::fabs(s0.y - 300.0) < 2.0 && sm.hasPosition &&
                    std::fabs(sm.x - 775.0) < 30.0 && std::fabs(sm.y - 375.0) < 30.0 &&
                    s1.hasPosition && std::fabs(s1.x - 1000.0) < 2.0 &&
                    std::fabs(s1.y - 450.0) < 2.0;
                if (!ok) {
                    printf("[FAIL] transform blend (new syntax): (%.1f,%.1f) (%.1f,%.1f) (%.1f,%.1f)\n",
                           s0.x, s0.y, sm.x, sm.y, s1.x, s1.y);
                    ++failures;
                } else {
                    printf("[OK] transform blocks (new syntax): }~>{ switches screen -> window(1)\n");
                }
            }
        }

        // 13f1) A pair drives every position animation, not just a window's path:
        // an object's x is a position too, and a pair is a crossing of two systems,
        // so the two ends of an object's axis are read where each side says they
        // are. Window 1 sits 700 px to the right of window 0, so the same numbers
        // written in window(1) land 700 px further right than in screen.
        {
            const wchar_t* pairBody =
                L"Units:ms\nDuration:2000\nCoordUnits:px\n"
                L"createWindow(index: 0, x: 200, y: 100, width: 800, height: 600, layer: 0)\n"
                L"createWindow(index: 1, x: 900, y: 400, width: 200, height: 100, layer: 1)\n"
                L"createColor(index: 1, type: pure, rgb: \"#4CC9F0\", transparent: 0)\n"
                L"createObject(index: 0, window: 0, space: view,\n"
                L"             shape: (type: rect),\n"
                L"             size: (width: 120, height: 120),\n"
                L"             position: (x: 60, y: 60, layer: 0),\n"
                L"             fill: (type: color, color: 1))\n";
            const wchar_t* objPair =
                L"<transform=(window(1), screen)>{\n"
                L"    animateParameter(0, 2000, object: obj(0), parameter: (object.x, object.y),\n"
                L"                     value: ((60, 60), (160, 160)))\n"
                L"}~>{\n"
                L"    animateParameter(0, 2000, object: obj(0), parameter: (object.x, object.y),\n"
                L"                     value: ((900, 300), (1000, 400)))\n"
                L"}\n";
            wmove::Chart oc;
            std::wstring objErr;
            const bool built = ParseCase(std::wstring(pairBody) + objPair, oc, objErr) &&
                               oc.transforms.size() == 1 && oc.transforms[0].tracks.size() == 2;
            const wmove::ObjectGeometry g0 = wmove::SampleObject(oc, 0.0, 0);
            const wmove::ObjectGeometry gm = wmove::SampleObject(oc, 1000.0, 0);
            const wmove::ObjectGeometry g1 = wmove::SampleObject(oc, 2000.0, 0);
            // Window 1 is anchored at (1000, 450) and window 0 at (200, 100), so
            // the same numbers written on side A land 800 px right and 350 px down
            // compared with the screen: reading a side in a system moves the point,
            // it does not reinterpret the unit. In screen px A runs x 1060 -> 1160
            // and B runs 1100 -> 1200, so the blend reads 1060 -> 1130 -> 1200 and
            // the object, anchored at x = 200, reports 860 -> 930 -> 1000;
            // likewise y 410 -> 405 -> 400.
            const bool blended = built && std::fabs(g0.x - 860.0) < 1.0 &&
                                 std::fabs(gm.x - 930.0) < 1.0 &&
                                 std::fabs(g1.x - 1000.0) < 1.0 && !g0.xPercent &&
                                 std::fabs(g0.y - 410.0) < 1.0 &&
                                 std::fabs(gm.y - 405.0) < 1.0 &&
                                 std::fabs(g1.y - 400.0) < 1.0;
            // A statement with no position has no side, so it is not quietly played
            // as an ordinary animation inside a pair.
            wmove::Chart bc;
            std::wstring sizeErr;
            const bool refused =
                !ParseCase(std::wstring(pairBody) +
                               L"<transform=(screen, screen)>{\n"
                               L"    controlSize(0, 2000, 100, 100, 200, 200)\n"
                               L"}~>{\n"
                               L"    controlSize(0, 2000, 0, 0, 10, 10)\n"
                               L"}\n",
                           bc, sizeErr) &&
                sizeErr.find(L"WM6005") != std::wstring::npos;
            if (!blended || !refused) {
                printf("[FAIL] transform covers object position: built %d tracks %zu, x %.3f "
                       "%.3f %.3f, size refused %d (%ls)\n",
                       built ? 1 : 0, oc.transforms.empty() ? 0 : oc.transforms[0].tracks.size(),
                       g0.x, gm.x, g1.x, refused ? 1 : 0, objErr.c_str());
                ++failures;
            } else {
                printf("[OK] transform covers object position: the two ends meet in screen px "
                       "across systems, a size has no side\n");
            }
        }

        // 13f1b) One axis of one window, written with animateParameter, is a
        // position too: a pair may drive it, and it crosses systems like the rest.
        // A reads in window(1) (anchor x = 1000), B reads in screen, so the axis
        // slides 1060 -> 1030 -> 1000 while y keeps the declared 100.
        {
            const wchar_t* axisChart =
                L"Units:ms\nDuration:2000\nCoordUnits:px\n"
                L"createWindow(index: 0, x: 200, y: 100, width: 800, height: 600, layer: 0)\n"
                L"createWindow(index: 1, x: 900, y: 400, width: 200, height: 100, layer: 1)\n"
                L"<transform=(window(1), screen)>{\n"
                L"    animateParameter(0, 2000, object: window(0), parameter: x,\n"
                L"                     value: (60, 160))\n"
                L"}~>{\n"
                L"    animateParameter(0, 2000, object: window(0), parameter: x,\n"
                L"                     value: (900, 1000))\n"
                L"}\n";
            wmove::Chart ac;
            std::wstring axisErr;
            const bool built = ParseCase(axisChart, ac, axisErr) && ac.transforms.size() == 1 &&
                               ac.transforms[0].tracks.size() == 1 &&
                               ac.transforms[0].tracks[0].kind == wmove::BlendKind::WindowAxis;
            const wmove::ChartSample a0 = wmove::SampleChart(ac, 0.0, 0);
            const wmove::ChartSample am = wmove::SampleChart(ac, 1000.0, 0);
            const wmove::ChartSample a1 = wmove::SampleChart(ac, 2000.0, 0);
            const bool blended = built && std::fabs(a0.x - 1060.0) < 1.0 &&
                                 std::fabs(am.x - 1030.0) < 1.0 &&
                                 std::fabs(a1.x - 1000.0) < 1.0 && a0.hasX && a1.hasX &&
                                 // y is not written by this pair, so the sample
                                 // leaves it alone and the window keeps its own.
                                 !a0.hasY && !a1.hasY;
            // A size is not a position, even when it is written the same way.
            wmove::Chart sc;
            std::wstring widthErr;
            const bool refused =
                !ParseCase(L"Units:ms\nDuration:2000\nCoordUnits:px\n"
                           L"createWindow(index: 0, x: 200, y: 100, width: 800, height: 600, layer: 0)\n"
                           L"<transform=(screen, screen)>{\n"
                           L"    animateParameter(0, 2000, object: window(0), parameter: width,\n"
                           L"                     value: (100, 200))\n"
                           L"}~>{\n"
                           L"    animateParameter(0, 2000, object: window(0), parameter: width,\n"
                           L"                     value: (10, 20))\n"
                           L"}\n",
                           sc, widthErr) &&
                widthErr.find(L"WM6005") != std::wstring::npos;
            if (!blended || !refused) {
                printf("[FAIL] transform covers a window axis: built %d tracks %zu, x %.1f %.1f "
                       "%.1f y %.1f, width refused %d (%ls)\n",
                       built ? 1 : 0, ac.transforms.empty() ? 0 : ac.transforms[0].tracks.size(),
                       a0.x, am.x, a1.x, a0.y, refused ? 1 : 0, axisErr.c_str());
                ++failures;
            } else {
                printf("[OK] transform covers a window axis: animateParameter(x) crosses systems, "
                       "a width has no side\n");
            }
        }

        // 13f2) Angle brackets belong at the start of a line. The trailing form
        // used to be legal too; two spellings of the same scope meant every
        // reader had to know both, so the old one is now a pointed error.
        {
            const wchar_t* tailChart =
                L"Units:ms\nDuration:1000\n"
                L"createWindow(index: 0, x: 0, y: 0, width: 100, height: 100, layer: 0)\n"
                L"movePosition(0, 1000, 0, 0, 100, 100)<transform:(screen, screen)>\n";
            wmove::Chart tc;
            std::wstring tailErr;
            const bool refused = !wmove::ParseChartText(tailChart, tc, tailErr) &&
                                 tailErr.find(L"尖括号要写在行首") != std::wstring::npos;
            if (!refused) {
                printf("[FAIL] trailing angle tag: ");
                WriteStdout(tailErr);
                printf("\n");
                ++failures;
            } else {
                printf("[OK] trailing angle tag refused: brackets go at the start of the line\n");
            }
        }

        // 13g) inline units: chart-wide beat/percent with local ms/s/px/pt.
        {
            const wchar_t* unitChart =
                L"Units:beat\nBPM:120\nCoordUnits:percent\nDuration:2s\nAudioOffset:500\n"
                L"createWindow(index: 0, x: 100px, y: 0.1, width: 640px, height: 0.2, layer: 0)\n"
                L"createObject(index: 0, window: 0, space: view, "
                L"size: (width: 480px, height: 0.12pt), "
                L"position: (x: 32px, y: 0.1pt), text: (content: \"u\"))\n"
                L"movePosition(0ms, 500ms, 0.1, 0.2, 100px, 300px)=[group:1, 0ms, 2s]\n"
                L"controlSize(1s, 2s, 0.2pt, 0.3pt, 480px, 240px)=[group:2]\n"
                L"animateParameter(0s, 1s, object: obj(0), parameter: x, value: (32px, 96px))\n"
                L"showObject(0s, 1.5s, object: 0, window: 0)\n";
            wmove::Chart uc;
            std::wstring err;
            if (!wmove::ParseChartText(unitChart, uc, err)) {
                printf("[FAIL] units: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                const wmove::platform::Rect vs = wmove::platform::VirtualScreenRect();
                const double vh = static_cast<double>(vs.bottom - vs.top);
                const wmove::ChartSample mid = wmove::SampleChart(uc, 500.0, 0);
                const wmove::Group* g1 = uc.FindGroup(1);
                const bool okParse =
                    std::fabs(uc.durationMs - 2000.0) < 1.0 && uc.audioOffsetMs == 500 &&
                    uc.windows.size() == 1 && uc.windows[0].x == 100 &&
                    std::fabs(uc.windows[0].y - 0.1 * vh) < 2.0 &&
                    uc.windows[0].width == 640 &&
                    uc.objects.size() == 1 && !uc.objects[0].xPercent &&
                    uc.objects[0].yPercent && !uc.objects[0].wPercent &&
                    uc.objects[0].hPercent && uc.clocks[0].shows.size() == 1 &&
                    std::fabs(uc.clocks[0].shows[0].endMs - 1500.0) < 1.0 &&
                    g1 != nullptr && std::fabs(g1->endMs - 2000.0) < 1.0 &&
                    uc.clocks[0].objParams.size() == 1 &&
                    !uc.clocks[0].objParams[0].percent;
                const bool okSample =
                    mid.hasPosition && std::fabs(mid.x - 100.0) < 2.0 &&
                    std::fabs(mid.y - 300.0) < 2.0;
                const wmove::CompiledChart cc = wmove::CompileChart(uc);
                const std::vector<wmove::DrawnObject> d0 =
                    wmove::ObjectsForWindow(cc, 500.0, 0);
                const bool okPlay =
                    d0.size() == 1 && !d0[0].xPercent && d0[0].yPercent &&
                    !d0[0].wPercent && d0[0].hPercent && std::fabs(d0[0].x - 64.0) < 2.0;
                if (!okParse || !okSample || !okPlay) {
                    printf("[FAIL] units: parse=%d sample=%d play=%d x=%.1f\n",
                           okParse ? 1 : 0, okSample ? 1 : 0, okPlay ? 1 : 0,
                           d0.empty() ? -1.0 : d0[0].x);
                    ++failures;
                } else {
                    printf("[OK] units: beat chart takes 2s Duration, 500ms move, 100px x, "
                           "view object mixes px/pt, group 0ms..2s\n");
                }
            }
        }

        // 13h) the other direction: ppm chart with a local pt coordinate and bt times.
        {
            const wchar_t* mixChart =
                L"Units:ms\nBPM:120\nCoordUnits:px\nDuration:4bt\n"
                L"createWindow(index: 0, x: 0.1pt, y: 50px, width: 0.2pt, height: 100px, layer: 0)\n"
                L"movePosition(0, 1bt, 10px, 20px, 100px, 120px)\n";
            wmove::Chart mc;
            std::wstring err;
            if (!wmove::ParseChartText(mixChart, mc, err)) {
                printf("[FAIL] units (ms/base): ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                const wmove::platform::Rect vs = wmove::platform::VirtualScreenRect();
                const double vw = static_cast<double>(vs.right - vs.left);
                const wmove::ChartSample end = wmove::SampleChart(mc, 500.0, 0);
                const bool ok =
                    std::fabs(mc.durationMs - 2000.0) < 1.0 &&
                    std::fabs(mc.windows[0].x - 0.1 * vw) < 2.0 &&
                    std::fabs(mc.windows[0].width - 0.2 * vw) < 2.0 &&
                    end.hasPosition && std::fabs(end.x - 100.0) < 2.0 &&
                    std::fabs(end.y - 120.0) < 2.0 &&
                    std::fabs(mc.clocks[0].moves[0].endMs - 500.0) < 1.0;
                if (!ok) {
                    printf("[FAIL] units (ms/base): duration=%.0f wx=%.1f ww=%.1f end=(%.1f,%.1f)\n",
                           mc.durationMs, static_cast<double>(mc.windows[0].x),
                           static_cast<double>(mc.windows[0].width), end.x, end.y);
                    ++failures;
                } else {
                    printf("[OK] units: ms/px chart takes 4bt=2s, 0.1pt x, 1bt move\n");
                }
            }
        }

        // 13i) an object without window belongs to the screen and shows in every
        // stage window.
        {
            const wchar_t* freeChart =
                L"Units:ms\nDuration:1000\n"
                L"createWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, layer: 0)\n"
                L"createWindow(index: 1, x: 500px, y: 100px, width: 200px, height: 100px, layer: 0)\n"
                L"createObject(index: 0, size: (width: 100px, height: 50px), "
                L"position: (x: 50px, y: 50px), text: (content: \"x\"))\n";
            wmove::Chart fc;
            std::wstring err;
            if (!wmove::ParseChartText(freeChart, fc, err)) {
                printf("[FAIL] object without window: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                const wmove::CompiledChart cc = wmove::CompileChart(fc);
                const std::vector<wmove::DrawnObject> a = wmove::ObjectsForWindow(cc, 0.0, 0);
                const std::vector<wmove::DrawnObject> b = wmove::ObjectsForWindow(cc, 0.0, 1);
                const bool ok =
                    fc.objects.size() == 1 && fc.objects[0].window < 0 &&
                    a.size() == 1 && b.size() == 1 &&
                    std::fabs(a[0].x - 50.0) < 2.0 && std::fabs(a[0].y - 50.0) < 2.0 &&
                    a[0].space == 1 && b[0].space == 1;
                if (!ok) {
                    printf("[FAIL] object without window: a=%d b=%d x=%.1f\n",
                           static_cast<int>(a.size()), static_cast<int>(b.size()),
                           a.empty() ? -1.0 : a[0].x);
                    ++failures;
                } else {
                    printf("[OK] object without window: screen coords, both stage windows\n");
                }
            }
        }

        // 13j) screen is window(-1): reference=screen and reference=-1 both mean
        // the fixed top-left of the virtual desktop, no window offset added.
        {
            const wchar_t* head =
                L"Units:ms\nDuration:2000\n"
                L"createWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, layer: 0)\n";
            const wchar_t* a =
                L"<window=(0), reference=screen>\n"
                L"movePosition(0, 1000, 10px, 20px, 500px, 20px)\n";
            const wchar_t* b =
                L"<window=(0), reference=-1>\n"
                L"movePosition(0, 1000, 10px, 20px, 500px, 20px)\n";
            wmove::Chart ca;
            wmove::Chart cb;
            std::wstring ea;
            std::wstring eb;
            if (!wmove::ParseChartText(std::wstring(head) + a, ca, ea) ||
                !wmove::ParseChartText(std::wstring(head) + b, cb, eb)) {
                printf("[FAIL] reference=screen / -1 parse: ");
                WriteStdout(ea.empty() ? eb : ea);
                printf("\n");
                ++failures;
            } else {
                const wmove::ChartSample sa = wmove::SampleChart(ca, 500.0, 0);
                const wmove::ChartSample sb = wmove::SampleChart(cb, 500.0, 0);
                const bool ok = sa.hasPosition && sb.hasPosition &&
                                sa.center.x == sb.center.x && sa.center.y == sb.center.y &&
                                std::fabs(sa.center.x - 255.0) < 2.0;
                if (!ok) {
                    printf("[FAIL] reference=screen: screen=(%ld,%ld) minus1=(%ld,%ld)\n",
                           static_cast<long>(sa.center.x), static_cast<long>(sa.center.y),
                           static_cast<long>(sb.center.x), static_cast<long>(sb.center.y));
                    ++failures;
                } else {
                    printf("[OK] reference=screen == reference=-1: fixed screen top-left\n");
                }
            }
        }

        // 13k) transform window(-1) is screen; a window's optional anchor moves
        // the reference point without touching its initial left/top rect.
        {
            const wchar_t* t1 =
                L"Units:ms\nDuration:1000\n"
                L"createWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, layer: 0)\n"
                L"<transform=(window(-1), screen)>\n"
                L"movePosition(0, 1000, 0, 0, 100px, 0)\n";
            const wchar_t* t2 =
                L"Units:ms\nDuration:1000\n"
                L"createWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, layer: 0)\n"
                L"<transform=(screen, screen)>\n"
                L"movePosition(0, 1000, 0, 0, 100px, 0)\n";
            wmove::Chart c1;
            wmove::Chart c2;
            std::wstring e1;
            std::wstring e2;
            if (!wmove::ParseChartText(t1, c1, e1) || !wmove::ParseChartText(t2, c2, e2)) {
                printf("[FAIL] window(-1) transform parse: ");
                WriteStdout(e1.empty() ? e2 : e1);
                printf("\n");
                ++failures;
            } else {
                const wmove::ChartSample s1 = wmove::SampleChart(c1, 500.0, 0);
                const wmove::ChartSample s2 = wmove::SampleChart(c2, 500.0, 0);
                const bool ok = s1.hasPosition && s2.hasPosition &&
                                s1.center.x == s2.center.x && s1.center.y == s2.center.y &&
                                std::fabs(s1.center.x - 50.0) < 2.0;
                if (!ok) {
                    printf("[FAIL] window(-1) transform: (%ld,%ld) vs (%ld,%ld)\n",
                           static_cast<long>(s1.center.x), static_cast<long>(s1.center.y),
                           static_cast<long>(s2.center.x), static_cast<long>(s2.center.y));
                    ++failures;
                } else {
                    printf("[OK] transform window(-1) == screen: same path\n");
                }
            }
        }

        {
            const wchar_t* tail =
                L"createWindow(index: 1, x: 400px, y: 100px, width: 200px, height: 100px, layer: 0)\n"
                L"<window=(1), reference=0>\n"
                L"movePosition(0, 1000, 0, 0, 0, 0)\n";
            const wchar_t* anchored =
                L"Units:ms\nDuration:1000\n"
                L"createWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, "
                L"layer: 0, anchor: top-left)\n";
            const wchar_t* centred =
                L"Units:ms\nDuration:1000\n"
                L"createWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, layer: 0)\n";
            wmove::Chart ca;
            wmove::Chart cc;
            std::wstring ea;
            std::wstring ec;
            if (!wmove::ParseChartText(std::wstring(anchored) + tail, ca, ea) ||
                !wmove::ParseChartText(std::wstring(centred) + tail, cc, ec)) {
                printf("[FAIL] window anchor parse: ");
                WriteStdout(ea.empty() ? ec : ea);
                printf("\n");
                ++failures;
            } else {
                const wmove::ChartSample sa = wmove::SampleChart(ca, 500.0, 1);
                const wmove::ChartSample sc = wmove::SampleChart(cc, 500.0, 1);
                const bool ok = sa.hasPosition && sc.hasPosition &&
                                std::fabs(sa.center.x - 100.0) < 2.0 &&
                                std::fabs(sa.center.y - 100.0) < 2.0 &&
                                std::fabs(sc.center.x - 200.0) < 2.0 &&
                                std::fabs(sc.center.y - 150.0) < 2.0;
                if (!ok) {
                    printf("[FAIL] window anchor: top-left=(%ld,%ld) centre=(%ld,%ld)\n",
                           static_cast<long>(sa.center.x), static_cast<long>(sa.center.y),
                           static_cast<long>(sc.center.x), static_cast<long>(sc.center.y));
                    ++failures;
                } else {
                    printf("[OK] window anchor: top-left refs (100,100), default refs (200,150)\n");
                }
            }
        }

        struct BindBad { const wchar_t* text; const wchar_t* needle; const char* what; };
        const BindBad bindBad[] = {
            { L"Units:ms\nDuration:1000\nbindWindow(index: 0)\n",
              L"必须指定 target", "bindWindow missing target" },
            { L"Units:ms\nDuration:1000\nbindWindow(index: 0, target: \"\")\n",
              L"不能是空标题", "bindWindow empty title" },
            { L"Units:ms\nDuration:1000\nbindWindow(index: 0, target: \"a\")\n"
              L"bindWindow(index: 0, target: \"b\")\n",
              L"重复了", "bindWindow duplicate index" },
            { L"Units:ms\nDuration:1000\nbindWindow(index: 300, target: \"a\")\n",
              L"0 到 255", "bindWindow bad index" },
            { L"Units:ms\nDuration:1000\nbindWindow(index: 0, target: \"a\", match: strict)\n",
              L"只能是 fuzzy", "bindWindow bad match" },
            { L"Units:ms\nDuration:1000\nbindWindow(index: 0, target: \"a\", hwnd: 1)\n",
              L"只按标题绑定", "bindWindow hwnd param" },
            { L"Units:ms\nDuration:1000\n<window=(1)>\nbindWindow(index: 0, target: \"a\")\n",
              L"不能用 <window", "bindWindow with window scope" },
        };
        for (const BindBad& b : bindBad) {
            wmove::Chart c;
            std::wstring err;
            if (wmove::ParseChartText(b.text, c, err)) {
                printf("[FAIL] accepted: %s\n", b.what);
                ++failures;
            } else if (err.find(b.needle) == std::wstring::npos) {
                printf("[FAIL] wrong error for %s: ", b.what);
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                printf("[OK] rejected: %s\n", b.what);
            }
        }

        struct Bad { const wchar_t* text; const wchar_t* needle; const char* what; };
        const Bad bad[] = {
            { L"Units:ms\nDuration:2000\nmovePosition(0, 2000, 100, 500, 900, 500)\n"
              L"adjustClock(0, 500, number: 0, bpm: (200, 100))\n",
              L"主计时器", "adjusting the master clock" },
            { L"Units:ms\nDuration:3000\nmovePosition(0, 3000, 100, 500, 900, 500)\n"
              L"createClock(number: 2, start: 0)\n"
              L"adjustClock(500, 1000, number: 2, start: (100, 200))\n",
              L"不该随时间变", "changing a clock's identity" },
            { L"Units:ms\nDuration:1000\ncreateClock(number: 2, priority: high)\n",
              L"priority 要是", "createClock bad priority" },
            { L"Units:ms\nDuration:2000\nmovePosition(0, 2000, 100, 500, 900, 500)\n"
              L"createClock(number: 2, start: 500)\n"
              L"adjustClock(0, 100, number: 7, bpm: (200, 100))\n",
              L"找不到", "adjusting an undefined clock" },
        };
        for (const Bad& b : bad) {
            wmove::Chart c;
            std::wstring err;
            if (wmove::ParseChartText(b.text, c, err)) {
                printf("[FAIL] accepted: %s\n", b.what);
                ++failures;
            } else if (err.find(b.needle) == std::wstring::npos) {
                printf("[FAIL] wrong error for %s: ", b.what);
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                printf("[OK] rejected: %s\n", b.what);
            }
        }

        const wchar_t* clipped =
            L"Units:ms\nDuration:2000\nmovePosition(0, 2000, 100, 500, 900, 500)\n"
            L"createClock(number: 2, start: 100, duration: 500)\n"
            L"<clock=2>\n"
            L"movePosition(0, 1000, 100, 200, 500, 200)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(clipped, c, error)) {
            printf("[FAIL] clipped chart rejected: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else {
            const wmove::ChartSample inside = wmove::SampleChart(c, 300.0);   // local 200
            const wmove::ChartSample after = wmove::SampleChart(c, 700.0);    // clock gone
            if (!inside.hasPosition || inside.center.y != 200 || !after.hasPosition ||
                after.center.y != 500) {
                fail("a statement past the clock's life should be cut, not rejected");
            } else {
                printf("[OK] statement longer than its clock is cut where the clock ends\n");
            }
        }
    }

    // 7e) Operation groups: a statement-level tag and a block-level tag both stick.
    {
        const wchar_t* groupChart =
            L"Units:ms\n"
            L"Duration:3000\n"
            L"movePosition(0, 1000, 100, 500, 500, 500)=[group:1]\n"
            L"controlSize(0, 1000, 400, 300, 500, 350)=[group:1]\n"
            L"createClock(number: 1)\n"
            L"<clock=1>{\n"
            L"movePosition(0, 800, 500, 500, 800, 500)\n"
            L"}=[group:2]\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(groupChart, c, error)) {
            printf("[FAIL] group chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else if (c.groups.size() != 2 || c.groups[0].number != 1 ||
                   c.groups[1].number != 2 ||
                   c.GroupMemberCount(1) != 2 || c.GroupMemberCount(2) != 1 ||
                   c.clocks[1].moves.at(0).group != 2) {
            fail("groups should collect 2 statements and the tagged block");
        } else {
            printf("[OK] groups: 1 has 2 statements, block tagged =[group:2]\n");
        }

        struct Bad { const wchar_t* text; const wchar_t* needle; const char* what; };
        const Bad bad[] = {
            { L"Units:ms\nDuration:1000\nmovePosition(0, 1000, 100, 500, 500, 500)=[group:0]\n",
              L"1 到 64", "group number 0" },
            { L"Units:ms\nDuration:1000\ncreateClock(number: 1)=[group:1]\n"
              L"movePosition(0, 1000, 100, 500, 500, 500)\n",
              L"只能加在", "tag on createClock" },
            { L"Units:ms\nDuration:1000\nmovePosition(0, 1000, 100, 500, 500, 500)=[operation:0]\n",
              L"1 到 64", "operation number 0" },
            { L"Units:ms\nDuration:1000\ncreateClock(number: 1)\n<clock=1>{=[operation:1]\n"
              L"movePosition(0, 1000, 100, 500, 500, 500)\n}\n",
              L"只作用在单条语句", "step on the opening brace" },
        };
        for (const Bad& b : bad) {
            wmove::Chart bc;
            std::wstring err;
            // Through the front end, not the bare parser: two of these cases
            // declare a plugin to reach the error they are really about.
            if (ParseCase(b.text, bc, err)) {
                printf("[FAIL] accepted: %s\n", b.what);
                ++failures;
            } else if (err.find(b.needle) == std::wstring::npos) {
                printf("[FAIL] wrong error for %s: ", b.what);
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                printf("[OK] rejected: %s\n", b.what);
            }
        }
    }


    // 7f) tangent(group: N, mod: sine) eases the whole group. Sine at u=0.25 is
    //     0.5 - 0.5*cos(45 deg) = 0.1464, so a 100->500 line lands on 159, not 200.
    //     The curve itself is a plugin's now, so the chart declares one; the
    //     arithmetic is unchanged, the supplier is not.
    {
        std::wstring curveWhy;
        const bool curvesReady = RegisterTestCurves(curveWhy);
        const wchar_t* sineChart =
            L"#plugin selftest-curves(1.0)\n"
            L"Units:ms\nDuration:2000\n"
            L"movePosition(0, 1000, 100, 500, 500, 500)=[group:1]\n"
            L"movePosition(1000, 2000, 100, 700, 500, 700)\n"
            L"tangent(group: 1, mod: sine)\n";
        wmove::Chart c;
        if (!curvesReady || !ParseCase(sineChart, c, error)) {
            printf("[FAIL] sine chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        } else if (c.groups.empty() || c.groups[0].curve.name != L"sine" ||
                   c.groups[0].curve.fn == nullptr ||
                   c.groups[0].startMs > 0.5 ||
                   (c.groups[0].endMs < 999.5 || c.groups[0].endMs > 1000.5)) {
            fail("tangent should set the group's easing and the group keep its span");
        } else {
            const wmove::ChartSample quarter = wmove::SampleChart(c, 250.0);
            const wmove::ChartSample half = wmove::SampleChart(c, 500.0);
            const wmove::ChartSample plain = wmove::SampleChart(c, 1250.0);
            if (quarter.center.x != 159 || half.center.x != 300 || plain.center.x != 200) {
                printf("[FAIL] sine easing at 250 ms gave x=%ld (want 159)\n",
                       static_cast<long>(quarter.center.x));
                ++failures;
            } else {
                printf("[OK] tangent sine: 250 ms -> x=159, midpoint 300, untagged track stays linear\n");
            }
        }

        // Which curves the kernel still owns, and what it says about the ones it
        // does not. `linear` and `none` are its own; the rest of the old table is
        // a plugin's now, so a chart that asks for `cubic-out` without turning
        // that plugin on gets a sentence naming the plugin -- not "unknown",
        // which would send the author looking for a typo that is not there.
        {
            wmove::plugins::Deactivate();
            wmove::Chart linearChart;
            std::wstring linearErr;
            const bool linearOk =
                wmove::ParseChartText(L"Units:ms\nDuration:1000\n"
                                      L"movePosition(0, 1000, 100, 500, 500, 500)=[group:1]\n"
                                      L"tangent(group: 1, mod: linear)\n",
                                      linearChart, linearErr) &&
                linearChart.groups.size() == 1 && linearChart.groups[0].curve.fn == nullptr &&
                wmove::SampleChart(linearChart, 250.0).center.x == 200;

            wmove::Chart typoChart;
            std::wstring typoErr;
            const bool typoRefused =
                !wmove::ParseChartText(L"Units:ms\nDuration:1000\n"
                                       L"movePosition(0, 1000, 100, 500, 500, 500)=[group:1]\n"
                                       L"tangent(group: 1, mod: wibble)\n",
                                       typoChart, typoErr) &&
                typoErr.find(L"内核只有 linear") != std::wstring::npos;

            wmove::Chart offChart;
            std::wstring offErr;
            const bool installedNotOn =
                !wmove::ParseChartText(L"Units:ms\nDuration:1000\n"
                                       L"movePosition(0, 1000, 100, 500, 500, 500)=[group:1]\n"
                                       L"tangent(group: 1, mod: sine)\n",
                                       offChart, offErr) &&
                // Which plugin owns `sine` depends on what is installed, so the
                // message is checked for the shape of the advice, not a name.
                offErr.find(L"由插件") != std::wstring::npos &&
                offErr.find(L"#plugin") != std::wstring::npos;

            if (!linearOk || !typoRefused || !installedNotOn) {
                printf("[FAIL] curve ownership: linear %d, unknown %d, undeclared %d (%ls)\n",
                       linearOk ? 1 : 0, typoRefused ? 1 : 0, installedNotOn ? 1 : 0,
                       offErr.c_str());
                ++failures;
            } else {
                printf("[OK] curve ownership: linear is the kernel's, an unknown name says so, "
                       "a curve that exists but was not declared names its plugin\n");
            }
        }

        // 7g) A group can declare its own span: =[group:1, 0, 2000]. Easing is
        //     applied once over that span, so a 1000 ms move and a 1600 ms resize
        //     still move together, and both hold their endpoint when the group
        //     runs on past them.
        {
            const wchar_t* spanChart =
                L"#plugin selftest-curves(1.0)\n"
                L"Units:ms\nDuration:2000\n"
                L"movePosition(0, 1000, 100, 500, 500, 500)=[group:1, 0, 2000]\n"
                L"controlSize(0, 1600, 400, 300, 500, 350)=[group:1, 0, 2000]\n"
                L"tangent(group: 1, mod: sine)\n";
            wmove::Chart rangeChart;
            wmove::ChartSample s0{}, s500{}, s2000{};
            if (!ParseCase(spanChart, rangeChart, error)) {
                printf("[FAIL] group range chart: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else if (rangeChart.groups.empty() || !rangeChart.groups[0].hasRange ||
                       std::fabs(rangeChart.groups[0].endMs - 2000.0) > 0.5) {
                fail("group range should be taken from the tag");
            } else {
                s0 = wmove::SampleChart(rangeChart, 0.0);
                s500 = wmove::SampleChart(rangeChart, 500.0);
                s2000 = wmove::SampleChart(rangeChart, 2000.0);
                // sine at group progress 0.25 -> 0.1464 -> master 292.8 ms:
                //   move  u = 0.2928 -> x = 100 + 400*0.2928 = 217
                //   size  u = 0.1830 -> w = 400 + 100*0.1830 = 418
                if (s0.center.x != 100 || s0.size.cx != 400 || s500.center.x != 217 ||
                    s500.size.cx != 418 || s2000.center.x != 500 || s2000.size.cx != 500) {
                    printf("[FAIL] group range: 500 ms gave x=%ld w=%ld (want 217 / 418)\n",
                           static_cast<long>(s500.center.x), static_cast<long>(s500.size.cx));
                    ++failures;
                } else {
                    printf("[OK] group range 0-2000: members share one eased timeline, "
                           "500 ms -> x=217 w=418, end holds 500/500\n");
                }
            }
        }

        // 8) controlState: one statement, two segments on the same span.
        {
            const wchar_t* stateChart =
                L"#plugin selftest-curves(1.0)\n"
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"controlState(0, 400, position: (0.1, 0.1, 0.5, 0.5), "
                L"size: (0.2, 0.2, 0.4, 0.3))=[group:1, 0, 400]\n"
                L"tangent(group: 1, mod: sine)\n";
            wmove::Chart sc;
            if (!ParseCase(stateChart, sc, error)) {
                printf("[FAIL] controlState chart: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else if (sc.MoveCount() != 1 || sc.SizeCount() != 1 ||
                       sc.groups.size() != 1 || sc.groups[0].curve.name != L"sine") {
                fail("controlState should expand into one move and one size in the same group");
            } else {
                const wmove::ChartSample mid = wmove::SampleChart(sc, 200.0);
                const wmove::ChartSample end = wmove::SampleChart(sc, 400.0);
                // sine at u=0.5 -> 0.5; centre 192 -> 960 gives 576,
                // size 384 -> 768 gives 576 wide
                if (mid.center.x != 576 || mid.size.cx != 576 ||
                    end.center.x != 960 || end.size.cx != 768) {
                    printf("[FAIL] controlState mid: x=%ld w=%ld (want 576 / 576)\n",
                           static_cast<long>(mid.center.x), static_cast<long>(mid.size.cx));
                    ++failures;
                } else {
                    printf("[OK] controlState: position + size share one span "
                           "(200 ms -> x=576 w=576)\n");
                }
            }
        }

        // 9) createWindow: declaration with index, initial geometry and layer.
        {
            const wchar_t* winChart =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"createWindow(index: 2, x: 0.10, y: 0.20, width: 0.25, height: 0.10, layer: 2.5)\n"
                L"createWindow(index: 5, x: 0.60, y: 0.50, width: 0.20, height: 0.20, layer: 2.5)\n"
                L"movePosition(0, 1000, 0.1, 0.2, 0.6, 0.5)\n";
            wmove::Chart wc;
            if (!wmove::ParseChartText(winChart, wc, error)) {
                printf("[FAIL] createWindow chart: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else if (wc.WindowCount() != 2 || wc.WindowAt(2) == nullptr ||
                       wc.WindowAt(5) == nullptr) {
                fail("createWindow should register two windows");
            } else if (wc.WindowAt(2)->x != 192 || wc.WindowAt(2)->y != 216 ||
                       wc.WindowAt(2)->width != 480.0 || wc.WindowAt(2)->height != 108.0 ||
                       wc.WindowAt(2)->layer != 2.5) {
                fail("createWindow should store the converted initial geometry and layer");
            } else {
                printf("[OK] createWindow: index 2 at (192,216) 480x108 layer 2.5, index 5 registered\n");
            }
        }

        // 10) <clock=N, window=(A,B)> scopes the next statement / block.
        {
            const wchar_t* scopeChart =
                L"Units:ms\nDuration:1000\n"
                L"createWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 0)\n"
                L"createWindow(index: 2, x: 0, y: 0, width: 100, height: 100, layer: 0)\n"
                L"<clock=0, window=(1, 2)>\n"
                L"movePosition(0, 500, 100, 100, 200, 100)\n"
                L"<window=(2)>{\n"
                L"movePosition(500, 1000, 100, 100, 300, 100)\n"
                L"controlSize(500, 1000, 100, 100, 200, 200)\n"
                L"}\n";
            wmove::Chart tc;
            if (!wmove::ParseChartText(scopeChart, tc, error)) {
                printf("[FAIL] window scope chart: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else if (tc.MoveCount() != 2 || tc.SizeCount() != 1 ||
                       tc.clocks[0].moves[0].windows.size() != 2 ||
                       tc.clocks[0].moves[0].windows[0] != 1 ||
                       tc.clocks[0].moves[0].windows[1] != 2 ||
                       tc.clocks[0].moves[1].windows.size() != 1 ||
                       tc.clocks[0].moves[1].windows[0] != 2 ||
                       tc.clocks[0].sizes[0].windows.size() != 1 ||
                       tc.clocks[0].sizes[0].windows[0] != 2) {
                fail("<clock=N, window=(...)> should tag the next statement and the block");
            } else {
                printf("[OK] window scope: statement gets (1,2), block members get (2)\n");
            }
        }

        // 11) Nested blocks inherit the outer scope, and no window means index 0.
        {
            const wchar_t* nestChart =
                L"Units:ms\nDuration:1000\n"
                L"createWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 0)\n"
                L"createWindow(index: 2, x: 0, y: 0, width: 100, height: 100, layer: 0)\n"
                L"<window=(1)>{\n"
                L"movePosition(0, 300, 100, 100, 200, 100)\n"
                L"<window=(2)>{\n"
                L"movePosition(300, 600, 200, 100, 300, 100)\n"
                L"controlSize(300, 600, 100, 100, 200, 200)\n"
                L"}\n"
                L"}\n"
                L"movePosition(600, 900, 300, 100, 400, 100)\n";
            wmove::Chart nc;
            if (!wmove::ParseChartText(nestChart, nc, error)) {
                printf("[FAIL] nested scope chart: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else if (nc.MoveCount() != 3 || nc.SizeCount() != 1 ||
                       nc.clocks[0].moves[0].windows.size() != 1 ||
                       nc.clocks[0].moves[0].windows[0] != 1 ||
                       nc.clocks[0].moves[1].windows.size() != 1 ||
                       nc.clocks[0].moves[1].windows[0] != 2 ||
                       nc.clocks[0].sizes[0].windows.size() != 1 ||
                       nc.clocks[0].sizes[0].windows[0] != 2 ||
                       nc.clocks[0].moves[2].windows.size() != 1 ||
                       nc.clocks[0].moves[2].windows[0] != 0) {
                fail("nested blocks should inherit (1), inner <window=(2)> wins, bare lines default to 0");
            } else {
                printf("[OK] nested scope: outer (1), inner (2) overrides, bare statement defaults to 0\n");
            }
        }

        // 12) animateParameter: one property at a time, and a clock's bpm.
        {
            const wchar_t* animChart =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.2, y: 0.2, width: 0.2, height: 0.2, layer: 0)\n"
                L"createWindow(index: 2, x: 0.5, y: 0.5, width: 0.2, height: 0.2, layer: 1)\n"
                L"animateParameter(0, 500, object: window(0), parameter: x, value: (0.2, 0.8))\n"
                L"animateParameter(500, 1000, window: (2), width: (0.2, 0.6))\n"
                L"createClock(number: 2, bpm: 120)\n"
                L"animateParameter(0, 1000, object: clock(2), parameter: bpm, value: (120, 360))\n";
            wmove::Chart ac;
            if (!wmove::ParseChartText(animChart, ac, error)) {
                printf("[FAIL] animateParameter chart: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else {
                const wmove::ChartSample mid = wmove::SampleChart(ac, 250.0);
                const wmove::ChartSample after = wmove::SampleChart(ac, 500.0);
                const bool okX = mid.hasX && !mid.hasY && !mid.hasPosition &&
                                 std::fabs(mid.x - 960.0) < 1.0;
                const bool okHold = !after.hasX && !after.hasY;
                const bool okParam = ac.ParamAnimCount() == 2 && ac.clocks[1].params.size() == 1 &&
                                     ac.clocks[1].params[0].from == 120.0 &&
                                     ac.clocks[1].params[0].to == 360.0 &&
                                     ac.WindowAt(0) != nullptr;
                if (!okX || !okHold || !okParam) {
                    printf("[FAIL] animateParameter: x=%.0f hasX=%d hasY=%d params=%zu\n", mid.x,
                           mid.hasX ? 1 : 0, mid.hasY ? 1 : 0, ac.ParamAnimCount());
                    ++failures;
                } else {
                    printf("[OK] animateParameter: 250 ms x=960 (single axis), ends at 500, "
                           "clock bpm ramp registered\n");
                }
            }
        }

        // 13) animateParameter tuples: one statement, several channels. The tuple
        // form is spelled out as one ordinary statement per channel, so it has to
        // land exactly where the longhand form does -- same properties, same
        // numbers, same per-channel units.
        {
            const wchar_t* tupleChart =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0, y: 0, width: 1, height: 1, layer: 0)\n"
                L"createColor(index: 0, type: pure, rgb: \"#FFFFFF\", transparent: 0)\n"
                L"createObject(index: 0, window: 0, space: view, "
                L"size: (width: 0.2, height: 0.2), position: (x: 0.1, y: 0.1), "
                L"fill: (type: color, color: 0), shape: (type: rect))\n"
                L"animateParameter(0, 1000, object: obj(0),\n"
                L"                 parameter: (object.x, object.y, object.scale),\n"
                L"                 value: ((0.10, 0.20, 0.50), (0.50, 0.60, 1.50)))\n";
            const wchar_t* longChart =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0, y: 0, width: 1, height: 1, layer: 0)\n"
                L"createColor(index: 0, type: pure, rgb: \"#FFFFFF\", transparent: 0)\n"
                L"createObject(index: 0, window: 0, space: view, "
                L"size: (width: 0.2, height: 0.2), position: (x: 0.1, y: 0.1), "
                L"fill: (type: color, color: 0), shape: (type: rect))\n"
                L"animateParameter(0, 1000, object: obj(0), parameter: object.x, "
                L"value: (0.10, 0.50))\n"
                L"animateParameter(0, 1000, object: obj(0), parameter: object.y, "
                L"value: (0.20, 0.60))\n"
                L"animateParameter(0, 1000, object: obj(0), parameter: object.scale, "
                L"value: (0.50, 1.50))\n";
            wmove::Chart big;
            wmove::Chart small;
            std::wstring err;
            if (!wmove::ParseChartText(tupleChart, big, err) ||
                !wmove::ParseChartText(longChart, small, err)) {
                printf("[FAIL] animateParameter tuple: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                const std::vector<wmove::ObjectParamSegment>& a = big.clocks[0].objParams;
                const std::vector<wmove::ObjectParamSegment>& b = small.clocks[0].objParams;
                bool same = a.size() == 3 && b.size() == 3;
                for (std::size_t k = 0; same && k < 3; ++k) {
                    same = a[k].prop == b[k].prop && a[k].object == b[k].object &&
                           std::fabs(a[k].from - b[k].from) < 1e-9 &&
                           std::fabs(a[k].to - b[k].to) < 1e-9 &&
                           a[k].percent == b[k].percent &&
                           std::fabs(a[k].startMs - b[k].startMs) < 1e-9 &&
                           std::fabs(a[k].endMs - b[k].endMs) < 1e-9;
                }
                if (!same) {
                    printf("[FAIL] animateParameter tuple: %zu channels vs %zu, values differ\n",
                           a.size(), b.size());
                    ++failures;
                } else {
                    printf("[OK] animateParameter tuple: 3 channels spelled out to the "
                           "same 3 spans as longhand\n");
                }
            }

            // Per-channel suffixes: a channel keeps whatever unit it was written with,
            // so a tuple is not forced into one unit -- but a field still only
            // accepts the unit the object was declared in.
            const wchar_t* unitChart =
                L"Units:ms\nDuration:1000\nCoordUnits:px\n"
                L"createWindow(index: 0, x: 0, y: 0, width: 400, height: 400, layer: 0)\n"
                L"createColor(index: 0, type: pure, rgb: \"#FFFFFF\", transparent: 0)\n"
                L"createObject(index: 0, window: 0, space: view, "
                L"size: (width: 200, height: 200), position: (x: 0, y: 0), "
                L"fill: (type: color, color: 0), shape: (type: rect))\n"
                L"animateParameter(0, 1000, object: obj(0), parameter: (object.x, object.scale),\n"
                L"                 value: ((10px, 0.5), (110px, 1.5)))\n";
            wmove::Chart units;
            if (!wmove::ParseChartText(unitChart, units, err)) {
                printf("[FAIL] animateParameter tuple units: ");
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                const std::vector<wmove::ObjectParamSegment>& u = units.clocks[0].objParams;
                const bool ok = u.size() == 2 && !u[0].percent && u[0].from == 10.0 &&
                                u[0].to == 110.0 && std::fabs(u[1].from - 0.5) < 1e-9 &&
                                std::fabs(u[1].to - 1.5) < 1e-9;
                if (!ok) {
                    printf("[FAIL] animateParameter tuple units: %zu channels, first percent=%d\n",
                           u.size(), u.empty() ? -1 : (u[0].percent ? 1 : 0));
                    ++failures;
                } else {
                    printf("[OK] animateParameter tuple units: 10px and a bare ratio in one "
                           "tuple, each channel keeps its own suffix\n");
                }
            }
        }

        struct AnimBad { const wchar_t* text; const wchar_t* needle; const char* what; };
        const AnimBad animBad[] = {
            { L"Units:ms\nDuration:1000\nanimateParameter(0, 500, x: (0.2))\n",
              L"两个数", "animateParameter arity" },
            { L"Units:ms\nDuration:1000\nanimateParameter(0, 500, window: (9), x: (0, 1))\n",
              L"还没有用 createWindow 声明", "animateParameter undeclared window" },
            { L"Units:ms\nDuration:1000\nanimateParameter(0, 500, x: (0, 1))\n",
              L"0 号窗口（主窗口）", "animateParameter undeclared main window" },
            { L"Units:ms\nDuration:1000\ncreateClock(number: 2)\n"
              L"animateParameter(0, 500, object: clock(0), parameter: bpm, value: (120, 240))\n",
              L"主计时器", "animateParameter master bpm" },
            { L"Units:ms\nDuration:1000\ncreateWindow(index: 2, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 1)\nanimateParameter(0, 500, window: (2), clock: 2, x: (0, 1))\n",
              L"只能二选一", "animateParameter both targets" },
            { L"Units:ms\nDuration:1000\ncreateWindow(index: 0, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 0)\nanimateParameter(0, 500, object: window(0), parameter: bpm, "
              L"value: (120, 240))\n",
              L"指向窗口时不支持 bpm", "animateParameter bpm on window" },
            { L"Units:ms\nDuration:1000\ncreateWindow(index: 0, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 0)\ncreateObject(index: 0, size: (width: 10, height: 10), "
              L"position: (x: 0, y: 0), text: (content: \"x\"))\n"
              L"animateParameter(0, 500, object: object[0], parameter: wobble, "
              L"value: (0, 90))\n",
              L"不认识", "animateParameter unknown parameter" },
            { L"Units:ms\nDuration:1000\ncreateWindow(index: 0, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 0)\nanimateParameter(0, 500, object: window(0), window: (0), "
              L"parameter: x, value: (0, 1))\n",
              L"只能写一种", "animateParameter object plus window" },
            { L"Units:ms\nDuration:1000\ncreateClock(number: 2)\nanimateParameter(0, 500, "
              L"object: clock(2), parameter: bpm)\n",
              L"要给初末值", "animateParameter clock without values" },
            { L"Units:ms\nDuration:1000\ncreateWindow(index: 0, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 0)\nanimateParameter(0, 500, object: window(0), parameter: x, "
              L"value: (0, 1))\nanimateParameter(200, 700, object: window(0), parameter: x, "
              L"value: (1, 2))\n",
              L"时段重叠了", "animateParameter overlap" },
            { L"Units:ms\nDuration:1000\nanimateParameter(0, 500, rotation: (0, 90))\n",
              L"不支持参数", "animateParameter unknown key" },
            // v12: only a generator has animatable parameters, only its own
            // borrower may animate them, and a name it never reads is a typo.
            { L"Units:ms\nDuration:1000\ncreateWindow(index: 0, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 0)\ncreateShape(index: 0, type: path, path: \"M0,0 L1,0 L1,1 Z\")\n"
              L"createObject(index: 0, size: (width: 10, height: 10), position: (x: 0, y: 0), "
              L"shape: 0)\nanimateParameter(0, 500, object: object[0], "
              L"parameter: object.shape.inner, value: (0.2, 0.5))\n",
              L"生成函数形状", "animateParameter shape param on a literal outline" },
            { L"#plugin basic-shapes(1.0+)\nUnits:ms\nDuration:1000\ncreateWindow(index: 0, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 0)\ncreateShape(index: 0, type: star, points: 5, inner: 0.42)\n"
              L"createObject(index: 0, size: (width: 10, height: 10), position: (x: 0, y: 0), "
              L"shape: 0)\ncreateObject(index: 1, size: (width: 10, height: 10), "
              L"position: (x: 20, y: 0), shape: 0)\n"
              L"animateParameter(0, 500, object: object[0], parameter: object.shape.inner, "
              L"value: (0.42, 0.1))\n",
              L"共用", "animateParameter shape param on a shared shape" },
            { L"#plugin basic-shapes(1.0+)\nUnits:ms\nDuration:1000\ncreateWindow(index: 0, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 0)\ncreateShape(index: 0, type: star, points: 5, inner: 0.42)\n"
              L"createObject(index: 0, size: (width: 10, height: 10), position: (x: 0, y: 0), "
              L"shape: 0)\nanimateParameter(0, 500, object: object[0], "
              L"parameter: object.shape.innr, value: (0.42, 0.1))\n",
              L"没用到参数", "animateParameter misspelled generator param" },
            { L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
              L"createWindow(index: 0, x: 0, y: 0, width: 1, height: 1, layer: 0)\n"
              L"createColor(index: 0, type: pure, rgb: \"#FFFFFF\", transparent: 0)\n"
              L"createObject(index: 0, size: (width: 0.2, height: 0.2), "
              L"position: (x: 0, y: 0), fill: (type: color, color: 0))\n"
              L"animateParameter(0, 500, object: obj(0), parameter: (object.x, object.y), "
              L"value: (0, 1))\n",
              L"初值", "animateParameter tuple without a pair of value tuples" },
            { L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
              L"createWindow(index: 0, x: 0, y: 0, width: 1, height: 1, layer: 0)\n"
              L"createColor(index: 0, type: pure, rgb: \"#FFFFFF\", transparent: 0)\n"
              L"createObject(index: 0, size: (width: 0.2, height: 0.2), "
              L"position: (x: 0, y: 0), fill: (type: color, color: 0))\n"
              L"animateParameter(0, 500, object: obj(0), parameter: (object.x, object.y), "
              L"value: ((0, 0), (1, 1, 1)))\n",
              L"末值", "animateParameter tuple with uneven values" },
            { L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
              L"createWindow(index: 0, x: 0, y: 0, width: 1, height: 1, layer: 0)\n"
              L"createColor(index: 0, type: pure, rgb: \"#FFFFFF\", transparent: 0)\n"
              L"createObject(index: 0, size: (width: 0.2, height: 0.2), "
              L"position: (x: 0, y: 0), fill: (type: color, color: 0))\n"
              L"animateParameter(0, 500, object: obj(0), parameter: (object.shape, object.x), "
              L"value: ((0, 0), (1, 1)))\n",
              L"object.shape", "animateParameter tuple with a whole outline channel" },
        };
        for (const AnimBad& b : animBad) {
            wmove::Chart bc;
            std::wstring err;
            if (ParseCase(b.text, bc, err)) {
                printf("[FAIL] accepted: %s\n", b.what);
                ++failures;
            } else if (err.find(b.needle) == std::wstring::npos) {
                printf("[FAIL] wrong error for %s: ", b.what);
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                printf("[OK] rejected: %s\n", b.what);
            }
        }

        struct Bad { const wchar_t* text; const wchar_t* needle; const char* what; };
        const Bad bad[] = {
            { L"Units:ms\nDuration:1000\nmovePosition(0, 1000, 100, 500, 500, 500)=[group:1]\n"
              L"tangent(group: 1, mod: wobble)\n",
              L"不认识的缓动", "unsupported mod" },
            { L"#plugin selftest-curves(1.0)\n"
              L"Units:ms\nDuration:1000\nmovePosition(0, 1000, 100, 500, 500, 500)\n"
              L"tangent(group: 4, mod: sine)\n",
              L"找不到", "group that does not exist" },
            { L"#plugin selftest-curves(1.0)\n"
              L"Units:ms\nDuration:1000\nmovePosition(0, 1000, 100, 500, 500, 500)=[group:1]\n"
              L"tangent(group: 1, mod: sine)\n"
              L"tangent(group: 1, mod: sine)\n",
              L"已经调整过", "duplicate tangent" },
            { L"Units:ms\nDuration:1000\ncontrolState(0, 400, size: (0.2, 0.2, 0.4))\n",
              L"固定两组宽高", "controlState size arity" },
            { L"Units:ms\nDuration:1000\ncontrolState(0, 400)\n",
              L"至少要有 position 或 size", "controlState without tracks" },
            { L"Units:ms\nDuration:1000\ncontrolState(0, 400, position: (0.1, 0.1, 0.5))\n",
              L"数量必须是偶数", "controlState odd point list" },
            { L"Units:ms\nDuration:1000\ncontrolState(0, 400, position: (0.1, 0.1, 0.5, 0.5), "
              L"rotation: (0, 90))\n",
              L"不支持参数", "controlState unknown element" },
            { L"Units:ms\nDuration:1000\n"
              L"createWindow(index: 1, x: 0, y: 0, width: 100, height: 100)\n"
              L"movePosition(0, 1000, 100, 500, 500, 500)\n",
              L"必须指定 layer", "createWindow without layer" },
            { L"Units:ms\nDuration:1000\n"
              L"createWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 1)\n"
              L"createWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 1)\n",
              L"重复了", "createWindow duplicate index" },
            { L"Units:ms\nDuration:1000\n"
              L"createWindow(index: 300, x: 0, y: 0, width: 100, height: 100, layer: 1)\n",
              L"0 到 255", "createWindow index out of range" },
            { L"Units:ms\nDuration:1000\n"
              L"createWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: deep)\n",
              L"layer 不是数字", "createWindow bad layer" },
            { L"Units:ms\nDuration:1000\n"
              L"createWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 1, "
              L"anchor: diagonal)\n",
              L"anchor 要写成", "createWindow bad anchor" },
            { L"Units:ms\nDuration:1000\n"
              L"createWindow(index: 1, x: 0, y: 0, height: 100, layer: 1)=[group:1]\n",
              L"不能打组", "createWindow with group tag" },
            { L"Units:ms\nDuration:1000\n"
              L"createWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 1, "
              L"title: notepad)\n",
              L"只接受 index", "createWindow unknown parameter" },
            { L"Units:ms\nDuration:1000\n"
              L"<clock=0, window=(9)>\n"
              L"movePosition(0, 1000, 100, 500, 500, 500)\n",
              L"还没有用 createWindow 声明", "window scope unknown index" },
            { L"Units:ms\nDuration:1000\n"
              L"<window=(1)>\n"
              L"createClock(number: 1, start: 300)\n",
              L"只能给排动作的语句用", "window scope on createClock" },
            { L"Units:ms\nDuration:1000\n<clock=0, windows=(1, x)>\n"
              L"movePosition(0, 1000, 100, 500, 500, 500)\n",
              L"0 到 255", "window list non-numeric" },
            { L"Units:ms\nDuration:1000\n<clock=0, layers=(1)>\n"
              L"movePosition(0, 1000, 100, 500, 500, 500)\n",
              L"只有 clock / window", "mark unknown key" },
        };
        for (const Bad& b : bad) {
            wmove::Chart bc;
            std::wstring err;
            // Through the front end, not the bare parser: two of these cases
            // declare a plugin to reach the error they are really about.
            if (ParseCase(b.text, bc, err)) {
                printf("[FAIL] accepted: %s\n", b.what);
                ++failures;
            } else if (err.find(b.needle) == std::wstring::npos) {
                printf("[FAIL] wrong error for %s: ", b.what);
                WriteStdout(err);
                printf("\n");
                ++failures;
            } else {
                printf("[OK] rejected: %s\n", b.what);
            }
        }
    }

    // 8) Drive a real (hidden) window through the chart and check the end state.
    const wmove::platform::WindowId probe =
        wmove::platform::CreateProbeWindow(L"probe", {200, 150, 600, 450});
    if (probe == wmove::platform::kNoWindow) {
        printf("[FAIL] could not create the probe window\n");
        return 1;
    }

    wmove::platform::Rect r = FrameOf(probe);
    printf("     probe starts at (%d,%d) %dx%d\n", r.left, r.top, r.Width(),
           r.Height());

    {
        const wchar_t* moveChart =
            L"Units:ms\n"
            L"movePosition(0, 1000, 200, 150, 400, 900)\n"
            L"controlSize(600, 1000, 400, 300, 600, 400)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(moveChart, c, error)) {
            printf("[FAIL] probe chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        }
        wmove::WindowPlayer player;
        if (!player.Start(&c, {{0, probe}}, 4.0)) {
            printf("[FAIL] player did not start\n");
            ++failures;
        } else {
            while (player.Active()) {
                player.Tick();
                wmove::platform::SleepMs(3);
            }
            r = FrameOf(probe);
            const long cx = (r.left + r.right) / 2;
            const long cy = (r.top + r.bottom) / 2;
            const long w1 = r.right - r.left;
            const long h1 = r.bottom - r.top;
            printf("     after playback: (%ld,%ld) %ldx%ld  centre (%ld,%ld)\n", r.left, r.top,
                   w1, h1, cx, cy);
            if (cx < 380 || cx > 420 || cy < 880 || cy > 920) {
                fail("end centre should be near (400,900)");
            } else if (w1 < 580 || w1 > 620 || h1 < 380 || h1 > 420) {
                fail("end size should be near 600 x 400");
            } else {
                printf("[OK] window ended on the last control point at the last size\n");
            }
        }
    }

    // 9) A chart without controlSize must never touch the window size.
    {
        const wchar_t* posOnly = L"Units:ms\nmovePosition(0, 1000, 900, 700, 300, 250)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(posOnly, c, error)) {
            printf("[FAIL] position-only chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        }
        wmove::WindowPlayer player;
        if (!player.Start(&c, {{0, probe}}, 8.0)) {
            printf("[FAIL] player did not start on the position-only chart\n");
            ++failures;
        } else {
            r = FrameOf(probe);
            const long w0 = r.right - r.left;
            const long h0 = r.bottom - r.top;
            while (player.Active()) {
                player.Tick();
                wmove::platform::SleepMs(3);
            }
            r = FrameOf(probe);
            const long w1 = r.right - r.left;
            const long h1 = r.bottom - r.top;
            if (w0 != w1 || h0 != h1) {
                printf("[FAIL] size changed on a position-only chart: %ldx%ld -> %ldx%ld\n",
                       w0, h0, w1, h1);
                ++failures;
            } else {
                printf("[OK] position-only playback kept the window at %ldx%ld\n", w1, h1);
            }
        }
    }

    // 10) A size-only chart must not move the window's corner.
    {
        const wchar_t* sizeOnly = L"Units:ms\ncontrolSize(0, 1000, 600, 400, 500, 350)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(sizeOnly, c, error)) {
            printf("[FAIL] size-only chart: ");
            WriteStdout(error);
            printf("\n");
            ++failures;
        }
        wmove::WindowPlayer player;
        if (!player.Start(&c, {{0, probe}}, 8.0)) {
            printf("[FAIL] player did not start on the size-only chart\n");
            ++failures;
        } else {
            const wmove::platform::Rect before = FrameOf(probe);
            while (player.Active()) {
                player.Tick();
                wmove::platform::SleepMs(3);
            }
            r = FrameOf(probe);
            if (r.left != before.left || r.top != before.top) {
                printf("[FAIL] size-only chart moved the window: (%d,%d) -> (%d,%d)\n",
                       before.left, before.top, r.left, r.top);
                ++failures;
            } else if (r.right - r.left < 480 || r.right - r.left > 520) {
                fail("size-only chart did not reach 500 px width");
            } else {
                printf("[OK] size-only chart resized in place to %dx%d\n", r.Width(),
                       r.Height());
            }
        }
    }

    // Seek: pause, jump, resume must keep the timeline where we put it.
    {
        const wchar_t* seekChart =
            L"Units:ms\n"
            L"movePosition(0, 2000, 100, 500, 900, 500)\n";
        wmove::Chart c;
        std::wstring seekErr;
        if (!wmove::ParseChartText(seekChart, c, seekErr)) {
            printf("[FAIL] seek chart: ");
            WriteStdout(seekErr);
            printf("\n");
            ++failures;
        } else {
            wmove::WindowPlayer player;
            if (!player.Start(&c, {{0, probe}}, 1.0)) {
                printf("[FAIL] player did not start on the seek chart\n");
                ++failures;
            } else {
                player.Pause();
                player.Seek(1500.0);
                r = FrameOf(probe);
                const long cx = (r.left + r.right) / 2;
                const double p1 = player.PositionMs();
                if (!player.Paused() || std::fabs(p1 - 1500.0) > 3.0) {
                    printf("[FAIL] seek while paused landed at %.1f ms (paused=%d)\n", p1,
                           player.Paused() ? 1 : 0);
                    ++failures;
                } else if (cx < 690 || cx > 710) {
                    printf("[FAIL] seek did not move the window to x=%ld\n", cx);
                    ++failures;
                } else {
                    player.Resume();
                    wmove::platform::SleepMs(120);
                    player.Tick();
                    const double p2 = player.PositionMs();
                    if (p2 < 1500.0 || p2 > 1700.0) {
                        printf("[FAIL] resume restarted at %.1f ms instead of 1500\n", p2);
                        ++failures;
                    } else {
                        printf("[OK] seek jumped to %.0f ms and resume continued from there\n",
                               p1);
                    }
                }
                player.Stop();
            }
        }
    }

    // <reference=N>: coordinates live in the reference window's rect.
    {
        const wchar_t* refChart =
            L"Units:ms\nDuration:2000\nCoordUnits:percent\n"
            L"createWindow(index: 0, x: 0.10, y: 0.15, width: 0.20, height: 0.20, layer: 0)\n"
            L"createWindow(index: 1, x: 0.60, y: 0.60, width: 0.10, height: 0.10, layer: 1)\n"
            L"movePosition(0, 2000, 0.10, 0.15, 0.60, 0.55)\n"
            L"<window=(1), reference=0>{\n"
            L"  movePosition(0, 2000, 0, 0, 0, 0)\n"
            L"  controlSize(0, 2000, 0.5, 0.5, 0.5, 0.5)\n"
            L"}\n";
        wmove::Chart c;
        std::wstring refErr;
        if (!wmove::ParseChartText(refChart, c, refErr)) {
            printf("[FAIL] reference chart: ");
            WriteStdout(refErr);
            printf("\n");
            ++failures;
        } else {
            bool ok = true;
            for (int step = 0; step <= 4 && ok; ++step) {
                const double t = 500.0 * step;
                const wmove::ChartSample a = wmove::SampleChart(c, t, 0);
                const wmove::ChartSample b = wmove::SampleChart(c, t, 1);
                if (!a.hasPosition || !b.hasPosition) {
                    ok = false;
                    break;
                }
                if (std::abs(a.center.x - b.center.x) > 1 || std::abs(a.center.y - b.center.y) > 1) {
                    printf("[FAIL] reference: t=%.0f centre %d,%d vs %d,%d\n", t, a.center.x,
                           a.center.y, b.center.x, b.center.y);
                    ok = false;
                }
                const wmove::platform::Rect vs = wmove::platform::VirtualScreenRect();
                const int wantW = static_cast<int>(std::llround(vs.Width() * 0.5));
                const int wantH = static_cast<int>(std::llround(vs.Height() * 0.5));
                if (!b.hasSize || std::abs(b.size.cx - wantW) > 1 ||
                    std::abs(b.size.cy - wantH) > 1) {
                    printf("[FAIL] reference: t=%.0f size %d,%d want %d,%d\n", t, b.size.cx,
                           b.size.cy, wantW, wantH);
                    ok = false;
                }
            }
            if (ok) {
                printf("[OK] reference: window 1 sits on window 0's centre, sizes stay absolute\n");
            } else {
                ++failures;
            }
        }
    }

    struct RefBad { const wchar_t* text; const wchar_t* needle; const char* what; };
    const RefBad refBad[] = {
        { L"Units:ms\nDuration:1000\n<reference=3>\nmovePosition(0, 1000, 0.1, 0.1, 0.2, 0.2)\n",
          L"还没有用 createWindow 声明", "reference undeclared" },
        { L"Units:ms\nDuration:1000\nCoordUnits:percent\ncreateWindow(index: 1, x: 0.1, y: 0.1, "
          L"width: 0.1, height: 0.1, layer: 0)\n<window=(1), reference=1>\n"
          L"movePosition(0, 1000, 0.1, 0.1, 0.2, 0.2)\n",
          L"不能是这个语句自己动的窗口", "reference is the target" },
        { L"Units:ms\nDuration:1000\n<reference=0>\nmovePosition(0, 1000, 0.1, 0.1, 0.2, 0.2)\n",
          L"自己参考自己", "reference 0 on window 0" },
        { L"Units:ms\nDuration:1000\n<reference=0>\ncreateClock(number: 2)\n",
          L"只能给排动作的语句用", "reference on createClock" },
    };
    for (const RefBad& b : refBad) {
        wmove::Chart c;
        std::wstring badErr;
        if (wmove::ParseChartText(b.text, c, badErr)) {
            printf("[FAIL] accepted: %s\n", b.what);
            ++failures;
        } else if (badErr.find(b.needle) == std::wstring::npos) {
            printf("[FAIL] wrong error for %s: ", b.what);
            WriteStdout(badErr);
            printf("\n");
            ++failures;
        } else {
            printf("[OK] rejected: %s\n", b.what);
        }
    }

    // Layer stacking: bottom first, bigger layer on top, equal layers by index
    // (the smaller index sits higher).
    {
        const wchar_t* layerChart =
            L"Units:ms\nDuration:500\n"
            L"createWindow(index: 0, x: 0, y: 0, width: 100, height: 100, layer: 1)\n"
            L"createWindow(index: 3, x: 0, y: 0, width: 100, height: 100, layer: 1)\n"
            L"createWindow(index: 5, x: 0, y: 0, width: 100, height: 100, layer: 0)\n"
            L"createWindow(index: 7, x: 0, y: 0, width: 100, height: 100, layer: 2.5)\n"
            L"movePosition(0, 500, 0, 0, 10, 10)\n";
        wmove::Chart lc;
        std::wstring lerr;
        if (!wmove::ParseChartText(layerChart, lc, lerr)) {
            printf("[FAIL] layer chart: ");
            WriteStdout(lerr);
            printf("\n");
            ++failures;
        } else {
            const std::vector<int> order = wmove::StackOrder(lc, {7, 3, 0, 5});
            const std::vector<int> want = {5, 3, 0, 7};
            if (order != want) {
                printf("[FAIL] stack order:");
                for (int i : order) {
                    printf(" %d", i);
                }
                printf(", expected 5 3 0 7\n");
                ++failures;
            } else {
                printf("[OK] stack order: layer 0 < 1 < 2.5, equal layer by index (5 3 0 7)\n");
            }
        }
    }

    // Two real windows at once: one chart, two bindings, each window follows its
    // own track; an extra window in the chart that nobody is bound to is ignored.
    {
        const wmove::platform::WindowId probe2 =
            wmove::platform::CreateProbeWindow(L"probe2", {800, 500, 1200, 800});
        const wmove::platform::WindowId probe3 =
            wmove::platform::CreateProbeWindow(L"probe3", {1000, 600, 1400, 900});
        if (probe2 == wmove::platform::kNoWindow || probe3 == wmove::platform::kNoWindow) {
            printf("[FAIL] extra probe window\n");
            ++failures;
            wmove::platform::DestroyProbeWindow(probe2);
            wmove::platform::DestroyProbeWindow(probe3);
        } else {
            const wchar_t* twoChart =
                L"Units:ms\nDuration:1200\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.10, y: 0.15, width: 0.15, height: 0.15, layer: 0)\n"
                L"createWindow(index: 1, x: 0.70, y: 0.15, width: 0.15, height: 0.15, layer: 1)\n"
                L"createWindow(index: 2, x: 0.40, y: 0.60, width: 0.15, height: 0.15, layer: 2)\n"
                L"bindWindow(index: 0, target: \"probe\")\n"
                L"createWindow(index: 3, x: 0.20, y: 0.30, width: 0.15, height: 0.15, layer: 2)\n"
                L"bindWindow(index: 1, target: \"probe2\")\n"
                L"bindWindow(index: 3, target: \"probe3\")\n"
                L"<window=(0)>\nmovePosition(0, 1200, 0.10, 0.15, 0.50, 0.15)\n"
                L"<window=(1)>\nmovePosition(0, 1200, 0.70, 0.15, 0.20, 0.70)\n"
                L"<window=(2)>\nmovePosition(0, 1200, 0.40, 0.60, 0.90, 0.90)\n"
                L"<window=(3)>\nmovePosition(0, 1200, 0.20, 0.30, 0.60, 0.50)\n";
            wmove::Chart c;
            std::wstring twoErr;
            if (!wmove::ParseChartText(twoChart, c, twoErr)) {
                printf("[FAIL] two-window chart: ");
                WriteStdout(twoErr);
                printf("\n");
                ++failures;
            } else {
                const wmove::platform::Rect a0 = FrameOf(probe);
                const wmove::platform::Rect b0 = FrameOf(probe2);
                wmove::WindowPlayer player;
                if (!player.Start(&c, {{0, probe}, {1, probe2}, {3, probe3}}, 8.0)) {
                    printf("[FAIL] player did not start on the two-window chart\n");
                    ++failures;
                } else if (player.BoundCount() != 3) {
                    printf("[FAIL] two-window chart bound %zu windows, expected 3\n",
                           player.BoundCount());
                    ++failures;
                } else {
                    // Real z-order must read probe (layer 0) -> probe2 (layer 1)
                    // -> probe3 (layer 2) from bottom to top.
                    const int seen1 = wmove::platform::ZOrderIndex(probe);
                    const int seen2 = wmove::platform::ZOrderIndex(probe2);
                    const int seen3 = wmove::platform::ZOrderIndex(probe3);
                    const bool above = seen1 > 0 && seen2 > seen1 && seen3 > seen2;
                    if (!above) {
                        printf("[FAIL] z-order: probe2/probe3 are not stacked above probe "
                               "(pos %d/%d/%d)\n",
                               seen1, seen2, seen3);
                        ++failures;
                    } else {
                        printf("[OK] z-order: real windows stacked 0 < 1 < 2 by layer\n");
                    }
                    while (player.Active()) {
                        player.Tick();
                        wmove::platform::SleepMs(3);
                    }
                    const wmove::platform::Rect a1 = FrameOf(probe);
                    const wmove::platform::Rect b1 = FrameOf(probe2);
                    const bool aRight = a1.left > a0.left + 40;
                    const bool bLeft = b1.left < b0.left - 40;
                    const bool bDown = b1.top > b0.top + 40;
                    if (!aRight || !bLeft || !bDown) {
                        printf("[FAIL] two-window chart: a %d->%d b (%d,%d)->(%d,%d)\n",
                               a0.left, a1.left, b0.left, b0.top, b1.left, b1.top);
                        ++failures;
                    } else {
                        printf("[OK] two windows drove independently: #0 right %d -> %d, "
                               "#1 left+down %d -> %d\n",
                               a0.left, a1.left, b0.left, b1.left);
                    }
                }
            }
            wmove::platform::DestroyProbeWindow(probe2);
            wmove::platform::DestroyProbeWindow(probe3);
        }
    }

    wmove::platform::DestroyProbeWindow(probe);

    // ---- the language front end: modules, includes, #define, using --------
    {
        const wchar_t* lib =
            L"#module core\n"
            L"#define purple=createColor(type: pure, rgb: \"#A78BFA\")\n"
            L"#define card=createObject(size: (width: 0.3, height: 0.2),\n"
            L"                   shape: (type: rounded, radius: 0.08))\n"
            L"#define tile=createShape(type: rounded, radius: 0.1)\n";
        const std::wstring dir = wmove::platform::TempDirectory();
        const std::wstring libPath = dir + L"wmove-preproc-selftest" + L".wmc";
        if (!wmove::platform::WriteUtf8File(libPath, lib)) {
            fail("preproc: cannot write the temporary library");
        } else {
            std::wstring source =
                L"#include \"" + libPath + L"\"\n"
                L"using namespace core;\n"
                L"using core as c;\n"
                L"{\n"
                L"    using core::purple;\n"
                L"}\n"
                L"Target:WindowsMove\n"
                L"Units:ms\n"
                L"createColor(index: 0, type: pure, rgb: \"#000000\")\n"
                L"createObject(index: 0, size: (width: 1, height: 1), shape: (type: rect))\n";

            wmove::preproc::Result flat;
            if (!wmove::preproc::RunText(source, L"inline.wmc", flat, error)) {
                printf("[FAIL] preproc: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else {
                if (flat.objects.size() != 3) {
                    printf("[FAIL] preproc: expected 3 object definitions, got %zu\n",
                           flat.objects.size());
                    ++failures;
                } else if (flat.objects[0].fullName != L"core::purple" ||
                           flat.objects[0].generator != L"createColor") {
                    printf("[FAIL] preproc: the first definition should be core::purple/createColor\n");
                    ++failures;
                } else if (flat.objects[1].args.find(L"rounded") == std::wstring::npos) {
                    printf("[FAIL] preproc: a multi-line #define lost its arguments\n");
                    ++failures;
                } else {
                    printf("[OK] preproc: 3 objects from an included module\n");
                }
                if (flat.included.size() != 2) {
                    printf("[FAIL] preproc: the entry and one include should be listed, got %zu\n",
                           flat.included.size());
                    ++failures;
                }
            }

            // A bare reference must come out qualified, an aliased one too.
            wmove::Chart qualified;
            const std::wstring useSource =
                L"#include \"" + libPath + L"\"\n"
                L"using core as c;\n"
                L"Units:ms\n"
                L"createColor(index: 0, colorTemplate: c::purple)\n";
            if (!wmove::preproc::RunText(useSource, L"inline.wmc", flat, error)) {
                printf("[FAIL] preproc alias: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else if (flat.text.find(L"core::purple") == std::wstring::npos) {
                printf("[FAIL] preproc alias: c::purple was not rewritten to core::purple\n");
                ++failures;
            } else {
                printf("[OK] preproc alias: c::purple -> core::purple\n");
            }
            (void)qualified;

            // A module object lands in the chart's own numbering, once.
            wmove::Chart borrowed;
            const std::wstring colorSource =
                L"#include \"" + libPath + L"\"\n"
                L"using namespace core;\n"
                L"Units:ms\n"
                L"Duration:1000\n"
                L"createColor(index: 0, type: pure, rgb: \"#000000\")\n"
                L"createObject(index: 1, size: (width: 1, height: 1), position: (x: 0, y: 0),"
                L" fill: (type: color, color: purple), shape: (type: rect))\n"
                L"createObject(index: 2, size: (width: 1, height: 1), position: (x: 0, y: 0),"
                L" fill: (type: color, color: core::purple), shape: (type: rect))\n";
            if (!wmove::ParseChartSource(colorSource, L"inline.wmc", borrowed, error)) {
                printf("[FAIL] module colour: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else if (borrowed.colors.size() != 2) {
                printf("[FAIL] module colour: expected 2 colours, got %zu\n",
                       borrowed.colors.size());
                ++failures;
            } else if (borrowed.objects[0].colorIndex != 1 ||
                       borrowed.objects[1].colorIndex != 1) {
                printf("[FAIL] module colour: both mentions should use slot 1 (%d / %d)\n",
                       borrowed.objects[0].colorIndex, borrowed.objects[1].colorIndex);
                ++failures;
            } else {
                printf("[OK] module colour: core::purple borrowed as slot 1, used twice\n");
            }

            // A shape is an object too: declared once, referenced by objects.
            wmove::Chart shaped;
            const std::wstring shapeSource =
                L"Units:ms\n"
                L"Duration:1000\n"
                L"CoordUnits:percent\n"
                L"createColor(index: 0, type: pure, rgb: \"#112233\")\n"
                L"createShape(index: 2, type: rounded, radius: 0.1)\n"
                L"createShape(index: 0, type: round)\n"
                L"createObject(index: 0, size: (width: 0.2, height: 0.2),"
                L" position: (x: 0.1, y: 0.1), fill: (type: color, color: 0),"
                L" shape: 2)\n"
                L"createObject(index: 1, size: (width: 0.2, height: 0.2),"
                L" position: (x: 0.4, y: 0.1), fill: (type: color, color: 0),"
                L" shape: 0)\n"
                L"createObject(index: 2, size: (width: 0.2, height: 0.2),"
                L" position: (x: 0.7, y: 0.1), fill: (type: color, color: 0),"
                L" shape: (type: rounded, radius: 0.02))\n";
            if (!wmove::ParseChartText(shapeSource, shaped, error)) {
                printf("[FAIL] shape object: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else if (shaped.shapes.size() != 2 || shaped.objects.size() != 3) {
                printf("[FAIL] shape object: expected 2 shapes / 3 objects, got %zu / %zu\n",
                       shaped.shapes.size(), shaped.objects.size());
                ++failures;
            } else if (shaped.objects[0].shapeKind != wmove::ObjectShapeKind::Rounded ||
                       std::fabs(shaped.objects[0].shapeRadius - 0.1) > 1e-9 ||
                       shaped.objects[0].shapeIndex != 2) {
                printf("[FAIL] shape object: object 0 should inherit shape 2 "
                       "(rounded, 0.1), got kind %d radius %.4f slot %d\n",
                       static_cast<int>(shaped.objects[0].shapeKind),
                       shaped.objects[0].shapeRadius, shaped.objects[0].shapeIndex);
                ++failures;
            } else if (shaped.objects[1].shapeKind != wmove::ObjectShapeKind::Round ||
                       shaped.objects[1].shapeIndex != 0) {
                printf("[FAIL] shape object: object 1 should use shape 0 (round)\n");
                ++failures;
            } else if (shaped.objects[2].shapeIndex != -1 ||
                       std::fabs(shaped.objects[2].shapeRadius - 0.02) > 1e-9) {
                printf("[FAIL] shape object: the inline form should stay inline\n");
                ++failures;
            } else {
                printf("[OK] shape object: createShape shared by two objects, inline still inline\n");
            }

            // A module shape is materialised on first mention, once.
            wmove::Chart borrowedShape;
            const std::wstring moduleShapeSource =
                L"#include \"" + libPath + L"\"\n"
                L"using namespace core;\n"
                L"Units:ms\n"
                L"Duration:1000\n"
                L"CoordUnits:percent\n"
                L"createColor(index: 0, type: pure, rgb: \"#112233\")\n"
                L"createObject(index: 0, size: (width: 0.2, height: 0.2),"
                L" position: (x: 0.1, y: 0.1), fill: (type: color, color: 0),"
                L" shape: tile)\n"
                L"createObject(index: 1, size: (width: 0.2, height: 0.2),"
                L" position: (x: 0.4, y: 0.1), fill: (type: color, color: 0),"
                L" shape: core::tile)\n";
            if (!wmove::ParseChartSource(moduleShapeSource, L"inline.wmc", borrowedShape, error)) {
                printf("[FAIL] module shape: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else if (borrowedShape.shapes.size() != 1) {
                printf("[FAIL] module shape: expected 1 shape, got %zu\n",
                       borrowedShape.shapes.size());
                ++failures;
            } else if (borrowedShape.objects[0].shapeIndex != borrowedShape.shapes[0].index ||
                       borrowedShape.objects[1].shapeIndex != borrowedShape.shapes[0].index ||
                       borrowedShape.objects[0].shapeKind != wmove::ObjectShapeKind::Rounded) {
                printf("[FAIL] module shape: both mentions should share one slot\n");
                ++failures;
            } else {
                printf("[OK] module shape: core::tile borrowed as one shape, used twice\n");
            }

            // An arbitrary outline: the three written forms all compile to one
            // path table, so only the path itself needs checking here.
            wmove::Chart anyShape;
            const std::wstring anySource =
                L"#plugin basic-shapes(1.0+)\nUnits:ms\n"
                L"Duration:1000\n"
                L"CoordUnits:percent\n"
                L"createColor(index: 0, type: pure, rgb: \"#112233\")\n"
                L"createShape(index: 0, type: polygon, points: ((0, 0), (1, 0.2), (0.5, 1)))\n"
                L"createShape(index: 1, type: path,"
                L" path: \"M0,0 L1,0 C1,1 0,1 0,0 Z M0.3,0.3 L0.7,0.3 L0.7,0.7 Z\")\n"
                L"createShape(index: 2, type: star, points: 5, inner: 0.4)\n"
                L"createObject(index: 0, size: (width: 0.2, height: 0.2),"
                L" position: (x: 0.1, y: 0.1), fill: (type: color, color: 0), shape: 0)\n"
                L"createObject(index: 1, size: (width: 0.2, height: 0.2),"
                L" position: (x: 0.4, y: 0.1), fill: (type: color, color: 0), shape: 1)\n"
                L"createObject(index: 2, size: (width: 0.2, height: 0.2),"
                L" position: (x: 0.7, y: 0.1), fill: (type: color, color: 0), shape: 2)\n"
                L"createObject(index: 3, size: (width: 0.2, height: 0.2),"
                L" position: (x: 0.7, y: 0.5), fill: (type: color, color: 0),"
                L" shape: (type: ngon, sides: 6))\n";
            if (!ParseCase(anySource, anyShape, error)) {
                printf("[FAIL] any shape: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else {
                const auto& poly = anyShape.shapes[0].path;
                const auto& curved = anyShape.shapes[1].path;
                const auto& star = anyShape.shapes[2].path;
                // polygon: Move + 2 Line + Close
                const bool polyOk = anyShape.shapes[0].kind == wmove::ObjectShapeKind::Path &&
                                    poly.size() == 4 && poly[0].cmd == wmove::platform::PathCmd::Move &&
                                    poly[1].cmd == wmove::platform::PathCmd::Line &&
                                    std::fabs(poly[2].p[0].y - 1.0) < 1e-9 &&
                                    poly[3].cmd == wmove::platform::PathCmd::Close;
                // path: two subpaths, one cubic, a hole opened by the second Move
                int moves = 0;
                int cubics = 0;
                for (const auto& op : curved) {
                    if (op.cmd == wmove::platform::PathCmd::Move) ++moves;
                    if (op.cmd == wmove::platform::PathCmd::Cubic) ++cubics;
                }
                const bool pathOk = anyShape.shapes[1].kind == wmove::ObjectShapeKind::Path &&
                                    moves == 2 && cubics == 1;
                // star: 5 spikes -> 10 vertices -> Move + 9 Line + Close
                const bool starOk = anyShape.shapes[2].kind == wmove::ObjectShapeKind::Path &&
                                    star.size() == 11;
                const bool inlineOk = anyShape.shapes.size() == 4 &&
                                      anyShape.shapes[3].path.size() == 7;
                if (!polyOk || !pathOk || !starOk || !inlineOk) {
                    printf("[FAIL] any shape: polygon %d ops, path %zu ops (%d moves, %d cubics),"
                           " star %zu ops, shapes %zu\n",
                           static_cast<int>(poly.size()), curved.size(), moves, cubics,
                           star.size(), anyShape.shapes.size());
                    ++failures;
                } else {
                    printf("[OK] any shape: polygon / path (with hole) / generator / inline\n");
                }

                // Compilation keeps one shared outline and the object only a number.
                wmove::CompiledChart anyCompiled = wmove::CompileChart(anyShape);
                const bool slotOk = anyCompiled.objectTable.size() == 4 &&
                                    anyCompiled.objectTable[0].shapeSlot == 0 &&
                                    anyCompiled.objectTable[1].shapeSlot == 1 &&
                                    anyCompiled.shapes.size() == 4 &&
                                    anyCompiled.shapes[1].path.size() == curved.size();
                const std::wstring tempDir2 = wmove::platform::TempDirectory();
                bool fileOk = false;
                if (slotOk && !tempDir2.empty()) {
                    std::wstring path = tempDir2 + L"wmove-any-shape-selftest.wmb";
                    std::wstring fileErr;
                    if (wmove::SaveCompiled(anyCompiled, path, fileErr)) {
                        wmove::CompiledChart loaded;
                        if (wmove::LoadCompiled(path, loaded, fileErr)) {
                            fileOk = loaded.shapes.size() == 4 &&
                                     loaded.shapes[1].path.size() == curved.size() &&
                                     loaded.shapes[1].path[2].cmd ==
                                         wmove::platform::PathCmd::Cubic &&
                                     loaded.objectTable.size() == 4 &&
                                     loaded.objectTable[1].shapeSlot == 1;
                        }
                    }
                    wmove::platform::RemoveFile(path);
                }
                if (!slotOk) {
                    printf("[FAIL] any shape: compiled table lost the shape slots\n");
                    ++failures;
                } else if (!fileOk) {
                    printf("[FAIL] any shape: v11 save/load roundtrip lost the outline\n");
                    ++failures;
                } else {
                    printf("[OK] any shape: v11 keeps outline in the shape table only\n");
                }
            }

            // Broken path data and unknown generators must say what is wrong.
            wmove::Chart badPath;
            std::wstring badPathErr;
            const bool pathRejected =
                !wmove::ParseChartText(
                    L"Units:ms\nDuration:1000\n"
                    L"createColor(index: 0, type: pure, rgb: \"#112233\")\n"
                    L"createShape(index: 0, type: path, path: \"L1,0 L1,1\")\n"
                    L"createObject(index: 0, size: (width: 0.2, height: 0.2),"
                    L" position: (x: 0.1, y: 0.1), fill: (type: color, color: 0), shape: 0)\n",
                    badPath, badPathErr) &&
                badPathErr.find(L"M") != std::wstring::npos;
            wmove::Chart badGen;
            std::wstring badGenErr;
            const bool genRejected =
                !wmove::ParseChartText(
                    L"Units:ms\nDuration:1000\n"
                    L"createColor(index: 0, type: pure, rgb: \"#112233\")\n"
                    L"createShape(index: 0, type: blob)\n"
                    L"createObject(index: 0, size: (width: 0.2, height: 0.2),"
                    L" position: (x: 0.1, y: 0.1), fill: (type: color, color: 0), shape: 0)\n",
                    badGen, badGenErr) &&
                badGenErr.find(L"rectangle") != std::wstring::npos;
            if (!pathRejected) {
                printf("[FAIL] any shape: a path not starting with M was accepted\n");
                ++failures;
            } else if (!genRejected) {
                printf("[FAIL] any shape: unknown generator not reported with the known list\n");
                ++failures;
            } else {
                printf("[OK] any shape: bad path and unknown generator are explained\n");
            }

            // `star` is not the kernel's word any more. A chart that uses it
            // without declaring the plugin must be told which plugin to declare,
            // not given a shrug.
            wmove::Chart undeclared;
            std::wstring undeclaredErr;
            const bool pluginHinted =
                !wmove::ParseChartText(
                    L"Units:ms\nDuration:1000\n"
                    L"createColor(index: 0, type: pure, rgb: \"#112233\")\n"
                    L"createShape(index: 0, type: star, points: 5)\n"
                    L"createObject(index: 0, size: (width: 0.2, height: 0.2),"
                    L" position: (x: 0.1, y: 0.1), fill: (type: color, color: 0), shape: 0)\n",
                    undeclared, undeclaredErr) &&
                undeclaredErr.find(L"basic-shapes") != std::wstring::npos;
            if (!pluginHinted) {
                printf("[FAIL] any shape: star without #plugin is not explained\n");
                ++failures;
            } else {
                printf("[OK] any shape: star without #plugin names the plugin that provides it\n");
            }

            // An undeclared number is an error, not a silent rectangle.
            wmove::Chart missingShape;
            const std::wstring missingSource =
                L"Units:ms\n"
                L"Duration:1000\n"
                L"createColor(index: 0, type: pure, rgb: \"#112233\")\n"
                L"createObject(index: 0, size: (width: 0.2, height: 0.2),"
                L" position: (x: 0.1, y: 0.1), fill: (type: color, color: 0),"
                L" shape: 9)\n";
            if (wmove::ParseChartText(missingSource, missingShape, error)) {
                printf("[FAIL] shape object: shape 9 should not exist\n");
                ++failures;
            } else if (error.find(L"createShape") == std::wstring::npos) {
                printf("[FAIL] shape object: the error should mention createShape, got: ");
                WriteStdout(error);
                printf("\n");
                ++failures;
            } else {
                printf("[OK] shape object: undeclared shape is reported\n");
            }
        }
        wmove::platform::RemoveFile(libPath);
    }

    // Program mode and table mode are one language with two time tables: the text
    // is evaluated per frame on one side and looked up on the other. The object
    // assembler is shared, so any gap here is a bug in the compile step, not a
    // difference the author asked for.
    {
        const wchar_t* modesChart =
            L"#plugin basic-shapes(1.0+)\nUnits:ms\nDuration:2000\nCoordUnits:percent\n"
            L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.4, height: 0.3, layer: 0)\n"
            L"createWindow(index: 1, x: 0.5, y: 0.5, width: 0.3, height: 0.2, layer: 1)\n"
            L"createColor(index: 0, type: pure, rgb: \"#224466\")\n"
            L"createShape(index: 0, type: star, points: 5, inner: 0.42)\n"
            L"createObject(index: 0, size: (width: 0.3, height: 0.25), "
            L"position: (x: 0.1, y: 0.1), fill: (type: color, color: 0), "
            L"text: (content: \"star\"), shape: 0)\n"
            L"createObject(index: 1, window: 0, space: view, size: (width: 0.8, height: 0.2), "
            L"position: (x: 0.1, y: 0.6), text: (content: \"view\"))\n"
            L"bindWindow(index: 0, target: self)\n"
            L"bindWindow(index: 1, target: self)\n"
            L"movePosition(0, 2000, 0.5, 0.5, 0.6, 0.5)\n";
        wmove::Chart modes;
        std::wstring modesErr;
        if (!ParseCase(modesChart, modes, modesErr)) {
            printf("[FAIL] modes: ");
            WriteStdout(modesErr);
            printf("\n");
            ++failures;
        } else {
            const wmove::CompiledChart modesCompiled = wmove::CompileChart(modes);
            const wmove::ChartSource program(&modes);
            const wmove::TableSource table(&modesCompiled);

            double worstPos = 0.0;
            double worstObj = 0.0;
            bool sameCount = true;
            bool samePath = true;
            for (double t = 0.0; t <= modes.durationMs; t += 13.0) {
                for (const int idx : modes.NeededWindows()) {
                    const wmove::ChartSample a = program.Sample(t, idx);
                    const wmove::ChartSample b = table.Sample(t, idx);
                    if (a.hasPosition && b.hasPosition) {
                        worstPos = std::fmax(worstPos, std::fabs(a.center.x - b.center.x));
                        worstPos = std::fmax(worstPos, std::fabs(a.center.y - b.center.y));
                    } else if (a.hasPosition != b.hasPosition) {
                        worstPos = 1e9;
                    }
                    const auto oa = program.ObjectsAt(t, idx);
                    const auto ob = table.ObjectsAt(t, idx);
                    if (oa.size() != ob.size()) {
                        sameCount = false;
                        continue;
                    }
                    for (size_t k = 0; k < oa.size(); ++k) {
                        worstObj = std::fmax(worstObj, std::fabs(oa[k].x - ob[k].x));
                        worstObj = std::fmax(worstObj, std::fabs(oa[k].y - ob[k].y));
                        worstObj = std::fmax(worstObj, std::fabs(oa[k].width - ob[k].width));
                        worstObj = std::fmax(worstObj, std::fabs(oa[k].height - ob[k].height));
                        if (oa[k].shapePath.size() != ob[k].shapePath.size()) {
                            samePath = false;
                        }
                        if (oa[k].index != ob[k].index || oa[k].text != ob[k].text ||
                            oa[k].fillPaint.a != ob[k].fillPaint.a) {
                            worstObj = 1e9;
                        }
                    }
                }
            }

            // Stacking order is the same question asked of either mode.
            const std::vector<int> stackA = program.Stack({1, 0});
            const std::vector<int> stackB = table.Stack({1, 0});
            const bool stackOk = stackA.size() == 2 && stackA == stackB && stackA[0] == 0 &&
                                 stackA[1] == 1;

            if (!sameCount) {
                printf("[FAIL] modes: the two modes disagree on how many objects are visible\n");
                ++failures;
            } else if (!samePath) {
                printf("[FAIL] modes: the compiled table lost an arbitrary outline\n");
                ++failures;
            } else if (worstPos > 1.0 || worstObj > 1e-3) {
                printf("[FAIL] modes: program vs table drifted (position %.2f, object %.4f)\n",
                       worstPos, worstObj);
                ++failures;
            } else if (!stackOk) {
                printf("[FAIL] modes: stacking order differs between the two modes\n");
                ++failures;
            } else {
                printf("[OK] modes: program and table agree (%.2f px, %.4f units, order %d,%d)\n",
                       worstPos, worstObj, stackA[0], stackA[1]);
            }
        }
    }

    // v12: a parametric shape is a function, so its parameters can move too.
    // Program mode re-runs the generator every frame, table mode reads a track the
    // compiler baked -- the same curve, and a whole-number parameter steps.
    {
        const wchar_t* morphChart =
            L"#plugin basic-shapes(1.0+)\nUnits:ms\nDuration:1200\nCoordUnits:percent\n"
            L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.8, height: 0.8, layer: 0)\n"
            L"createColor(index: 0, type: pure, rgb: \"#FFCC33\")\n"
            L"createShape(index: 0, type: star, points: 5, inner: 0.42)\n"
            L"createShape(index: 1, type: ngon, sides: 5)\n"
            L"createObject(index: 0, size: (width: 0.3, height: 0.3), "
            L"position: (x: 0.1, y: 0.1), fill: (type: color, color: 0), shape: 0)\n"
            L"createObject(index: 1, size: (width: 0.2, height: 0.2), "
            L"position: (x: 0.6, y: 0.1), fill: (type: color, color: 0), shape: 1)\n"
            L"bindWindow(index: 0, target: self)\n"
            L"animateParameter(0, 1000, object: obj(0), parameter: object.shape.inner, "
            L"value: (0.42, 0.10))\n"
            L"animateParameter(0, 1000, object: obj(1), parameter: object.shape.sides, "
            L"value: (5, 9))\n";
        wmove::Chart morph;
        std::wstring err;
        if (!ParseCase(morphChart, morph, err)) {
            printf("[FAIL] shape track: ");
            WriteStdout(err);
            printf("\n");
            ++failures;
        } else {
            const wmove::ObjectGeometry g = wmove::SampleObject(morph, 500.0, 0);
            const bool sampled = g.genParams.size() == 1 && g.genParams[0].first == L"inner" &&
                                 std::fabs(g.genParams[0].second - 0.26) < 1e-6;

            const wmove::CompiledChart cc = wmove::CompileChart(morph);
            const wmove::CompiledShape* star = cc.FindShape(0);
            const wmove::CompiledShape* poly = cc.FindShape(1);
            bool sameTopo = true;
            bool bakedKeys = false;
            if (star != nullptr) {
                // A star's points move linearly with `inner`, so the simplifying
                // pass may leave two keys where the baker wrote three hundred.
                // What matters is that a track exists and both modes agree.
                bakedKeys = star->track.size() >= 2;
                for (const wmove::ShapeKey& k : star->track) {
                    if (k.topology != star->track.front().topology) {
                        sameTopo = false;
                    }
                }
            }
            bool steps = false;
            if (poly != nullptr && poly->track.size() >= 2) {
                const size_t base = poly->track.front().ops.size();
                for (const wmove::ShapeKey& k : poly->track) {
                    if (k.ops.size() != base) {
                        steps = true;
                    }
                }
            }

            // The two modes must draw the same outline for the continuous shape.
            const wmove::ChartSource program(&morph);
            const wmove::TableSource table(&cc);
            double worstPath = 0.0;
            bool pathShapeOk = true;
            for (double t = 0.0; t <= morph.durationMs; t += 7.0) {
                const auto a = program.ObjectsAt(t, 0);
                const auto b = table.ObjectsAt(t, 0);
                if (a.size() != 2 || b.size() != 2) {
                    pathShapeOk = false;
                    continue;
                }
                for (size_t k = 0; k < a.size(); ++k) {
                    if (a[k].index != 0) {
                        continue;   // the stepping shape is only asked to step
                    }
                    const auto& pa = a[k].shapePath;
                    const auto& pb = b[k].shapePath;
                    if (pa.size() != pb.size()) {
                        pathShapeOk = false;
                        continue;
                    }
                    for (size_t i = 0; i < pa.size(); ++i) {
                        for (int j = 0; j < 3; ++j) {
                            worstPath = std::fmax(worstPath,
                                                  std::fabs(pa[i].p[j].x - pb[i].p[j].x));
                            worstPath = std::fmax(worstPath,
                                                  std::fabs(pa[i].p[j].y - pb[i].p[j].y));
                        }
                    }
                }
            }

            bool roundOk = false;
            const std::wstring tempDir = wmove::platform::TempDirectory();
            if (star != nullptr && poly != nullptr && !tempDir.empty()) {
                std::wstring file = tempDir + L"wmove-shape-track-selftest.wmb";
                std::wstring fileErr;
                wmove::CompiledChart loaded;
                roundOk = wmove::SaveCompiled(cc, file, fileErr) &&
                          wmove::LoadCompiled(file, loaded, fileErr) &&
                          loaded.FindShape(0) != nullptr &&
                          loaded.FindShape(1) != nullptr &&
                          loaded.FindShape(0)->track.size() == star->track.size() &&
                          loaded.FindShape(1)->track.size() == poly->track.size();
                wmove::platform::RemoveFile(file);
            }

            if (!sampled) {
                printf("[FAIL] shape track: SampleObject did not report the moving parameter\n");
                ++failures;
            } else if (!bakedKeys || !sameTopo) {
                printf("[FAIL] shape track: v12 baked %zu keys (topology stable=%d)\n",
                       star == nullptr ? 0 : star->track.size(), sameTopo ? 1 : 0);
                ++failures;
            } else if (!steps) {
                printf("[FAIL] shape track: a whole-number parameter did not step\n");
                ++failures;
            } else if (!pathShapeOk || worstPath > 1e-3) {
                printf("[FAIL] shape track: program vs table outline drifted (%.5f)\n", worstPath);
                ++failures;
            } else if (!roundOk) {
                printf("[FAIL] shape track: v12 track did not roundtrip through .wmb\n");
                ++failures;
            } else {
                printf("[OK] shape track: %zu keys baked, outline %s, %.5f apart, roundtrip\n",
                       star->track.size(), steps ? "steps" : "slides", worstPath);
            }
        }
    }

// v14: the whole outline is one parameter group. `parameter: object.shape`
    // takes two shape states and morphs between them; `identity` is the object's
    // own shape. `align` is linear in the blend and bakes down to a few keys,
    // `field` is not and bakes dense. Both must still draw what program mode
    // draws, and neither may disturb the object's rest outline.
    {
        const wchar_t* blendChart =
            L"#plugin basic-shapes(1.0+)\nUnits:ms\nDuration:1200\nCoordUnits:percent\n"
            L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.8, height: 0.8, layer: 0)\n"
            L"createColor(index: 0, type: pure, rgb: \"#44AAFF\")\n"
            L"createShape(index: 0, type: star, points: 5, inner: 0.42)\n"
            L"createShape(index: 1, type: ngon, sides: 7)\n"
            L"createShape(index: 2, type: path, path: \"M0.5,0 L1,0.5 L0.5,1 L0,0.5 Z "
            L"M0.5,0.3 L0.7,0.5 L0.5,0.7 L0.3,0.5 Z\")\n"
            L"createObject(index: 0, size: (width: 0.3, height: 0.3), position: (x: 0.1, y: 0.1), "
            L"fill: (type: color, color: 0), shape: 0)\n"
            L"createObject(index: 1, size: (width: 0.3, height: 0.3), position: (x: 0.6, y: 0.1), "
            L"fill: (type: color, color: 0), shape: 1)\n"
            L"createObject(index: 2, size: (width: 0.3, height: 0.3), position: (x: 0.1, y: 0.6), "
            L"fill: (type: color, color: 0), shape: 2)\n"
            L"bindWindow(index: 0, target: self)\n"
            L"animateParameter(0, 1000, object: obj(0), parameter: object.shape, "
            L"value: (identity, ngon(sides: 7)), type: align)\n"
            L"animateParameter(0, 1000, object: obj(2), parameter: object.shape, "
            L"value: (identity, ngon(sides: 6)), type: field)\n";
        wmove::Chart blend;
        std::wstring err;
        if (!ParseCase(blendChart, blend, err)) {
            printf("[FAIL] shape blend: ");
            WriteStdout(err);
            printf("\n");
            ++failures;
        } else {
            const wmove::ChartSource program(&blend);
            const wmove::CompiledChart cc = wmove::CompileChart(blend);
            const wmove::TableSource table(&cc);

            const auto outlineOf = [](const std::vector<wmove::DrawnObject>& list, int index,
                                      std::vector<wmove::platform::PathOp>& out) {
                for (const wmove::DrawnObject& o : list) {
                    if (o.index == index) {
                        out = o.shapePath;
                        return true;
                    }
                }
                return false;
            };
            const auto apart = [](const std::vector<wmove::platform::PathOp>& a,
                                  const std::vector<wmove::platform::PathOp>& b) {
                if (a.size() != b.size()) {
                    return 1e9;
                }
                double worst = 0.0;
                for (size_t i = 0; i < a.size(); ++i) {
                    if (a[i].cmd != b[i].cmd) {
                        return 1e9;
                    }
                    for (int k = 0; k < 3; ++k) {
                        worst = std::fmax(worst, std::fabs(a[i].p[k].x - b[i].p[k].x));
                        worst = std::fmax(worst, std::fabs(a[i].p[k].y - b[i].p[k].y));
                    }
                }
                return worst;
            };

            // Blend 0 and 1 are the two written outlines themselves, not a point on
            // a resampled curve -- that is what makes the rest state exact.
            int stateA0 = -1;
            int stateB0 = -1;
            int stateA2 = -1;
            int stateB2 = -1;
            for (const wmove::Clock& c : blend.clocks) {
                for (const wmove::ObjectParamSegment& p : c.objParams) {
                    if (p.prop != wmove::ObjectParamProp::ShapeGroup) {
                        continue;
                    }
                    if (p.object == 0) {
                        stateA0 = p.stateA;
                        stateB0 = p.stateB;
                    } else if (p.object == 2) {
                        stateA2 = p.stateA;
                        stateB2 = p.stateB;
                    }
                }
            }
            const auto statePath = [&blend](int index) {
                if (index < 0 || static_cast<size_t>(index) >= blend.shapeStates.size()) {
                    return std::vector<wmove::platform::PathOp>{};
                }
                return blend.shapeStates[static_cast<size_t>(index)].path;
            };

            std::vector<wmove::platform::PathOp> atZero;
            std::vector<wmove::platform::PathOp> ringZero;
            std::vector<wmove::platform::PathOp> builtFrame;
            bool endpoints = false;
            if (stateA0 >= 0 && stateB0 >= 0 && stateA2 >= 0 && stateB2 >= 0) {
                const auto list0 = program.ObjectsAt(0.0, 0);
                endpoints = outlineOf(list0, 0, atZero) && outlineOf(list0, 2, ringZero) &&
                            apart(atZero, statePath(stateA0)) < 1e-9 &&
                            apart(ringZero, statePath(stateA2)) < 1e-9;
            }
            // Blend 0 and 1 are the two states themselves, not points on a
            // resampled curve -- that is what keeps the rest outline exact and
            // lets a chained segment start where this one stops.
            if (endpoints && stateA0 >= 0 && stateB0 >= 0) {
                std::wstring why;
                const auto a = statePath(stateA0);
                const auto b = statePath(stateB0);
                const bool atStart = wmove::shapemorph::Build(a, b, 0.0,
                                                              wmove::shapemorph::Method::Align,
                                                              builtFrame, why) &&
                                     apart(builtFrame, a) < 1e-9;
                const bool atFinish = wmove::shapemorph::Build(a, b, 1.0,
                                                              wmove::shapemorph::Method::Align,
                                                              builtFrame, why) &&
                                      apart(builtFrame, b) < 1e-9;
                endpoints = atStart && atFinish;
            }

            // align keeps one vertex per point of the pair, so the count is fixed
            // between the ends; that is what lets a few keys describe it.
            bool steady = true;
            size_t count = 0;
            for (double t = 100.0; t < 900.0; t += 100.0) {
                std::vector<wmove::platform::PathOp> mid;
                if (!outlineOf(program.ObjectsAt(t, 0), 0, mid)) {
                    steady = false;
                    break;
                }
                if (count == 0) {
                    count = mid.size();
                } else if (mid.size() != count) {
                    steady = false;
                }
            }

            double worstAlign = 0.0;
            double worstField = 0.0;
            bool modesOk = true;
            size_t fieldCounts = 0;
            size_t firstFieldCount = 0;
            for (double t = 0.0; t <= blend.durationMs; t += 7.0) {
                const auto a = program.ObjectsAt(t, 0);
                const auto b = table.ObjectsAt(t, 0);
                std::vector<wmove::platform::PathOp> pa0;
                std::vector<wmove::platform::PathOp> pb0;
                std::vector<wmove::platform::PathOp> pa2;
                std::vector<wmove::platform::PathOp> pb2;
                if (!outlineOf(a, 0, pa0) || !outlineOf(b, 0, pb0) ||
                    !outlineOf(a, 2, pa2) || !outlineOf(b, 2, pb2)) {
                    modesOk = false;
                    break;
                }
                worstAlign = std::fmax(worstAlign, apart(pa0, pb0));
                worstField = std::fmax(worstField, apart(pa2, pb2));
                if (firstFieldCount == 0) {
                    firstFieldCount = pa2.size();
                } else if (pa2.size() != firstFieldCount) {
                    ++fieldCounts;
                }
            }

            // The shape is the parameter, so a `type:` or a state that contradicts
            // itself is a written mistake, not something to paper over.
            const auto rejects = [](const std::wstring& text, const wchar_t* what) {
                wmove::Chart bad;
                std::wstring reason;
                if (ParseCase(text, bad, reason)) {
                    printf("[FAIL] shape blend: accepted %ls\n", what);
                    return false;
                }
                return true;
            };
            const std::wstring head =
                L"#plugin basic-shapes(1.0+)\nUnits:ms\nDuration:800\nCoordUnits:percent\n"
                L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.8, height: 0.8, layer: 0)\n"
                L"createColor(index: 0, type: pure, rgb: \"#44AAFF\")\n"
                L"createShape(index: 0, type: star, points: 5, inner: 0.42)\n"
                L"createShape(index: 1, type: ngon, sides: 7)\n"
                L"createObject(index: 0, size: (width: 0.3, height: 0.3), position: (x: 0.1, y: 0.1), "
                L"fill: (type: color, color: 0), shape: 0)\n";
            const auto object = [&head](int index, double x, int shape) {
                return head + L"createObject(index: " + std::to_wstring(index) +
                       L", size: (width: 0.3, height: 0.3), position: (x: " +
                       std::to_wstring(x) + L", y: 0.1), fill: (type: color, color: 0), shape: " +
                       std::to_wstring(shape) + L")\n";
            };
            const std::wstring sameEnds = head +
                L"animateParameter(0, 400, object: obj(0), parameter: object.shape, "
                L"value: (identity, identity))\n";
            const std::wstring missingShape = head +
                L"animateParameter(0, 400, object: obj(0), parameter: object.shape, "
                L"value: (identity, shape[9]))\n";
            const std::wstring sharedShape = object(1, 0.6, 0) +
                L"animateParameter(0, 400, object: obj(1), parameter: object.shape, "
                L"value: (identity, ngon(sides: 6)))\n";
            const std::wstring typeOnPlain = head +
                L"animateParameter(0, 400, object: obj(0), parameter: object.shape.inner, "
                L"value: (0.42, 0.1), type: field)\n";
            const std::wstring identityOnScale = head +
                L"animateParameter(0, 400, object: obj(0), parameter: object.scale, "
                L"value: (identity, 2))\n";
            const std::wstring morphType = head +
                L"createShape(index: 2, type: morph, from: 0, to: 1)\n";
            const std::wstring plainShape = head +
                L"createObject(index: 2, size: (width: 0.3, height: 0.3), position: (x: 0.1, y: 0.6), "
                L"fill: (type: color, color: 0), shape: (type: rect))\n"
                L"animateParameter(0, 400, object: obj(2), parameter: object.shape, "
                L"value: (identity, ngon(sides: 6)))\n";
            const std::wstring overlap = head +
                L"animateParameter(0, 500, object: obj(0), parameter: object.shape, "
                L"value: (identity, ngon(sides: 6)))\n"
                L"animateParameter(250, 800, object: obj(0), parameter: object.shape, "
                L"value: (identity, star(points: 6)))\n";
            const size_t negativeCount = 8;
            const bool negatives = rejects(sameEnds, L"a morph onto itself") &&
                                   rejects(missingShape, L"a state that was never declared") &&
                                   rejects(sharedShape, L"two objects morphing one shape") &&
                                   rejects(typeOnPlain, L"type: on a plain parameter") &&
                                   rejects(identityOnScale, L"identity on a scalar") &&
                                   rejects(morphType, L"createShape(type: morph)") &&
                                   rejects(plainShape, L"object.shape on an inline shape") &&
                                   rejects(overlap, L"identity while the previous morph is running");

            if (!endpoints) {
                printf("[FAIL] shape blend: blend 0 / 1 did not land on the written states\n");
                ++failures;
            } else if (!steady) {
                printf("[FAIL] shape blend: align changed its vertex count mid-blend\n");
                ++failures;
            } else if (!modesOk || worstAlign > 1e-4 || worstField > 2e-3) {
                printf("[FAIL] shape blend: program vs table drifted (align %.5f, field %.5f)\n",
                       worstAlign, worstField);
                ++failures;
            } else if (fieldCounts == 0) {
                printf("[FAIL] shape blend: the field morph never changed topology\n");
                ++failures;
            } else if (!negatives) {
                ++failures;
            } else {
                const wmove::CompiledShape* starShape = cc.FindShape(0);
                const wmove::CompiledShape* ringShape = cc.FindShape(2);
                printf("[OK] shape blend: align %zu points x %zu keys, field %zu keys x %zu steps, "
                       "%.5f / %.5f apart, %zu negatives refused\n",
                       count, starShape != nullptr ? starShape->track.size() : 0,
                       ringShape != nullptr ? ringShape->track.size() : 0, fieldCounts,
                       worstAlign, worstField, negativeCount);
            }
        }
    }

    // `identity` is the state the object has at the instant the statement starts,
    // not the value createObject declared: a second morph chained from identity
    // must pick up where the first one stopped, and a statement after a gap must
    // read the declaration again.
    {
        const wchar_t* chain =
            L"#plugin basic-shapes(1.0+)\nUnits:ms\nDuration:3000\nCoordUnits:percent\n"
            L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.8, height: 0.8, layer: 0)\n"
            L"createColor(index: 0, type: pure, rgb: \"#44AAFF\")\n"
            L"createShape(index: 0, type: star, points: 5, inner: 0.42)\n"
            L"createObject(index: 0, size: (width: 0.3, height: 0.3), "
            L"position: (x: 0.1, y: 0.1), fill: (type: color, color: 0), shape: 0)\n"
            L"animateParameter(0, 500, object: obj(0), parameter: object.shape, "
            L"value: (identity, ngon(sides: 7)))\n"
            L"animateParameter(500, 1000, object: obj(0), parameter: object.shape, "
            L"value: (identity, arrow(shaft: 0.40, head: 0.34)))\n"
            L"animateParameter(0, 500, object: obj(0), parameter: y, value: (0.1, 0.5))\n"
            L"animateParameter(500, 1000, object: obj(0), parameter: y, value: (identity, 0.2))\n"
            L"animateParameter(2000, 2400, object: obj(0), parameter: y, value: (identity, 0.3))\n";
        wmove::Chart c;
        std::wstring err;
        if (!ParseCase(chain, c, err)) {
            printf("[FAIL] identity chain: ");
            WriteStdout(err);
            printf("\n");
            ++failures;
        } else {
            int states[4] = {-1, -1, -1, -1};
            int morphs = 0;
            std::vector<const wmove::ObjectParamSegment*> ys;
            for (const wmove::Clock& clock : c.clocks) {
                for (const wmove::ObjectParamSegment& p : clock.objParams) {
                    if (p.object != 0) {
                        continue;
                    }
                    if (p.prop == wmove::ObjectParamProp::ShapeGroup && morphs < 2) {
                        states[morphs * 2] = p.stateA;
                        states[morphs * 2 + 1] = p.stateB;
                        ++morphs;
                    } else if (p.prop == wmove::ObjectParamProp::Y) {
                        ys.push_back(&p);
                    }
                }
            }
            const auto same = [&c](int a, int b) {
                if (a < 0 || b < 0 || static_cast<size_t>(a) >= c.shapeStates.size() ||
                    static_cast<size_t>(b) >= c.shapeStates.size()) {
                    return false;
                }
                const auto& pa = c.shapeStates[static_cast<size_t>(a)].path;
                const auto& pb = c.shapeStates[static_cast<size_t>(b)].path;
                if (pa.size() != pb.size() || pa.empty()) {
                    return false;
                }
                for (size_t i = 0; i < pa.size(); ++i) {
                    if (pa[i].cmd != pb[i].cmd) {
                        return false;
                    }
                    for (int k = 0; k < 3; ++k) {
                        if (std::fabs(pa[i].p[k].x - pb[i].p[k].x) > 1e-9 ||
                            std::fabs(pa[i].p[k].y - pb[i].p[k].y) > 1e-9) {
                            return false;
                        }
                    }
                }
                return true;
            };
            const bool shapeChained = morphs == 2 && same(states[1], states[2]) &&
                                      !same(states[0], states[2]);
            const bool scalarChained = ys.size() == 3 &&
                                       std::fabs(ys[1]->from - 0.5) < 1e-12 &&
                                       std::fabs(ys[1]->to - 0.2) < 1e-12 &&
                                       std::fabs(ys[2]->from - 0.1) < 1e-12;
            // A `space: view` field keeps one unit for life, so a px literal on a pt field
            // is refused by naming both units. `identity` reports the declared unit,
            // so chaining cannot introduce the clash.
            const std::wstring mixedUnit =
                std::wstring(L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                             L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.8, height: 0.5, "
                             L"layer: 0)\n"
                             L"createColor(index: 0, type: pure, rgb: \"#44AAFF\")\n"
                             L"createObject(index: 0, size: (width: 0.2, height: 0.2), "
                             L"position: (x: 0.1, y: 0.1), fill: (type: color, color: 0), "
                             L"shape: (type: rect), space: view, window: 0)\n"
                             L"animateParameter(0, 500, object: obj(0), parameter: y, "
                             L"value: (identity, 120px))\n");
            wmove::Chart badChart;
            std::wstring badError;
            const bool unitRefused = !wmove::ParseChartText(mixedUnit, badChart, badError) &&
                                     badError.find(L"不能互插") != std::wstring::npos;
            if (!shapeChained || !scalarChained || !unitRefused) {
                printf("[FAIL] identity chain: the second statement did not start from the first "
                       "one's end (shape %d, scalars %zu, %.4f / %.4f, units %d)\n",
                       shapeChained ? 1 : 0, ys.size(),
                       ys.size() > 1 ? ys[1]->from : -1.0, ys.size() > 2 ? ys[2]->from : -1.0,
                       unitRefused ? 1 : 0);
                ++failures;
            } else {
                printf("[OK] identity chain: second morph starts on the first one's end, "
                       "a later statement reads the declaration again, px on a pt field refused\n");
            }
        }
    }

    // `#` is a directive marker and nothing else, so comments are C/C++ style and
    // an unclaimed directive is an error; `#plugin` collects what the chart needs.
    {
        const std::wstring source =
            L"#plugin star-pack(1.0+)\n"
            L"// 行注释，整行都会被丢掉\n"
            L"/* 块注释\n"
            L"   跨了一行，里面的 # 不是指令 */\n"
            L"Units:ms\n"
            L"Duration:1000\n"
            L"CoordUnits:percent\n"
            L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.8, height: 0.8, layer: 0)\n"
            L"createColor(index: 0, type: pure, rgb: \"#44AAFF\")\n"   // # inside quotes
            L"createObject(index: 0, size: (width: 0.2, height: 0.2), "
            L"position: (x: 0.1, y: 0.1), fill: (type: color, color: 0), "
            L"shape: (type: rect))\n";
        wmove::Chart c;
        std::wstring err;
        bool ok = wmove::ParseChartSource(source, L"inline.wmc", c, err);
        const bool manifest = ok && c.plugins.size() == 1 && c.plugins[0].name == L"star-pack" &&
                              c.plugins[0].version == L"1.0+";
        const bool quoted = ok && c.colors.size() == 1 && c.colors[0].r == 0x44 &&
                            c.colors[0].g == 0xAA && c.colors[0].b == 0xFF;

        const auto refused = [](const std::wstring& text, const wchar_t* needle) {
            wmove::Chart bad;
            std::wstring why;
            return !wmove::ParseChartSource(text, L"inline.wmc", bad, why) &&
                   why.find(needle) != std::wstring::npos;
        };
        const bool unknownDirective = refused(L"#foo bar\nUnits:ms\n", L"未知的 # 指令");
        // Every one of these is now asserted by code, not by wording: the sentence
        // under a code may be reworded, the code may not quietly change.
        const bool lateDirective =
            refused(L"Units:ms\nDuration:500\n#plugin glow\n", L"PRE3001");
        const bool duplicate = refused(L"#plugin glow\n#plugin glow(1.0)\nUnits:ms\n", L"PRE3005");
        const bool bareDirective = refused(L"#plugin\nUnits:ms\n", L"PRE3002");
        // The comma split works: the second name is reached and then refused for
        // not being installed, which is a different error and a later one.
        const bool splitList =
            refused(L"#plugin star-pack(1.1), ghost\nUnits:ms\n", L"PRE3006");
        if (!manifest || !quoted || !unknownDirective || !lateDirective || !duplicate ||
            !bareDirective || !splitList) {
            printf("[FAIL] directives: manifest %d, quoted # %d, unknown %d, late %d, dup %d, "
                   "bare %d, split %d (%ls)\n",
                   manifest ? 1 : 0, quoted ? 1 : 0, unknownDirective ? 1 : 0,
                   lateDirective ? 1 : 0, duplicate ? 1 : 0, bareDirective ? 1 : 0,
                   splitList ? 1 : 0, ok ? L"" : err.c_str());
            ++failures;
        } else {
            printf("[OK] directives: # is never a comment, /* */ spans lines, #plugin builds "
                   "the manifest, five mistakes refused\n");
        }

        // The manifest also has to survive into a .wmb: a compiled file states
        // what it was built with, otherwise the player cannot know what to load.
        if (ok) {
            wmove::CompiledChart cc = wmove::CompileChart(c);
            std::wstring why;
            wmove::CompiledChart back;
            const std::wstring path =
                wmove::platform::TempDirectory() + L"wmove-plugin-selftest.wmb";
            bool kept = wmove::SaveCompiled(cc, path, why);
            if (kept) {
                kept = wmove::LoadCompiled(path, back, why);
            }
            wmove::platform::RemoveFile(path);
            const bool same = kept && back.plugins.size() == 1 &&
                              back.plugins[0].name == L"star-pack" &&
                              back.plugins[0].version == L"1.0+";
            if (!same) {
                printf("[FAIL] plugin manifest: .wmb did not roundtrip the manifest (%d, %ls)\n",
                       kept ? 1 : 0, why.c_str());
                ++failures;
            } else {
                printf("[OK] plugin manifest: .wmb v13 carries the declared plugins\n");
            }
        }
    }

    // Version brackets have one grammar: digits and dots, one optional '+'.
    {
        const auto refused = [](const wchar_t* text) {
            wmove::PluginVersion v;
            return !wmove::ParsePluginVersion(text, v);
        };
        wmove::PluginVersion exact;
        wmove::PluginVersion atLeast;
        wmove::PluginVersion any;
        wmove::PluginVersion major;
        const bool parsed = wmove::ParsePluginVersion(L"1.2", exact) && !exact.any &&
                            !exact.atLeast && exact.parts.size() == 2 && exact.parts[0] == 1 &&
                            exact.parts[1] == 2 &&
                            wmove::ParsePluginVersion(L"1.2+", atLeast) && atLeast.atLeast &&
                            !atLeast.any && wmove::ParsePluginVersion(L"", any) && any.any &&
                            wmove::ParsePluginVersion(L"3", major) && major.parts.size() == 1;
        const bool bad = refused(L">=1.0") && refused(L"1..2") && refused(L"+1") &&
                         refused(L"1.2++") && refused(L"1.2.") && refused(L"1.2-beta") &&
                         refused(L"(1.2)");

        wmove::PluginVersion v12;
        wmove::PluginVersion v120;
        wmove::PluginVersion v13;
        wmove::PluginVersion v11;
        wmove::PluginVersion v20;
        wmove::PluginVersion none;
        wmove::ParsePluginVersion(L"1.2", v12);
        wmove::ParsePluginVersion(L"1.2.0", v120);
        wmove::ParsePluginVersion(L"1.3", v13);
        wmove::ParsePluginVersion(L"1.1", v11);
        wmove::ParsePluginVersion(L"2.0", v20);
        wmove::ParsePluginVersion(L"", none);
        const bool satisfied = wmove::PluginVersionSatisfied(exact, v12) &&
                               wmove::PluginVersionSatisfied(exact, v120) &&
                               !wmove::PluginVersionSatisfied(exact, v13) &&
                               !wmove::PluginVersionSatisfied(exact, v11) &&
                               wmove::PluginVersionSatisfied(atLeast, v12) &&
                               wmove::PluginVersionSatisfied(atLeast, v13) &&
                               wmove::PluginVersionSatisfied(atLeast, v20) &&
                               !wmove::PluginVersionSatisfied(atLeast, v11) &&
                               !wmove::PluginVersionSatisfied(atLeast, none) &&
                               wmove::PluginVersionSatisfied(any, v11) &&
                               wmove::PluginVersionSatisfied(any, none);

        wmove::Chart versionChart;
        std::wstring why;
        const bool refusedAtParse =
            !wmove::ParseChartSource(L"#plugin glow(>=1.0)\nUnits:ms\n", L"inline.wmc",
                                      versionChart, why) &&
            why.find(L"PRE3004") != std::wstring::npos;

        if (!parsed || !bad || !satisfied || !refusedAtParse) {
            printf("[FAIL] plugin version: parse %d, refused %d, satisfy %d, chart %d (%ls)\n",
                   parsed ? 1 : 0, bad ? 1 : 0, satisfied ? 1 : 0, refusedAtParse ? 1 : 0,
                   why.c_str());
            ++failures;
        } else {
            printf("[OK] plugin version: 1.2 exact, 1.2+ or newer, empty means any, "
                   ">= and stray dots refused\n");
        }
    }

    // A plugin extends the kernel through the C contract only: declared in the
    // chart, registered through the same table a DLL would hand over, baked at
    // compile time. Nothing undeclared is reachable.
    {
        wmove::plugins::RegisterBuiltins();
        const bool healthy = wmove::plugins::BuiltinProblem().empty();

        // The error-code table is the index the reference is written from, so a
        // malformed or duplicate id has to fail here, not in a document nobody
        // re-reads.
        const std::wstring codeTable = wmove::diag::Validate();
        if (!codeTable.empty()) {
            printf("[FAIL] error codes: %ls\n", codeTable.c_str());
            ++failures;
        }

        const std::wstring source =
            L"#plugin star-pack(1.1)\n"
            L"Units:ms\n"
            L"Duration:1000\n"
            L"CoordUnits:percent\n"
            L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.8, height: 0.8, layer: 0)\n"
            L"createColor(index: 0, type: pure, rgb: \"#7FC8FF\")\n"
            L"createObject(index: 0, size: (width: 0.3, height: 0.3), "
            L"position: (x: 0.2, y: 0.2), fill: (type: color, color: 0), "
            L"shape: (type: pentagram, spikes: 5, inner: 0.382))\n";
        wmove::Chart chart;
        std::wstring why;
        const bool built = wmove::ParseChartSource(source, L"inline.wmc", chart, why) &&
                           chart.shapes.size() == 1 && chart.shapes[0].path.size() >= 11;

        const auto refused = [](const std::wstring& text, const wchar_t* needle) {
            wmove::Chart bad;
            std::wstring reason;
            return !wmove::ParseChartSource(text, L"inline.wmc", bad, reason) &&
                   reason.find(needle) != std::wstring::npos;
        };
        // Same chart, plugin not declared: the message has to name the plugin
        // rather than pretend the shape does not exist.
        const std::wstring undeclared = [&] {
            std::wstring text = source;
            text.replace(0, text.find(L'\n') + 1, L"");
            return text;
        }();
        const bool needsDeclaration =
            refused(undeclared, L"由插件 “star-pack” 提供");
        const bool refusesUnknown =
            refused(L"#plugin ghost\n" + undeclared, L"PRE3006");
        const bool refusesVersion =
            refused(L"#plugin star-pack(1.2)\n" + undeclared, L"PRE3007");

        // The contract itself: a render entry without a bake is not accepted,
        // because the compiled file could not carry what it draws.
        const ::WmEntry badEntry = { L"halo", WM_ENTRY_RENDER, nullptr, nullptr, nullptr, nullptr };
        const ::WmPluginInfo badInfo = { WMOVE_PLUGIN_ABI, L"bad-pack", L"1.0", &badEntry, 1 };
        std::wstring contractWhy;
        const bool refusesNoBake =
            !wmove::plugins::AddBuiltin(badInfo, contractWhy) &&
            contractWhy.find(L"expand") != std::wstring::npos;

        if (!healthy || !built || !needsDeclaration || !refusesUnknown || !refusesVersion ||
            !refusesNoBake) {
            printf("[FAIL] plugins: healthy %d, built %d, undeclared %d, unknown %d, "
                   "version %d, no-bake %d (%ls)\n",
                   healthy ? 1 : 0, built ? 1 : 0, needsDeclaration ? 1 : 0,
                   refusesUnknown ? 1 : 0, refusesVersion ? 1 : 0, refusesNoBake ? 1 : 0,
                   why.c_str());
            ++failures;
        } else {
            printf("[OK] plugins: #plugin star-pack bakes shape.pentagram, undeclared name "
                   "says who provides it, unknown/old/no-bake refused\n");
        }

        // A plugin may put its own bytes in the .wmb, but the file is only playable
        // if the plugin can read them back. That bargain is what this checks: the
        // payload survives the round trip, and a payload nobody can vouch for is
        // refused instead of being skipped.
        if (built) {
            wmove::CompiledChart compiled = wmove::CompileChart(chart);
            std::wstring reason;
            const std::wstring path =
                wmove::platform::TempDirectory() + L"wmove-plugin-chunk-selftest.wmb";
            wmove::CompiledChart back;
            bool kept = wmove::SaveCompiled(compiled, path, reason);
            if (kept) {
                kept = wmove::LoadCompiled(path, back, reason);
            }
            wmove::platform::RemoveFile(path);
            const bool carried = kept && back.plugins.size() == 1 &&
                                 back.plugins[0].chunks.size() == 1 &&
                                 back.plugins[0].chunks[0].bytes.size() == sizeof(double) * 2;
            const bool accepted = carried && wmove::plugins::Accept(back.plugins, reason);

            wmove::CompiledChart broken = back;
            bool refusedBadBytes = false;
            bool refusedMissing = false;
            if (carried) {
                broken.plugins[0].chunks[0].bytes.resize(3);
                std::wstring whyBad;
                refusedBadBytes = !wmove::plugins::Accept(broken.plugins, whyBad) &&
                                  whyBad.find(L"长度") != std::wstring::npos;

                std::vector<wmove::CompiledPlugin> ghost(1);
                ghost[0].name = L"ghost";
                std::wstring whyGhost;
                refusedMissing = !wmove::plugins::Accept(ghost, whyGhost) &&
                                 whyGhost.find(L"没有安装") != std::wstring::npos;
            }
            if (!carried || !accepted || !refusedBadBytes || !refusedMissing) {
                printf("[FAIL] plugin chunks: carried %d, accepted %d, bad bytes %d, "
                       "missing %d (%ls)\n",
                       carried ? 1 : 0, accepted ? 1 : 0, refusedBadBytes ? 1 : 0,
                       refusedMissing ? 1 : 0, reason.c_str());
                ++failures;
            } else {
                printf("[OK] plugin chunks: .wmb carries the plugin's bytes, read back on "
                       "load, malformed payload or absent plugin refused\n");
            }
        }
        wmove::plugins::Deactivate();
    }

    // A plugin may add a verb of its own. The kernel never learns the word: the
    // statement is replaced by the text the plugin writes, and everything after
    // that point sees ordinary statements.
    {
        std::wstring reason;
        const std::wstring head = L"Units:ms\nDuration:2000\n"
                                  L"createWindow(index: 0, x: 0.1, y: 0.1, width: 0.8,"
                                  L" height: 0.8, layer: 0)\n"
                                  L"bindWindow(index: 0, target: self)\n"
                                  L"createColor(index: 0, type: pure, rgb: \"#112233\")\n";

        // 1) Without the plugin declared, the statement says who provides it.
        wmove::Chart undeclared;
        std::wstring undeclaredErr;
        const bool hinted =
            !wmove::ParseChartText(head + L"basicRow(index: 0, object: 0, color: 0)\n",
                                   undeclared, undeclaredErr) &&
            undeclaredErr.find(L"basic-shapes") != std::wstring::npos;

        // 2) Declared: the verb expands into the shapes and objects it stands for.
        wmove::Chart grown;
        std::wstring grownErr;
        const bool expanded =
            ParseCase(L"#plugin basic-shapes(1.1+)\n" + head +
                          L"basicRow(index: 10, object: 20, y: 0.4, size: 0.18, gap: 0.04,"
                          L" color: 0)\n",
                      grown, grownErr) &&
            grown.shapes.size() == 4 && grown.objects.size() == 4 &&
            grown.objects[0].shapeIndex == 10 && grown.objects[3].shapeIndex == 13 &&
            grown.shapes[0].kind == wmove::ObjectShapeKind::Path;

        // 3) Its own arguments are its own business: a parameter it does not know
        //    is refused by the plugin, in the plugin's words.
        wmove::Chart nonsense;
        std::wstring nonsenseErr;
        const bool strict =
            !ParseCase(L"#plugin basic-shapes(1.1+)\n" + head +
                           L"basicRow(nonsense: 3)\n",
                       nonsense, nonsenseErr) &&
            nonsenseErr.find(L"不认识参数") != std::wstring::npos;

        // 4) An extension point the kernel cannot dispatch is refused when the
        //    plugin is installed, not accepted and quietly ignored.
        const WmEntry templateEntry{ L"halo", WM_ENTRY_TEMPLATE, nullptr, &DummyExpand, nullptr, nullptr };
        const WmPluginInfo templateInfo{ WMOVE_PLUGIN_ABI, L"selftest-template", L"1.0",
                                         &templateEntry, 1, nullptr };
        std::wstring refusal;
        const bool refused = !wmove::plugins::AddPlugin(templateInfo, L"selftest", refusal) &&
                             refusal.find(L"template") != std::wstring::npos;

        if (!hinted || !expanded || !strict || !refused) {
            printf("[FAIL] plugin statements: hinted %d, expanded %d, strict %d, refused %d"
                   " (shapes %zu objects %zu first %d) (%ls / %ls / %ls / %ls)\n",
                   hinted ? 1 : 0, expanded ? 1 : 0, strict ? 1 : 0, refused ? 1 : 0,
                   grown.shapes.size(), grown.objects.size(),
                   grown.objects.empty() ? -99 : grown.objects[0].shapeIndex,
                   undeclaredErr.c_str(), grownErr.c_str(), nonsenseErr.c_str(),
                   refusal.c_str());
            ++failures;
        } else {
            printf("[OK] plugin statements: an undeclared verb names its plugin, a declared "
                   "one expands into shape/object statements, unknown arguments refused, "
                   "undispatchable kinds refused at install\n");
        }
        wmove::plugins::Deactivate();
    }

    // A plugin may also write motion instead of text. The trajectory it emits is
    // numbers in the chart's units -- the same list `movePosition` takes -- so it
    // lands in the ordinary move track and the compiler writes the rows. The step
    // is the kernel's, and the plugin is told it rather than choosing it.
    {
        const WmEntry trackEntry{ L"arc", WM_ENTRY_TRACK, nullptr, &TrackExpand, nullptr, nullptr };
        const WmPluginInfo trackInfo{ WMOVE_PLUGIN_ABI, L"selftest-track", L"1.0",
                                      &trackEntry, 1, nullptr };
        std::wstring reason;
        const bool added = wmove::plugins::AddPlugin(trackInfo, L"selftest", reason);
        gTrackSawStep = false;

        const std::wstring chartText =
            L"Units:ms\nDuration:1000\nCoordUnits:px\n"
            L"createWindow(index: 0, x: 0, y: 0, width: 800, height: 600, layer: 0)\n"
            L"bindWindow(index: 0, target: self)\n";
        wmove::Chart hinted;
        std::wstring hintedErr;
        const bool hintsProvider =
            !ParseCase(chartText + L"arc(0, 1000, 100, 100, 500, 100)\n", hinted, hintedErr) &&
            hintedErr.find(L"selftest-track") != std::wstring::npos;

        wmove::Chart curled;
        std::wstring curledErr;
        const bool expanded =
            added && ParseCase(L"#plugin selftest-track(1.0)\n" + chartText +
                                   L"arc(0, 1000, 100, 100, 500, 100)\n",
                               curled, curledErr) &&
            curled.clocks[0].moves.size() == 1 &&
            curled.clocks[0].moves[0].points.size() == 4 &&
            curled.clocks[0].moves[0].points[0].x == 100 &&
            curled.clocks[0].moves[0].points[1].x == 200 &&
            curled.clocks[0].moves[0].points[3].x == 500 &&
            std::fabs(curled.clocks[0].moves[0].startMs) < 1e-9 &&
            std::fabs(curled.clocks[0].moves[0].endMs - 1000.0) < 1e-9;

        if (!hintsProvider || !expanded || !gTrackSawStep) {
            printf("[FAIL] plugin tracks: hinted %d, expanded %d, step %d (%.2f ms) "
                   "(%ls / %ls)\n",
                   hintsProvider ? 1 : 0, expanded ? 1 : 0, gTrackSawStep ? 1 : 0, gTrackStep,
                   hintedErr.c_str(), curledErr.c_str());
            ++failures;
        } else {
            printf("[OK] plugin tracks: a track verb lands in the move track as %zu control "
                   "points, the kernel hands the plugin its %.0f ms step\n",
                   curled.clocks[0].moves[0].points.size(), gTrackStep);
        }
        wmove::plugins::Deactivate();
    }

    // The other channel: a track entry may write a size ramp instead of a
    // trajectory, and the numbers land in the size table with the same
    // treatment (times scaled, windows taken from the statement). `controlSize`
    // itself is such an entry now, so this path is the one the language uses.
    {
        const WmEntry sizeEntry{ L"ramp", WM_ENTRY_TRACK, nullptr, &SizeTrackExpand, nullptr,
                                 nullptr };
        const WmPluginInfo sizeInfo{ WMOVE_PLUGIN_ABI, L"selftest-track-size", L"1.0",
                                     &sizeEntry, 1, nullptr };
        std::wstring reason;
        const bool added = wmove::plugins::AddPlugin(sizeInfo, L"selftest", reason);

        wmove::Chart ramp;
        std::wstring rampErr;
        const bool sized =
            added && ParseCase(L"#plugin selftest-track-size(1.0)\n"
                               L"Units:ms\nDuration:1000\nCoordUnits:px\n"
                               L"ramp()\n",
                               ramp, rampErr) &&
            ramp.SizeCount() == 1 && ramp.MoveCount() == 0 &&
            ramp.clocks[0].sizes[0].from.cx == 400 && ramp.clocks[0].sizes[0].from.cy == 300 &&
            ramp.clocks[0].sizes[0].to.cx == 800 && ramp.clocks[0].sizes[0].to.cy == 600 &&
            std::fabs(ramp.clocks[0].sizes[0].startMs) < 1e-9 &&
            std::fabs(ramp.clocks[0].sizes[0].endMs - 1000.0) < 1e-9;

        // A pair is two ends of one position: a size channel inside one has no
        // side to sit on, and the kernel refuses the statement rather than
        // dropping it. Which code it reports is secondary -- it must not parse.
        wmove::Chart paired;
        std::wstring pairedErr;
        const bool pairRefused =
            added && !ParseCase(L"#plugin selftest-track-size(1.0)\n"
                                L"Units:ms\nDuration:1000\nCoordUnits:px\n"
                                L"createWindow(index: 0, x: 0, y: 0, width: 800, height: 600, "
                                L"layer: 0)\n"
                                L"<transform=(screen, screen)>{ =[group:1]\n"
                                L"    ramp()\n"
                                L"}~>{\n"
                                L"    ramp()\n"
                                L"}\n",
                                paired, pairedErr) &&
            !pairedErr.empty();

        // And the text side really did move out: a bad unit in `controlSize` is
        // reported by the plugin, with the code the language always used and the
        // verb's own name in the message.
        wmove::Chart badUnits;
        std::wstring badErr;
        const bool unitRefused =
            !ParseCase(L"Units:ms\ncontrolSize(0, 1x, 400, 300, 800, 600)\n", badUnits, badErr) &&
            badErr.find(L"controlSize") != std::wstring::npos &&
            badErr.find(L"WM3002") != std::wstring::npos;

        if (!sized || !pairRefused || !unitRefused) {
            printf("[FAIL] size channel: sized %d, pair refused %d, unit refused %d\n",
                   sized ? 1 : 0, pairRefused ? 1 : 0, unitRefused ? 1 : 0);
            WriteStdout(L"  ramp:     ");
            WriteStdout(rampErr);
            WriteStdout(L"\n  pair:     ");
            WriteStdout(pairedErr);
            WriteStdout(L"\n  bad unit: ");
            WriteStdout(badErr);
            WriteStdout(L"\n");
            ++failures;
        } else {
            printf("[OK] size channel: a track verb writes a size ramp into the size table, "
                   "and a pair refuses it\n");
        }
        wmove::plugins::Deactivate();
    }
    // The playback side of the contract. A handler is the only extension point
    // that runs after the file is compiled, so what has to hold is different:
    // the entry declares events (number, verb, flags), the file records that
    // number, and the load is where "somebody answers this number" is decided --
    // never the moment the playhead arrives, and never by counting plugins.
    {
        const WmEventDecl pingEvents[] = { { 2, L"ping", nullptr, 0 }, { 1, L"blink", nullptr, 0 } };
        double probeValue = 0.0;
        const WmEntry pingEntry{ L"pinger", WM_ENTRY_HANDLER, &probeValue, nullptr, nullptr,
                                 nullptr, &PingHandler, pingEvents, 2 };
        const WmPluginInfo pingInfo{ WMOVE_PLUGIN_ABI, L"selftest-handler", L"1.2", &pingEntry, 1,
                                     nullptr };
        std::wstring why;
        const bool added = wmove::plugins::AddPlugin(pingInfo, L"selftest", why);

        const auto row = [](std::uint16_t action, const wchar_t* plugin, const wchar_t* verb,
                            int version) {
            wmove::CompiledHandler h;
            h.action = action;
            h.plugin = plugin;
            h.verb = verb;
            h.version = version;
            return h;
        };
        // 1.2 is packed as 102 in the file -- major * 100 + minor.
        const std::vector<wmove::CompiledHandler> good{ row(0x0100, L"selftest-handler", L"ping", 102),
                                                        row(0x0101, L"selftest-handler", L"BLINK", 102) };
        const bool bound = added && wmove::plugins::BindHandlers(good, why) &&
                           wmove::plugins::HandlerAt(0x0100) != nullptr &&
                           wmove::plugins::HandlerAt(0x0101) != nullptr &&
                           wmove::plugins::HandlerAt(0x0102) == nullptr &&
                           wmove::plugins::HandlerAt(0x0100)->fn == &PingHandler &&
                           wmove::plugins::HandlerAt(0x0101)->fn == &PingHandler;

        // The pointer is live, not merely non-null: calling it has to reach the
        // plugin's own code with the event, the clock and its `user` intact.
        WmEvent event{};
        event.id = 7;
        event.action = 0x0100;
        event.timeMs = 120.0;
        WmClock clock{};
        clock.nowMs = 150.0;
        double written = 0.0;
        WmOut out{};
        out.user = &written;
        out.emit_number = &HandlerNumber;
        wchar_t message[128] = L"";
        WmError raw{ message, static_cast<int>(std::size(message)), nullptr };
        const wmove::plugins::HandlerBinding* binding = wmove::plugins::HandlerAt(0x0100);
        const bool called = bound && binding != nullptr &&
                            binding->fn(binding->user, &event, &clock, &out, &raw) == 1 &&
                            gHandlerCalls == 1 && gHandlerLastId == 7 &&
                            std::fabs(gHandlerLastNow - 150.0) < 1e-9 &&
                            std::fabs(written - 157.0) < 1e-9;

        const auto bindFails = [](const std::vector<wmove::CompiledHandler>& rows,
                                  const wchar_t* code) {
            std::wstring reason;
            return !wmove::plugins::BindHandlers(rows, reason) &&
                   reason.find(code) != std::wstring::npos;
        };
        const bool missingVerb = bindFails({ row(0x0100, L"selftest-handler", L"nope", 102) },
                                           L"PLG5006");
        const bool doubleBound = bindFails({ row(0x0100, L"selftest-handler", L"ping", 102),
                                             row(0x0101, L"selftest-handler", L"Ping", 102) },
                                           L"PLG5007");
        const bool tooOld =
            bindFails({ row(0x0100, L"selftest-handler", L"ping", 200) }, L"PLG5003");
        const bool notInstalled =
            bindFails({ row(0x0100, L"selftest-ghost", L"ping", 102) }, L"PLG5001");
        // The number is the compiler's, so a file may carry any number it likes:
        // 0x0177 still binds, because the table is what says whose it is.
        const bool freeNumber =
            wmove::plugins::BindHandlers({ row(0x0177, L"selftest-handler", L"ping", 102) }, why) &&
            wmove::plugins::HandlerAt(0x0177) != nullptr;

        // And the entry itself is checked before any file mentions it.
        const auto refuseEntry = [](const WmEntry& entry, const wchar_t* name,
                                    const wchar_t* needle) {
            const WmPluginInfo info{ WMOVE_PLUGIN_ABI, name, L"1.0", &entry, 1, nullptr };
            std::wstring reason;
            return !wmove::plugins::AddPlugin(info, L"selftest", reason) &&
                   reason.find(needle) != std::wstring::npos;
        };
        const bool noCallback = refuseEntry(
            WmEntry{ .name = L"silent", .kind = WM_ENTRY_HANDLER, .handler = nullptr,
                     .events = pingEvents, .eventCount = 2 },
            L"selftest-handler-nofn", L"PLG3008");
        const bool bakedAnyway = refuseEntry(
            WmEntry{ .name = L"hybrid", .kind = WM_ENTRY_HANDLER, .expand = &DummyExpand,
                     .handler = &PingHandler, .events = pingEvents, .eventCount = 2 },
            L"selftest-handler-bake", L"PLG3009");
        const bool noVerbs = refuseEntry(
            WmEntry{ .name = L"mute", .kind = WM_ENTRY_HANDLER, .handler = &PingHandler,
                     .events = nullptr, .eventCount = 0 },
            L"selftest-handler-mute", L"PLG3010");
        const bool strayHandler = refuseEntry(
            WmEntry{ .name = L"stray", .kind = WM_ENTRY_SHAPE, .expand = &DummyExpand,
                     .handler = &PingHandler, .events = pingEvents, .eventCount = 2 },
            L"selftest-handler-stray", L"PLG3012");
        // Two events in one entry may not share a verb: the compiler would not know
        // which one a statement means. Numbers are not the plugin's business any
        // more, so there is nothing to collide there.
        const WmEventDecl twice[] = { { 1, L"tick", nullptr, 0 }, { 1, L"TICK", nullptr, 0 } };
        const bool duplicateVerb = refuseEntry(
            WmEntry{ .name = L"echo", .kind = WM_ENTRY_HANDLER, .handler = &PingHandler,
                     .events = twice, .eventCount = 2 },
            L"selftest-handler-sameverb", L"PLG3013");
        const WmEventDecl tickA[] = { { 1, L"tick", nullptr, 0 } };
        const WmEventDecl tickB[] = { { 1, L"TICK", nullptr, 0 } };
        const WmEntry clashEntries[2] = {
            WmEntry{ .name = L"ticker", .kind = WM_ENTRY_HANDLER, .handler = &PingHandler,
                     .events = tickA, .eventCount = 1 },
            WmEntry{ .name = L"tocker", .kind = WM_ENTRY_HANDLER, .handler = &PingHandler,
                     .events = tickB, .eventCount = 1 } };
        const WmPluginInfo clashInfo{ WMOVE_PLUGIN_ABI, L"selftest-handler-clash", L"1.0",
                                      clashEntries, 2, nullptr };
        std::wstring clashWhy;
        const bool clashRefused = !wmove::plugins::AddPlugin(clashInfo, L"selftest", clashWhy) &&
                                  clashWhy.find(L"PLG3013") != std::wstring::npos;

        // And a verb is a name shared by every installed plugin: a second plugin
        // answering `ping` is refused no matter which order the two were installed.
        const WmEventDecl taken[] = { { 1, L"ping", nullptr, 0 } };
        const WmEntry takenEntry{ L"booper", WM_ENTRY_HANDLER, nullptr, nullptr, nullptr,
                                  nullptr, &PingHandler, taken, 1 };
        const WmPluginInfo takenInfo{ WMOVE_PLUGIN_ABI, L"selftest-handler-taken", L"1.0",
                                      &takenEntry, 1, nullptr };
        std::wstring takenWhy;
        const bool numberTaken =
            !wmove::plugins::AddPlugin(takenInfo, L"selftest", takenWhy) &&
            takenWhy.find(L"PLG3013") != std::wstring::npos;

        // A verb nobody can reduce has to be complete in itself, and the
        // declaration is where that is checked: the arguments the compiler reads
        // the statement against. Half a declaration is refused while the plugin
        // registers, because the alternative is discovering the hole at playback.
        // (How the event is carried out is not declared here any more: that column
        // belongs to the compiler, which fills it from what the player drives.)
        const WmParamDecl badTypeParams[] = { { L"n", 9, 1 } };
        const WmEventDecl badType[] = { { 1, L"pigbad", badTypeParams, 1 } };
        const bool unknownType = refuseEntry(
            WmEntry{ .name = L"odd", .kind = WM_ENTRY_HANDLER, .handler = &PingHandler,
                     .events = badType, .eventCount = 1 },
            L"selftest-handler-badtype", L"PLG3014");
        const WmEventDecl halfSig[] = { { 1, L"pighalf", nullptr, 2 } };
        const bool countWithoutTable = refuseEntry(
            WmEntry{ .name = L"half", .kind = WM_ENTRY_HANDLER, .handler = &PingHandler,
                     .events = halfSig, .eventCount = 1 },
            L"selftest-handler-halfsig", L"PLG3014");
        const WmParamDecl latePositional[] = { { L"a", WM_PARAM_NUMBER, 1 },
                                               { nullptr, WM_PARAM_NUMBER, 0 } };
        const WmEventDecl lateOrder[] = { { 1, L"piglater", latePositional, 2 } };
        const bool positionalLate = refuseEntry(
            WmEntry{ .name = L"late", .kind = WM_ENTRY_HANDLER, .handler = &PingHandler,
                     .events = lateOrder, .eventCount = 1 },
            L"selftest-handler-late", L"PLG3016");
        const WmParamDecl twinParams[] = { { L"a", WM_PARAM_NUMBER, 1 },
                                           { L"A", WM_PARAM_TEXT, 0 } };
        const WmEventDecl twins[] = { { 1, L"pigtwin", twinParams, 2 } };
        const bool twinNames = refuseEntry(
            WmEntry{ .name = L"twin", .kind = WM_ENTRY_HANDLER, .handler = &PingHandler,
                     .events = twins, .eventCount = 1 },
            L"selftest-handler-twin", L"PLG3017");

        // One word, one owner. `motion` answers `movePosition` by supplying the
        // numbers the kernel then bakes, so a handler taking that name would be
        // installed and never called -- refused at the door, not at the first
        // chart that silently did nothing.
        const WmEventDecl kernelWord[] = { { 1, L"movePosition", nullptr, 0 } };
        const bool shadowedByKernel = refuseEntry(
            WmEntry{ .name = L"shadow", .kind = WM_ENTRY_HANDLER, .handler = &PingHandler,
                     .events = kernelWord, .eventCount = 1 },
            L"selftest-handler-shadow", L"PLG3022");
        // ...and the other way round: a track may not take a word a handler
        // already answers. `ping` is the verb this very block registered.
        const bool trackedOverHandler = refuseEntry(
            WmEntry{ L"ping", WM_ENTRY_TRACK, nullptr, &TrackExpand, nullptr, nullptr },
            L"selftest-track-shadow", L"PLG3023");

        // What the kernel can drive is the only remaining half: a chart may only
        // ask for a way of running an event the player implements, and today that
        // is `once` and `tween` -- one moment, or every frame of a span. `sample`
        // is the kernel reading its own rows and `eval` would mean what tween
        // already means to a plugin, so neither is on offer.
        const std::uint16_t supported = wmove::plugins::HandlerOpcodeSupport();
        const bool driveMask = supported == ((1u << 1) | (1u << 2));

        if (!bound || !called || !missingVerb || !doubleBound || !tooOld || !notInstalled ||
            !freeNumber || !noCallback || !bakedAnyway || !noVerbs || !strayHandler ||
            !duplicateVerb || !clashRefused || !numberTaken ||
            !unknownType || !countWithoutTable || !positionalLate || !twinNames ||
            !shadowedByKernel || !trackedOverHandler || !driveMask) {
            printf("[FAIL] handler channel: bound %d, called %d, missing %d, double %d, old %d, "
                   "absent %d, freenum %d, no-fn %d, bake %d, no-events %d, stray %d, "
                   "dupverb %d, clash %d, taken %d, bad-type %d, half-sig %d, "
                   "late-pos %d, twin %d, kernel-word %d, track-word %d, drive-mask %d\n",
                   bound ? 1 : 0, called ? 1 : 0, missingVerb ? 1 : 0, doubleBound ? 1 : 0,
                   tooOld ? 1 : 0, notInstalled ? 1 : 0, freeNumber ? 1 : 0, noCallback ? 1 : 0,
                   bakedAnyway ? 1 : 0, noVerbs ? 1 : 0, strayHandler ? 1 : 0,
                   duplicateVerb ? 1 : 0, clashRefused ? 1 : 0, numberTaken ? 1 : 0,
                   unknownType ? 1 : 0, countWithoutTable ? 1 : 0,
                   positionalLate ? 1 : 0, twinNames ? 1 : 0, shadowedByKernel ? 1 : 0,
                   trackedOverHandler ? 1 : 0, driveMask ? 1 : 0);
            WriteStdout(L"  bind:  " + why + L"\n  clash: " + clashWhy + L"\n  taken: " +
                        takenWhy + L"\n");
            ++failures;
        } else {
            printf("[OK] handler channel: a plugin declares the verb and its arguments, the file "
                   "carries the numbers and the column, and a half declaration is refused\n");
        }

        // The statement side of the same bargain, end to end: a chart writes the
        // verb, the compiler reads it against the declaration, and what comes out
        // is one row of the event table -- with the moment its scope starts, the
        // payload the signature produced, and a number handed out per file. If any
        // of that were left to the player, this is the test that would not notice
        // until a live window failed to blink.
        bool chartEvent = false;
        bool scopeStart = false;
        bool textInterned = false;
        bool timesRead = false;
        bool rowNamed = false;
        bool missingRefused = false;
        std::wstring rowWhy;
        std::wstring activateWhy;
        std::wstring parseWhy;
        std::wstring brokenWhy;
        {
            const WmParamDecl rowParams[] = {
                { nullptr, WM_PARAM_TEXT, 1 },   // positional: blip("hi", …)
                { L"times", WM_PARAM_INT, 0 },
            };
            const WmEventDecl rowEvents[] = { { 1, L"blip", rowParams, 2 } };
            const WmEntry rowEntry{ L"pinger", WM_ENTRY_HANDLER, nullptr, nullptr, nullptr,
                                     nullptr, &PingHandler, rowEvents, 1 };
            const WmPluginInfo rowInfo{ WMOVE_PLUGIN_ABI, L"selftest-events", L"1.0",
                                         &rowEntry, 1, nullptr };
            if (wmove::plugins::AddPlugin(rowInfo, L"selftest", rowWhy)) {
                std::vector<wmove::PluginRequirement> needs;
                for (const wmove::plugins::Plugin& known : wmove::plugins::List()) {
                    if (!wmove::plugins::IsActive(known.name)) {
                        continue;
                    }
                    wmove::PluginRequirement need;
                    need.name = known.name;
                    needs.push_back(std::move(need));
                }
                const std::vector<wmove::PluginRequirement> previous = needs;
                wmove::PluginRequirement mine;
                mine.name = L"selftest-events";
                needs.push_back(std::move(mine));
                if (wmove::plugins::Activate(needs, activateWhy)) {
                    const std::wstring text =
                        L"#plugin selftest-events(1.0)\n"
                        L"Target:WindowsMove\nUnits:ms\nCoordUnits:percent\nDuration:4000\n"
                        L"{\n"
                        L"    controlSize(500, 1500, 0.5, 0.5, 0.3, 0.3)\n"
                        L"    blip(\"hi\", times: 3)\n"
                        L"}\n";
                    wmove::Chart chart;
                    if (ParseCase(text, chart, parseWhy)) {
                        chartEvent = chart.handlerEvents.size() == 1;
                        if (chartEvent) {
                            // The block starts where its first timed statement
                            // starts, so the event lands at 500 ms and not at 0.
                            scopeStart = std::abs(chart.handlerEvents[0].timeMs - 500.0) < 0.001;
                        }
                        const wmove::CompiledChart compiled = wmove::CompileChart(chart, 4.0);

                        rowNamed = compiled.handlers.size() == 1 &&
                                   compiled.handlers[0].plugin == L"selftest-events" &&
                                   compiled.handlers[0].verb == L"blip" &&
                                   compiled.handlers[0].version == 100 &&
                                   compiled.handlers[0].action == 0x0100;
                        for (const wmove::CompiledEvent& ev : compiled.events) {
                            if (ev.action != 0x0100) {
                                continue;
                            }
                            chartEvent = chartEvent && ev.opcode == 1 &&
                                         ev.timeMs > 499.0 && ev.timeMs < 501.0;
                            std::size_t at = ev.payload;
                            while (at + 4 <= compiled.payloadPool.size()) {
                                const unsigned tag = compiled.payloadPool[at];
                                const std::size_t size =
                                    static_cast<std::size_t>(compiled.payloadPool[at + 2]) |
                                    (static_cast<std::size_t>(compiled.payloadPool[at + 3]) << 8);
                                if (at + 4 + size > compiled.payloadPool.size()) {
                                    break;
                                }
                                if (tag == 4 && size == 4) {
                                    std::uint32_t slot = 0;
                                    std::memcpy(&slot, compiled.payloadPool.data() + at + 4, 4);
                                    textInterned = slot < compiled.stringPool.size() &&
                                                   compiled.stringPool[slot] == L"hi";
                                } else if (tag == 2 && size == 4) {
                                    std::int32_t n = 0;
                                    std::memcpy(&n, compiled.payloadPool.data() + at + 4, 4);
                                    timesRead = n == 3;
                                }
                                at += 4 + size;
                            }
                        }
                    }
                    // Half a statement is refused where it was written: the
                    // required argument is missing, and the answer names it.
                    const std::wstring broken =
                        L"#plugin selftest-events(1.0)\n"
                        L"Target:WindowsMove\nUnits:ms\nCoordUnits:percent\nDuration:4000\n"
                        L"{\n"
                        L"    blip(times: 3)\n"
                        L"}\n";
                    wmove::Chart discarded;
                    if (!ParseCase(broken, discarded, brokenWhy)) {
                        missingRefused =
                            brokenWhy.find(L"WM1006") != std::wstring::npos &&
                            brokenWhy.find(L"blip") != std::wstring::npos;
                    }
                }
                // Put the table back the way the rest of the run expects it: this
                // test needed one extra plugin on, not a different world.
                wmove::plugins::Deactivate();
                std::wstring restoreWhy;
                wmove::plugins::Activate(previous, restoreWhy);
            }
        }
        if (!chartEvent || !scopeStart || !textInterned || !timesRead || !rowNamed ||
            !missingRefused) {

            WriteStdout(L"  why: " + rowWhy + L" / " + activateWhy + L" / " + parseWhy +
                        L" / " + brokenWhy + L"\n");
            printf("[FAIL] handler chart: row %d, scope %d, text %d, times %d, named %d, "
                   "missing %d\n",
                   chartEvent ? 1 : 0, scopeStart ? 1 : 0, textInterned ? 1 : 0,
                   timesRead ? 1 : 0, rowNamed ? 1 : 0, missingRefused ? 1 : 0);
            ++failures;
        } else {
            printf("[OK] handler chart: a verb written in a chart becomes one row, at the start "
                   "of its scope, with its payload and per-file number\n");
        }
        wmove::plugins::ClearHandlers();
    }
    // The compiler hands out the numbers, so two files may number one verb
    // differently -- and that is fine, because each carries the table.
    {
        std::vector<wmove::HandlerUse> uses{ { L"motion", L"ping", 102 },
                                             { L"easier", L"blink", 100 },
                                             { L"MOTION", L"PING", 102 } };
        std::vector<wmove::CompiledHandler> table;
        std::wstring why;
        const bool assigned = wmove::AssignHandlers(uses, table, why) && table.size() == 2 &&
                              table[0].action == 0x0100 && table[0].verb == L"ping" &&
                              table[1].action == 0x0101 && table[1].verb == L"blink";
        std::vector<wmove::HandlerUse> flipped{ { L"easier", L"blink", 100 },
                                                { L"motion", L"ping", 102 } };
        std::vector<wmove::CompiledHandler> second;
        const bool perFile = wmove::AssignHandlers(flipped, second, why) &&
                             second.size() == 2 && second[0].action == 0x0100 &&
                             second[0].verb == L"blink" && second[1].action == 0x0101 &&
                             second[1].verb == L"ping";
        if (!assigned || !perFile) {
            printf("[FAIL] opcode assignment: assigned %d, per-file %d (%zu rows)\n",
                   assigned ? 1 : 0, perFile ? 1 : 0, table.size());
            ++failures;
        } else {
            printf("[OK] opcode assignment: first use gets 0x0100, a repeat keeps its number, "
                   "and the number means nothing outside its file\n");
        }
    }
    // The event cursor is what turns a table into a schedule. Three things have to
    // stay apart, because the table took the trouble to keep them apart: the time
    // says when, the action says who is called, the opcode says whether there is
    // anything to call at all -- and a seek rebuilds instead of living through the
    // outside world twice.
    {
        const WmEventDecl cursorEvents[] = { { 1, L"cursorping", nullptr, 0 } };
        double cursorProbe = 0.0;
        const WmEntry cursorEntry{ L"pinger", WM_ENTRY_HANDLER, &cursorProbe, nullptr, nullptr,
                                   nullptr, &PingHandler, cursorEvents, 1 };
        const WmPluginInfo cursorInfo{ WMOVE_PLUGIN_ABI, L"selftest-cursor", L"1.0",
                                       &cursorEntry, 1, nullptr };
        const WmEventDecl failEvents[] = { { 1, L"cursorboom", nullptr, 0 } };
        const WmEntry failEntry{ L"boomer", WM_ENTRY_HANDLER, nullptr, nullptr, nullptr, nullptr,
                                 &FailHandler, failEvents, 1 };
        const WmPluginInfo failInfo{ WMOVE_PLUGIN_ABI, L"selftest-cursor-fail", L"1.0",
                                     &failEntry, 1, nullptr };
        std::wstring reason;
        const bool added = wmove::plugins::AddPlugin(cursorInfo, L"selftest", reason) &&
                           wmove::plugins::AddPlugin(failInfo, L"selftest", reason);

        wmove::CompiledChart c;
        c.seedValue = 42;
        wmove::CompiledEvent sample;
        sample.id = 1;
        sample.timeMs = 100.0;
        sample.action = wmove::kActSet;
        sample.opcode = wmove::kOpkSample;
        sample.flags = wmove::kEventPure;
        sample.targetKind = wmove::kTargetWindow;
        wmove::CompiledEvent ping;
        ping.id = 2;
        ping.timeMs = 200.0;
        ping.action = 0x0100;
        ping.opcode = wmove::kOpkOnce;
        ping.flags = wmove::kEventPure;
        ping.targetKind = wmove::kTargetObject;
        wmove::CompiledEvent world;
        world.id = 3;
        world.timeMs = 300.0;
        world.action = 0x0100;
        world.opcode = wmove::kOpkOnce;
        world.flags = static_cast<std::uint8_t>(wmove::kEventStateful | wmove::kEventExternal);
        world.targetKind = wmove::kTargetObject;
        c.events = { sample, ping, world };
        wmove::CompiledHandler row;
        row.action = 0x0100;
        row.plugin = L"selftest-cursor";
        row.verb = L"cursorping";
        row.version = 100;
        c.handlers = { row };
        const bool bound = added && wmove::plugins::BindHandlers(c.handlers, reason);

        wmove::EventCursor cursor;
        cursor.Bind(&c);
        wmove::CursorOutcome out;
        gHandlerCalls = 0;
        // A sample row is not a call: its data is already in the table, and the
        // player reads it on its own.
        const bool early = bound && cursor.Advance(150.0, out) && out.called == 0 &&
                           gHandlerCalls == 0;
        const bool mid = cursor.Advance(250.0, out) && out.called == 1 && gHandlerCalls == 1;
        const bool late = cursor.Advance(350.0, out) && out.called == 2 && gHandlerCalls == 2 &&
                          out.emitted.size() == 2 && out.emitted[0].value == 252.0;

        // Backwards is a rebuild, not a rewind: the pure event is recomputed, the
        // external one is suppressed because the world already saw it.
        out = wmove::CursorOutcome{};
        const bool rebuilt = cursor.Seek(250.0, out) && out.called == 1 && gHandlerCalls == 3 &&
                             out.emitted.size() == 1;
        out = wmove::CursorOutcome{};
        const bool forward = cursor.Advance(350.0, out) && out.called == 1 && gHandlerCalls == 4;
        // Rebuilding past the external event skips it: the world saw it once.
        out = wmove::CursorOutcome{};
        const bool externalSkipped = cursor.Seek(350.0, out) && out.called == 1 &&
                                     gHandlerCalls == 5;

        // An action with no binding cannot be carried out, and saying so beats
        // drawing a frame that silently lost the event.
        wmove::CompiledChart loose;
        wmove::CompiledEvent stray;
        stray.id = 1;
        stray.timeMs = 10.0;
        stray.action = 0x0177;
        stray.opcode = wmove::kOpkOnce;
        loose.events = { stray };
        wmove::EventCursor looseCursor;
        looseCursor.Bind(&loose);
        wmove::CursorOutcome looseOut;
        const bool unbound = !looseCursor.Advance(20.0, looseOut) && looseOut.code == L"RUN3002";

        // A handler that refuses is a run error with the plugin's words in it.
        wmove::CompiledChart failing;
        wmove::CompiledEvent boom;
        boom.id = 1;
        boom.timeMs = 10.0;
        boom.action = 0x0100;
        boom.opcode = wmove::kOpkOnce;
        failing.events = { boom };
        wmove::CompiledHandler failRow;
        failRow.action = 0x0100;
        failRow.plugin = L"selftest-cursor-fail";
        failRow.verb = L"cursorboom";
        failRow.version = 100;
        failing.handlers = { failRow };
        const bool boundFail = wmove::plugins::BindHandlers(failing.handlers, reason);
        wmove::EventCursor failCursor;
        failCursor.Bind(&failing);
        wmove::CursorOutcome failOut;
        const bool refused = boundFail && !failCursor.Advance(20.0, failOut) &&
                             failOut.code == L"RUN3003" &&
                             failOut.text.find(L"refused on purpose") != std::wstring::npos;

        // A table that is not in time order cannot be walked, so it is refused
        // before the first frame rather than played out of order.
        wmove::CompiledChart unsorted;
        wmove::CompiledEvent lateRow;
        lateRow.id = 1;
        lateRow.timeMs = 300.0;
        wmove::CompiledEvent earlyRow;
        earlyRow.id = 2;
        earlyRow.timeMs = 100.0;
        unsorted.events = { lateRow, earlyRow };
        wmove::EventCursor unsortedCursor;
        unsortedCursor.Bind(&unsorted);
        wmove::CursorOutcome unsortedOut;
        const bool orderRefused = !unsortedCursor.Advance(400.0, unsortedOut) &&
                                  unsortedOut.code == L"RUN3001";

        if (!early || !mid || !late || !rebuilt || !forward || !externalSkipped || !unbound ||
            !refused || !orderRefused) {
            WriteStdout(L"  cursor reason: " + reason + L"\n");
            printf("[FAIL] event cursor: walk %d %d %d, rebuild %d, forward %d, external %d, "
                   "unbound %d, refused %d, order %d\n",
                   early ? 1 : 0, mid ? 1 : 0, late ? 1 : 0, rebuilt ? 1 : 0, forward ? 1 : 0,
                   externalSkipped ? 1 : 0, unbound ? 1 : 0, refused ? 1 : 0,
                   orderRefused ? 1 : 0);
            ++failures;
        } else {
            printf("[OK] event cursor: time, action and opcode each decide one thing; "
                   "sample rows are not calls; a seek rebuilds without repeating the world\n");
        }
    }
    // What a handler wrote has to reach the picture, or the whole output channel is
    // a promise with nothing behind it. The cursor says which window and which
    // name; placing it is a separate, testable step -- and a name the window does
    // not have is reported instead of dropped.
    {
        wmove::ChartSample before;
        before.hasPosition = true;
        before.center.x = 10;
        before.center.y = 20;

        wmove::NumberEmit edge;
        edge.targetKind = static_cast<std::uint8_t>(wmove::kTargetWindow);
        edge.targetIndex = 0;
        edge.property = L"X";
        edge.value = 640.0;
        wmove::NumberEmit width;
        width.targetKind = static_cast<std::uint8_t>(wmove::kTargetWindow);
        width.targetIndex = 0;
        width.property = L"width";
        width.value = 300.0;
        wmove::NumberEmit elsewhere;
        elsewhere.targetKind = static_cast<std::uint8_t>(wmove::kTargetWindow);
        elsewhere.targetIndex = 1;
        elsewhere.property = L"y";
        elsewhere.value = 999.0;

        const std::wstring stray =
            wmove::ApplyWindowWrites({ edge, width, elsewhere }, 0, before);
        const bool landed = stray.empty() && before.hasX && std::fabs(before.x - 640.0) < 1e-9 &&
                            before.hasSize && std::fabs(before.size.cx - 300.0) < 1e-9 &&
                            !before.hasY && std::fabs(before.center.y - 20.0) < 1e-9;

        // A name with nowhere to land, and a kind with nothing behind it.
        wmove::ChartSample untouched;
        wmove::NumberEmit odd;
        odd.targetKind = static_cast<std::uint8_t>(wmove::kTargetWindow);
        odd.targetIndex = 0;
        odd.property = L"degree";
        odd.value = 1.0;
        const bool oddReported = wmove::ApplyWindowWrites({ odd }, 0, untouched) == L"degree" &&
                                 untouched.hasX == false && !wmove::WindowPropertyKnown(L"degree") &&
                                 wmove::WindowPropertyKnown(L"H") &&
                                 wmove::WindowPropertyKnown(L"w");

        if (!landed || !oddReported) {
            printf("[FAIL] handler output: landed %d, reported %d\n", landed ? 1 : 0,
                   oddReported ? 1 : 0);
            ++failures;
        } else {
            printf("[OK] handler output: a write lands where a sample row would, only on its "
                   "window, and a name the window lacks is reported\n");
        }
    }
    // The method channel, end to end: a plugin registers a way of carrying an
    // event out, a chart names it in <compile=…>, the file records which number
    // belongs to it, and the cursor drives it across the event's span. Four things
    // have to hold and each fails differently: the name resolves, the number is the
    // file's, the span reaches the event, and the driver stops when the span does.
    {
        const WmEventDecl wobbleEvents[] = { { 1, L"spin", nullptr, 0 } };
        const WmEntry methodEntries[] = {
            { L"spinner", WM_ENTRY_HANDLER, nullptr, nullptr, nullptr, nullptr, &PingHandler,
              wobbleEvents, 1 },
            { L"wobble", WM_ENTRY_METHOD, nullptr, nullptr, nullptr, nullptr, nullptr,
              nullptr, 0, &WobbleDrive },
        };
        const WmPluginInfo methodInfo{ WMOVE_PLUGIN_ABI, L"selftest-method", L"1.0",
                                       methodEntries, 2, nullptr };
        std::wstring addWhy;
        std::wstring activateWhy;
        std::wstring parseWhy;
        bool added = false;
        bool named = false;
        bool drivable = false;
        {
            added = wmove::plugins::AddPlugin(methodInfo, L"selftest", addWhy);
            std::vector<wmove::PluginRequirement> needs;
            for (const wmove::plugins::Plugin& known : wmove::plugins::List()) {
                if (!wmove::plugins::IsActive(known.name)) {
                    continue;
                }
                wmove::PluginRequirement need;
                need.name = known.name;
                needs.push_back(std::move(need));
            }
            const std::vector<wmove::PluginRequirement> previous = needs;
            wmove::PluginRequirement mine;
            mine.name = L"selftest-method";
            needs.push_back(std::move(mine));
            if (added && wmove::plugins::Activate(needs, activateWhy)) {
                // The four names the kernel keeps are not on offer to plugins, and
                // the method is reachable by name before any chart mentions it.
                named = wmove::plugins::KernelMethodOpcode(L"tween") == 2 &&
                        wmove::plugins::KernelMethodOpcode(L"Wobble") == 0;
                wmove::plugins::MethodSource source;
                std::wstring why;
                drivable = wmove::plugins::FindMethod(L"wobble", source, why) &&
                           source.plugin == L"selftest-method" &&
                           source.drive == &WobbleDrive;

                const std::wstring text =
                    L"#plugin selftest-method(1.0)\n"
                    L"Units:ms\nDuration:400\nCoordUnits:px\n"
                    L"createWindow(index: 0, x: 0, y: 0, width: 200, height: 100, layer: 0)\n"
                    L"<window=(0), compile=wobble>{\n"
                    L"    movePosition(0, 400, 0, 0, 100, 100)\n"
                    L"    spin()\n"
                    L"}\n";
                wmove::Chart chart;
                if (ParseCase(text, chart, parseWhy) && chart.handlerEvents.size() == 1) {
                    const wmove::CompiledChart compiled = wmove::CompileChart(chart, 4.0);
                    bool rowOk = compiled.methods.size() == 1 &&
                                 compiled.methods[0].code >= 0x10 &&
                                 compiled.methods[0].plugin == L"selftest-method" &&
                                 compiled.methods[0].name == L"wobble" &&
                                 compiled.methods[0].version == 100;
                    std::uint8_t code = 0;
                    double endMs = 0.0;
                    for (const wmove::CompiledEvent& ev : compiled.events) {
                        if (ev.action == 0x0100) {
                            code = ev.opcode;
                            endMs = ev.endMs;
                        }
                    }
                    // The span is the block: it starts at 0 ms and stops at 400,
                    // which is the block's last timed moment.
                    const bool spanOk = code == compiled.methods[0].code &&
                                        endMs > 399.5 && endMs < 400.5;

                    // Bind the way a load does, then walk: three frames inside the
                    // span, one at its end -- where the driver must not run.
                    std::wstring bindWhy;
                    const bool bound = wmove::plugins::BindMethods(compiled.methods, bindWhy) &&
                                       wmove::plugins::MethodAt(code) != nullptr &&
                                       wmove::plugins::MethodAt(code)->fn == &WobbleDrive;
                    wmove::EventCursor cursor;
                    cursor.Bind(&compiled);
                    gDriveCalls = 0;
                    wmove::CursorOutcome out;
                    const bool walked = cursor.Advance(0.0, out) && cursor.Advance(200.0, out) &&
                                        cursor.Advance(399.0, out);
                    const int inside = gDriveCalls;
                    const bool fractions = std::fabs(gDriveLastNow - 399.0) < 1e-9 &&
                                           std::fabs(gDriveLastSpan - 400.0) < 1e-9 &&
                                           gDriveLastValue > 0.99 && out.emitted.size() >= 3;
                    const bool stopped = cursor.Advance(400.0, out) && gDriveCalls == inside;
                    if (!(rowOk && spanOk && bound && walked && inside == 3 && fractions &&
                          stopped && named && drivable)) {
                        printf("[FAIL] method channel: row %d, span %d, bound %d, walked %d, "
                               "inside %d, fractions %d, stopped %d, named %d, find %d\n",
                               rowOk ? 1 : 0, spanOk ? 1 : 0, bound ? 1 : 0, walked ? 1 : 0,
                               inside, fractions ? 1 : 0, stopped ? 1 : 0, named ? 1 : 0,
                               drivable ? 1 : 0);
                        WriteStdout(L"  why: " + addWhy + L" / " + activateWhy + L" / " +
                                    parseWhy + L"\n");
                        ++failures;
                    } else {
                        printf("[OK] method channel: <compile=note> names a plugin's way, the "
                               "file numbers it from 0x10, the block gives the span, and the "
                               "driver stops at its end\n");
                    }
                } else {
                    printf("[FAIL] method channel: the chart did not parse\n");
                    WriteStdout(L"  why: " + parseWhy + L"\n");
                    ++failures;
                }
                wmove::plugins::Deactivate();
                std::wstring restoreWhy;
                wmove::plugins::Activate(previous, restoreWhy);
            } else {
                printf("[FAIL] method channel: plugin %d / activate\n", added ? 1 : 0);
                WriteStdout(L"  why: " + addWhy + L" / " + activateWhy + L"\n");
                ++failures;
            }
        }
    }
    // A plugin verb across a span. `<compile=tween>` on a block says "the events
    // in here run every frame from the block's start to its last moment"; the
    // animation beside them still bakes, because a baked file that also stored the
    // endpoints would hold the same numbers twice. Two verbs are declared with
    // different flags -- one pure, one external -- because a span has no moment to
    // replay: seeking into it asks the plugin again either way, and the flags must
    // not suppress that.
    {
        const WmEventDecl spanEvents[] = { { 1, L"tick", nullptr, 0 }, { 4, L"tock", nullptr, 0 } };
        const WmEntry spanEntry{ L"ticker",  WM_ENTRY_HANDLER, nullptr, nullptr, nullptr,
                                 nullptr,    &SpanHandler,     spanEvents, 2 };
        const WmPluginInfo spanInfo{ WMOVE_PLUGIN_ABI, L"selftest-span", L"1.0", &spanEntry, 1,
                                     nullptr };
        std::wstring addWhy;
        std::wstring activateWhy;
        std::wstring parseWhy;
        std::wstring plainWhy;
        const bool added = wmove::plugins::AddPlugin(spanInfo, L"selftest", addWhy);
        std::vector<wmove::PluginRequirement> needs;
        for (const wmove::plugins::Plugin& known : wmove::plugins::List()) {
            if (!wmove::plugins::IsActive(known.name)) {
                continue;
            }
            wmove::PluginRequirement need;
            need.name = known.name;
            needs.push_back(std::move(need));
        }
        const std::vector<wmove::PluginRequirement> previous = needs;
        wmove::PluginRequirement mine;
        mine.name = L"selftest-span";
        needs.push_back(std::move(mine));
        if (added && wmove::plugins::Activate(needs, activateWhy)) {
            const std::wstring head =
                L"#plugin selftest-span(1.0)\n"
                L"Units:ms\nDuration:400\nCoordUnits:px\n"
                L"createWindow(index: 0, x: 0, y: 0, width: 200, height: 100, layer: 0)\n";
            wmove::Chart spanned;
            const bool parsed =
                ParseCase(head + L"<window=(0), compile=tween>{\n"
                                 L"    movePosition(0, 400, 0, 0, 100, 100)\n"
                                 L"    tick()\n"
                                 L"    tock()\n"
                                 L"}\n",
                          spanned, parseWhy);
            wmove::Chart plain;
            const bool plainOk = ParseCase(head + L"<window=(0)>{\n"
                                                  L"    movePosition(0, 400, 0, 0, 100, 100)\n"
                                                  L"    tick()\n"
                                                  L"}\n",
                                           plain, plainWhy);
            // One scope, two windows: the handler event speaks for each of them,
            // exactly the way an animation statement becomes one track per window.
            wmove::Chart wide;
            const bool wideOk = ParseCase(head + L"createWindow(index: 1, x: 300, y: 0, width: 200, "
                                                 L"height: 100, layer: 0)\n"
                                                  L"<window=(0,1), compile=tween>{\n"
                                                  L"    movePosition(0, 400, 0, 0, 100, 100)\n"
                                                  L"    tick()\n"
                                                  L"}\n",
                                           wide, plainWhy);
            if (parsed && plainOk && wideOk) {
                const wmove::CompiledChart one = wmove::CompileChart(spanned, 4.0);
                const wmove::CompiledChart two = wmove::CompileChart(plain, 4.0);
                std::uint8_t tickCode = 0;
                std::uint8_t tockCode = 0;
                double       tickEnd = 0.0;
                for (const wmove::CompiledEvent& ev : one.events) {
                    if (ev.action == 0x0100) {
                        tickCode = ev.opcode;
                        tickEnd = ev.endMs;
                    } else if (ev.action == 0x0101) {
                        tockCode = ev.opcode;
                    }
                }
                std::uint8_t plainCode = 0;
                for (const wmove::CompiledEvent& ev : two.events) {
                    if (ev.action == 0x0100) {
                        plainCode = ev.opcode;
                    }
                }
                // Auto does not climb to tween: a plugin verb without <compile=…>
                // is still one moment, or every existing chart would silently
                // become a span the day the kernel taught a handler to be driven.
                const bool coded = tickCode == wmove::kOpkTween && tockCode == wmove::kOpkTween &&
                                   tickEnd > 399.5 && tickEnd < 400.5 &&
                                   plainCode == wmove::kOpkOnce;

                // Two windows in one scope: two events, one per window, each with
                // the whole block as its span.
                const wmove::CompiledChart both = wmove::CompileChart(wide, 4.0);
                bool sawWindow0 = false;
                bool sawWindow1 = false;
                bool wideOk2 = wide.handlerEvents.size() == 2;
                for (const wmove::CompiledEvent& ev : both.events) {
                    if (ev.action != 0x0100) {
                        continue;
                    }
                    wideOk2 = wideOk2 && ev.opcode == wmove::kOpkTween && ev.endMs > 399.5 &&
                              ev.targetKind == 1;
                    if (ev.targetIndex == 0) {
                        sawWindow0 = true;
                    } else if (ev.targetIndex == 1) {
                        sawWindow1 = true;
                    } else {
                        wideOk2 = false;
                    }
                }
                const bool perWindow = wideOk2 && sawWindow0 && sawWindow1;

                std::wstring bindWhy;
                const bool bound = wmove::plugins::BindHandlers(one.handlers, bindWhy);
                wmove::EventCursor cursor;
                cursor.Bind(&one);
                gSpanCalls = 0;
                wmove::CursorOutcome out;
                const bool walked = cursor.Advance(0.0, out) && cursor.Advance(200.0, out) &&
                                    cursor.Advance(399.0, out);
                const int inside = gSpanCalls;   // two verbs, three frames each
                const bool fractions = std::fabs(gSpanLastNow - 399.0) < 1e-9 &&
                                       std::fabs(gSpanLastSpan - 400.0) < 1e-9;
                const bool stopped = cursor.Advance(400.0, out) && gSpanCalls == inside;
                // Seeking backwards into the span: both verbs come back, external
                // flag and all, because a span is a function of the playhead. And
                // the step says it rebuilt -- that is what the host uses to forget
                // what the previous playhead wrote.
                const bool seekRebuilt =
                    cursor.Seek(200.0, out) && out.rebuilt && gSpanCalls == inside + 2;
                const bool still =
                    cursor.Advance(400.0, out) && gSpanCalls == inside + 2 && !out.rebuilt;
                if (!(coded && bound && walked && inside == 6 && fractions && stopped &&
                      seekRebuilt && still && perWindow)) {
                    printf("[FAIL] handler span: coded %d, bound %d, walked %d, inside %d, "
                           "fractions %d, stopped %d, rebuilt %d, still %d, wide %d\n",
                           coded ? 1 : 0, bound ? 1 : 0, walked ? 1 : 0, inside,
                           fractions ? 1 : 0, stopped ? 1 : 0, seekRebuilt ? 1 : 0,
                           still ? 1 : 0, perWindow ? 1 : 0);
                    WriteStdout(L"  why: " + addWhy + L" / " + activateWhy + L" / " + parseWhy +
                                L" / " + bindWhy + L"\n");
                    ++failures;
                } else {
                    printf("[OK] handler span: <compile=tween> carries a plugin verb across the "
                           "block, the handler runs every frame, a scope of two windows gives two "
                           "events, and a seek back into the span asks it again\n");
                }
            } else {
                printf("[FAIL] handler span: the chart did not parse\n");
                WriteStdout(L"  why: " + parseWhy + L" / " + plainWhy + L"\n");
                ++failures;
            }
            wmove::plugins::Deactivate();
            std::wstring restoreWhy;
            wmove::plugins::Activate(previous, restoreWhy);
        } else {
            printf("[FAIL] handler span: plugin %d / activate\n", added ? 1 : 0);
            WriteStdout(L"  why: " + addWhy + L" / " + activateWhy + L"\n");
            ++failures;
        }
    }
    {
        const WmEntry pairEntry{ L"arc", WM_ENTRY_TRACK, nullptr, &TrackExpand, nullptr, nullptr };
        const WmPluginInfo pairInfo{ WMOVE_PLUGIN_ABI, L"selftest-track-pair", L"1.0",
                                     &pairEntry, 1, nullptr };
        std::wstring reason;
        const bool added = wmove::plugins::AddPlugin(pairInfo, L"selftest", reason);
        const std::wstring head =
            L"#plugin selftest-track-pair(1.0)\n"
            L"Units:ms\nDuration:1000\nCoordUnits:px\n"
            L"createWindow(index: 0, x: 400, y: 300, width: 100, height: 100, layer: 0)\n"
            L"createWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 0)\n";

        wmove::Chart blended;
        std::wstring blendedErr;
        const bool paired =
            added &&
            ParseCase(head + L"<window=(0), transform=(screen, window(1))>{\n"
                             L"  arc(0, 1000, 0, 0, 0, 0)\n"
                             L"}~>{\n"
                             L"  arc(0, 1000, 0, 0, 0, 0)\n"
                             L"}\n",
                      blended, blendedErr) &&
            blended.transforms.size() == 1;
        const wmove::ChartSample s0 = wmove::SampleChart(blended, 0.0, 0);
        const wmove::ChartSample s1 = wmove::SampleChart(blended, 1000.0, 0);
        // Block A speaks screen: it starts where the curve says. Block B speaks
        // window(1), whose centre is (50,50): the curve's (500,100) lands there.
        const bool placed = paired && s0.hasPosition && std::fabs(s0.x - 100.0) < 2.0 &&
                            std::fabs(s0.y - 100.0) < 2.0 && s1.hasPosition &&
                            std::fabs(s1.x - 550.0) < 2.0 && std::fabs(s1.y - 150.0) < 2.0;

        wmove::Chart circularChart;
        std::wstring circularErr;
        const bool circular =
            !ParseCase(head + L"<window=(0), transform=(screen, window(0))>{\n"
                              L"  arc(0, 1000, 0, 0, 0, 0)\n"
                              L"}~>{\n"
                              L"  arc(0, 1000, 0, 0, 0, 0)\n"
                              L"}\n",
                       circularChart, circularErr) &&
            circularErr.find(L"自己动的窗口") != std::wstring::npos;

        if (!added || !paired || !placed || !circular) {
            printf("[FAIL] plugin tracks in a transform pair: added %d, paired %d, "
                   "placed %d, circular %d -- (%ld,%ld) (%.1f,%.1f) (%ls / %ls)\n",
                   added ? 1 : 0, paired ? 1 : 0, placed ? 1 : 0, circular ? 1 : 0,
                   static_cast<long>(s0.center.x), static_cast<long>(s0.center.y), s1.x, s1.y,
                   blendedErr.c_str(), circularErr.c_str());
            ++failures;
        } else {
            printf("[OK] plugin tracks in a transform pair: each block reads its own system, "
                   "a self-driving window is refused\n");
        }
        wmove::plugins::Deactivate();
    }

    // The kernel's own furniture is what makes a plugin useful: a trajectory is
    // just rows in the move table, so groups, easing, clocks and coordinate
    // systems reach it too. Nothing in the plugin knows or cares.
    {
        const WmEntry easeEntry{ L"arc", WM_ENTRY_TRACK, nullptr, &TrackExpand, nullptr, nullptr };
        const WmPluginInfo easeInfo{ WMOVE_PLUGIN_ABI, L"selftest-track-ease", L"1.0",
                                     &easeEntry, 1, nullptr };
        std::wstring reason;
        const bool added = wmove::plugins::AddPlugin(easeInfo, L"selftest", reason);
        const std::wstring body =
            L"#plugin selftest-track-ease(1.0)\n"
            L"#plugin selftest-curves(1.0)\n"
            L"Units:ms\nDuration:1000\nCoordUnits:px\n"
            L"createWindow(index: 0, x: 0, y: 0, width: 800, height: 600, layer: 0)\n";

        wmove::Chart plain;
        wmove::Chart eased;
        std::wstring plainErr;
        std::wstring easedErr;
        const bool built = added && ParseCase(body + L"arc(0, 1000, 0, 0, 0, 0)\n", plain, plainErr) &&
                           ParseCase(body + L"tangent(group: 2, mod: easein)\n"
                                             L"arc(0, 1000, 0, 0, 0, 0)=[group:2]\n",
                                     eased, easedErr);
        bool ok = built;
        if (ok) {
            const wmove::ChartSample p0 = wmove::SampleChart(plain, 0.0, 0);
            const wmove::ChartSample pm = wmove::SampleChart(plain, 500.0, 0);
            const wmove::ChartSample p1 = wmove::SampleChart(plain, 1000.0, 0);
            const wmove::ChartSample q0 = wmove::SampleChart(eased, 0.0, 0);
            const wmove::ChartSample qm = wmove::SampleChart(eased, 500.0, 0);
            const wmove::ChartSample q1 = wmove::SampleChart(eased, 1000.0, 0);
            const bool sameEnds = std::fabs(p0.x - q0.x) < 2.0 && std::fabs(p1.x - q1.x) < 2.0;
            const bool easedMid = (pm.x - qm.x) > 40.0;   // easein lags the plain midpoint
            const bool ranged = eased.groups.size() == 1 &&
                                std::fabs(eased.groups[0].startMs - 0.0) < 1.0 &&
                                std::fabs(eased.groups[0].endMs - 1000.0) < 1.0;
            if (!sameEnds || !easedMid || !ranged) {
                printf("[FAIL] plugin track in a group: ends %d, mid %.1f vs %.1f, range %d "
                       "(%ls / %ls)\n",
                       sameEnds ? 1 : 0, pm.x, qm.x, ranged ? 1 : 0, plainErr.c_str(),
                       easedErr.c_str());
                ++failures;
            } else {
                printf("[OK] plugin track in a group: the group spans the curve and its easing "
                       "moves it (%.0f vs %.0f at half time)\n", pm.x, qm.x);
            }
        } else {
            printf("[FAIL] plugin track in a group: could not build the pair (%ls / %ls)\n",
                   plainErr.c_str(), easedErr.c_str());
            ++failures;
        }
        wmove::plugins::Deactivate();
    }

    // v15: the event table is the instruction layer, so what has to survive a
    // file is not numbers but instructions -- ids, capability bits, the three
    // pools and who answers each plugin opcode. A section cut short has to be
    // refused, because half an instruction table plays the wrong animation and
    // says nothing while doing it.
    {
        wmove::CompiledChart c;
        c.durationMs = 1000.0;
        c.stepMs = 4.0;
        wmove::CompiledWindow win;
        win.index = 0;
        c.windows.push_back(win);
        c.samples.emplace_back();

        const std::uint8_t blob[] = { 1, 0, 8, 0, 0, 0, 0, 0, 0, 0, 0, 0,
                                      2, 0, 4, 0, 7, 0, 0, 0 };
        c.payloadPool.assign(blob, blob + sizeof(blob));

        wmove::CompiledEvent e1;
        e1.id = 1;
        e1.action = wmove::kActSet;
        e1.opcode = wmove::kOpkSample;
        e1.flags = wmove::kEventPure;
        e1.targetKind = wmove::kTargetWindow;
        e1.timeMs = 0.0;
        // v17: the content of a row-driven event lives in the record, so the file
        // has to carry which parameter and which rows -- not a payload to decode.
        e1.property = wmove::kSamplePropPosition;
        e1.rowFrom = 0;
        e1.rowTo = 250;
        e1.payload = 0;
        e1.payloadLen = 12;
        wmove::CompiledEvent e2;
        e2.id = 2;
        e2.action = wmove::kActSet;
        e2.opcode = wmove::kOpkTween;
        e2.flags = static_cast<std::uint8_t>(wmove::kEventStateful | wmove::kEventExternal);
        e2.targetKind = wmove::kTargetWindow;
        e2.timeMs = 250.0;
        e2.payload = 12;
        e2.payloadLen = 8;
        wmove::CompiledEvent e3;
        e3.id = 3;
        e3.action = 0x0100;
        e3.opcode = wmove::kOpkOnce;
        e3.flags = wmove::kEventPure;
        e3.targetKind = wmove::kTargetWindow;
        e3.timeMs = 900.0;
        c.events = { e1, e2, e3 };
        c.stringPool.push_back(L"x*2");
        wmove::CompiledHandler h;
        h.action = 0x0100;
        h.plugin = L"star-pack";
        h.verb = L"twinkle";
        h.version = 11;
        c.handlers.push_back(h);
        c.seedMode = 1;
        c.seedValue = 0x5DEECE66Dull;

        const std::wstring dir = wmove::platform::TempDirectory();
        bool roundOk = false;
        bool cutRefused = false;
        if (!dir.empty()) {
            const std::wstring path = dir + L"wmove-events-selftest.wmb";
            std::wstring why;
            if (wmove::SaveCompiled(c, path, why)) {
                wmove::CompiledChart back;
                if (wmove::LoadCompiled(path, back, why)) {
                    roundOk = back.events.size() == 3 && back.events[1].id == 2 &&
                              back.events[1].action == wmove::kActSet &&
                              back.events[1].opcode == wmove::kOpkTween &&
                              (back.events[1].flags & wmove::kEventExternal) != 0 &&
                              back.events[0].property == wmove::kSamplePropPosition &&
                              back.events[0].rowFrom == 0 && back.events[0].rowTo == 250 &&
                              std::fabs(back.events[2].timeMs - 900.0) < 0.001 &&
                              back.events[2].action == 0x0100 &&
                              back.events[2].opcode == wmove::kOpkOnce &&
                              back.payloadPool.size() == sizeof(blob) &&
                              back.stringPool.size() == 1 && back.stringPool[0] == L"x*2" &&
                              back.handlers.size() == 1 && back.handlers[0].verb == L"twinkle" &&
                              back.handlers[0].version == 11 &&
                              back.seedMode == 1 && back.seedValue == 0x5DEECE66Dull;
                }
                std::vector<std::uint8_t> bytes;
                FILE* src = nullptr;
                if (_wfopen_s(&src, path.c_str(), L"rb") == 0 && src) {
                    std::uint8_t buf[4096];
                    size_t got = 0;
                    while ((got = std::fread(buf, 1, sizeof(buf), src)) > 0) {
                        bytes.insert(bytes.end(), buf, buf + got);
                    }
                    std::fclose(src);
                }
                if (bytes.size() > 4) {
                    bytes.resize(bytes.size() - 4);   // drop the handler count
                    const std::wstring cut = dir + L"wmove-events-cut-selftest.wmb";
                    FILE* dst = nullptr;
                    if (_wfopen_s(&dst, cut.c_str(), L"wb") == 0 && dst) {
                        std::fwrite(bytes.data(), 1, bytes.size(), dst);
                        std::fclose(dst);
                        wmove::CompiledChart broken;
                        std::wstring cutErr;
                        cutRefused = !wmove::LoadCompiled(cut, broken, cutErr) &&
                                     cutErr.find(L"BIN2010") != std::wstring::npos;
                        wmove::platform::RemoveFile(cut);
                    }
                }
            }
            wmove::platform::RemoveFile(path);
        }
        if (!roundOk) {
            printf("[FAIL] events: v16 save/load lost the instruction table\n");
            ++failures;
        } else if (!cutRefused) {
            printf("[FAIL] events: a truncated handler table was accepted\n");
            ++failures;
        } else {
            printf("[OK] events: v16 carries id, action, opcode, flags, pools and bindings; a cut table is BIN2010\n");
        }
    }

    // v15: what the compiler can honestly put in the event table today is where
    // each animated span begins and which rows it owns -- not a second copy of
    // the rows themselves. Three spans, three events, in time order, each naming
    // its property and its row range.
    {
        const wchar_t* body = L"Units:ms\nDuration:2000\nCoordUnits:px\n"
                              L"createWindow(index: 0, x: 0, y: 0, width: 400, height: 300, layer: 0)\n"
                              L"movePosition(0, 500, 0, 0, 100, 100)\n"
                              L"movePosition(500, 1500, 100, 100, 300, 200)\n"
                              L"controlSize(1500, 2000, 300, 200, 100, 100)\n";
        wmove::Chart chart;
        std::wstring err;
        if (!ParseCase(body, chart, err)) {
            printf("[FAIL] events: could not build the sample-event chart (%ls)\n", err.c_str());
            ++failures;
        } else {
            const wmove::CompiledChart c = wmove::CompileChart(chart);
            const bool shape = c.events.size() == 3 &&
                               c.events[0].timeMs == 0.0 &&
                               std::fabs(c.events[1].timeMs - 500.0) < 0.001 &&
                               std::fabs(c.events[2].timeMs - 1500.0) < 0.001 &&
                               c.events[0].id == 1 && c.events[1].id == 2 && c.events[2].id == 3 &&
                               c.events[0].action == wmove::kActSet &&
                               c.events[0].opcode == wmove::kOpkSample &&
                               c.events[0].flags == wmove::kEventPure &&
                               c.events[0].targetKind == wmove::kTargetWindow &&
                               // v17: position, row 0, row 125 (500 ms at 4 ms) --
                               // in the record, not in a payload to be decoded.
                               c.events[0].property == wmove::kSamplePropPosition &&
                               c.events[0].rowFrom == 0 && c.events[0].rowTo == 125 &&
                               c.events[1].rowFrom == 125 && c.events[1].rowTo == 375 &&
                               c.events[2].property == wmove::kSamplePropSize &&
                               c.events[0].payloadLen == 0 && c.payloadPool.empty();
            bool kept = false;
            const std::wstring dir = wmove::platform::TempDirectory();
            if (shape && !dir.empty()) {
                const std::wstring path = dir + L"wmove-events-compile-selftest.wmb";
                std::wstring why;
                wmove::CompiledChart back;
                if (wmove::SaveCompiled(c, path, why) && wmove::LoadCompiled(path, back, why)) {
                    kept = back.events.size() == 3 &&
                           std::fabs(back.events[2].timeMs - 1500.0) < 0.001 &&
                           back.events[0].rowTo == 125 &&
                           back.events[2].property == wmove::kSamplePropSize &&
                           back.payloadPool.empty();
                }
                wmove::platform::RemoveFile(path);
            }
            if (!shape) {
                printf("[FAIL] events: %zu sample events, expected 3 (0/500/1500 ms) with rows in the record\n",
                       c.events.size());
                ++failures;
            } else if (!kept) {
                printf("[FAIL] events: compiled sample events did not survive the file\n");
                ++failures;
            } else {
                printf("[OK] events: one per span, property and rows 0..125 in the record itself\n");
            }
        }
    }

    // =[operation:N] is the one handle the author has on order: statements that
    // share a number are one step and are emitted in the order they were
    // written, and the step sits where its first statement was written. So a
    // statement written between two members of a step does not split it -- it
    // comes after the whole step. Without the parameter the same chart lays out
    // by line alone, and the middle statement lands in the middle.
    {
        const wchar_t* body =
            L"Units:ms\nDuration:2000\nCoordUnits:px\n"
            L"createWindow(index: 0, x: 0, y: 0, width: 400, height: 300, layer: 0)\n"
            L"createWindow(index: 1, x: 500, y: 0, width: 400, height: 300, layer: 0)\n"
            L"controlSize(0, 500, 400, 300, 200, 100)=[operation:1]\n"
            L"<window=(0)>\n"
            L"movePosition(0, 1000, 0, 0, 100, 100)\n"
            L"<window=(1)>\n"
            L"controlSize(0, 1000, 400, 300, 300, 200)=[operation:1]\n";
        wmove::Chart chart;
        std::wstring err;
        if (!ParseCase(body, chart, err)) {
            printf("[FAIL] operations: could not build the ordering chart (%ls)\n", err.c_str());
            ++failures;
        } else {
            const bool parsed = !chart.clocks.empty() && !chart.clocks[0].sizes.empty() &&
                                chart.clocks[0].sizes.at(0).operation == 1 &&
                                !chart.clocks[0].moves.empty() &&
                                chart.clocks[0].moves.at(0).operation == 0 &&
                                chart.clocks[0].sizes.at(1).operation == 1;
            const wmove::CompiledChart c = wmove::CompileChart(chart);
            const auto propOf = [](const wmove::CompiledEvent& e) {
                return static_cast<int>(e.property);
            };
            // size(win0) 0..125, then size(win1) 0..250, then pos(win0) 0..250.
            const bool stepped = c.events.size() == 3 &&
                                 c.events[0].timeMs == 0.0 && c.events[1].timeMs == 0.0 &&
                                 c.events[2].timeMs == 0.0 &&
                                 c.events[0].targetIndex == 0 && propOf(c.events[0]) == 2 &&
                                 c.events[1].targetIndex == 1 && propOf(c.events[1]) == 2 &&
                                 c.events[2].targetIndex == 0 && propOf(c.events[2]) == 1;
            if (!parsed) {
                printf("[FAIL] operations: =[operation:1] did not reach the segments\n");
                ++failures;
            } else if (!stepped) {
                printf("[FAIL] operations: %zu event(s); a step should stay together in written order\n",
                       c.events.size());
                ++failures;
            } else {
                printf("[OK] operations: one step keeps its members together and ahead of later lines\n");
            }
        }
    }

    // <compile=…> names the way a statement reaches the .wmb. Only the sample
    // table is implemented, so the word has to be honest: asking for tween or
    // eval is refused where it is written instead of quietly baking samples.
    {
        const auto parseOne = [](const std::wstring& text, wmove::Chart& out,
                                 std::wstring& err) {
            return ParseCase(L"Units:ms\nDuration:1000\nCoordUnits:px\n" + text, out, err);
        };
        const auto refusedWith = [&](const std::wstring& text, const wchar_t* code) {
            wmove::Chart bad;
            std::wstring why;
            return !parseOne(text, bad, why) && why.find(code) != std::wstring::npos;
        };

        wmove::Chart plain;
        std::wstring plainWhy;
        const bool sampleOk = parseOne(L"<compile=sample>movePosition(0, 1000, 0, 0, 500, 500)\n",
                                       plain, plainWhy) &&
                              !plain.clocks.empty() && plain.clocks[0].moves.size() == 1;
        wmove::Chart autoChart;
        std::wstring autoWhy;
        const bool autoOk = parseOne(L"<compile=auto>movePosition(0, 1000, 0, 0, 500, 500)\n",
                                     autoChart, autoWhy) &&
                            !autoChart.clocks.empty() && autoChart.clocks[0].moves.size() == 1;
        const bool tweenRefused =
            refusedWith(L"<compile=tween>movePosition(0, 1000, 0, 0, 500, 500)\n", L"WM6011");
        const bool liveRefused =
            refusedWith(L"<compile=live>movePosition(0, 1000, 0, 0, 500, 500)\n", L"WM6011");
        // The block form inherits, and inheritance stops at a statement that bakes:
        // a block saying "what runs here spans" still holds the animation those
        // events drive, so the animation bakes and nothing is refused. Written on
        // the statement's own line, it is the author asking, and refused above.
        wmove::Chart blockChart;
        std::wstring blockWhy;
        const bool blockBaked = parseOne(L"<compile=eval>{\n    movePosition(0, 1000, 0, 0, 500, 500)\n}\n",
                                         blockChart, blockWhy) &&
                                !blockChart.clocks.empty() &&
                                blockChart.clocks[0].moves.size() == 1;
        const bool unknownRefused =
            refusedWith(L"<compile=turbo>movePosition(0, 1000, 0, 0, 500, 500)\n", L"WM1007");

        if (!sampleOk || !autoOk || !tweenRefused || !liveRefused || !blockBaked ||
            !unknownRefused) {
            printf("[FAIL] compile modes: sample %d, auto %d, tween %d, live %d, block %d, "
                   "unknown %d\n",
                   sampleOk ? 1 : 0, autoOk ? 1 : 0, tweenRefused ? 1 : 0, liveRefused ? 1 : 0,
                   blockBaked ? 1 : 0, unknownRefused ? 1 : 0);
            WriteStdout(L"  plain:  " + plainWhy + L"\n  auto:   " + autoWhy + L"\n  block:  " +
                        blockWhy + L"\n");
            ++failures;
        } else {
            printf("[OK] compile modes: tween/eval on an animation statement are refused where "
                   "written, a block's word bakes the animation instead, and unknown names are "
                   "rejected\n");
        }
    }

    printf("\n%s (%d failure(s))\n", failures == 0 ? "[PASS]" : "[FAIL]", failures);
    return failures == 0 ? 0 : 1;
}
