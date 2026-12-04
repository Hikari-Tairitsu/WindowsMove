#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include <windows.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <shellapi.h>
#include <cstdio>
#include <cstring>
#include <cmath>
#include <algorithm>
#include <string>
#include <vector>

#include "chart.h"
#include "move_window.h"
#include "player.h"
#include "compiled.h"
#include "ui.h"

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dwmapi.lib")

namespace {

constexpr UINT kModifiers = MOD_CONTROL | MOD_ALT | MOD_SHIFT | MOD_NOREPEAT;
constexpr const char* kChord = "Ctrl+Alt+Shift";

struct Binding {
    int         id;
    UINT        vk;
    const char* key;
    const char* desc;
};

const Binding kBindings[] = {
    { app::kSnapLeft,    VK_LEFT,  "Left ", "snap window to the left half" },
    { app::kSnapRight,   VK_RIGHT, "Right", "snap window to the right half" },
    { app::kMaximize,    VK_UP,    "Up   ", "maximize / restore" },
    { app::kCenter,      VK_DOWN,  "Down ", "center on the current monitor" },
    { app::kNextMonitor, 'M',      "M    ", "send window to next monitor" },
    { app::kReload,      'R',      "R    ", "reload the chart and play it" },
    { app::kPlayToggle,  'P',      "P    ", "play / pause the chart" },
    { app::kStopAll,     'S',      "S    ", "stop playback" },
    { app::kQuit,        'Q',      "Q    ", "quit WindowsMove" },
};

void EnableDpiAwareness() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
}

bool CompositionEnabled() {
    static bool checked = false;
    static bool enabled = false;
    if (!checked) {
        BOOL value = FALSE;
        enabled = SUCCEEDED(DwmIsCompositionEnabled(&value)) && value == TRUE;
        checked = true;
    }
    return enabled;
}

// Waits for the next display refresh so that every frame lands right after a
// vblank. Without a compositor there is nothing to wait for, so fall back to a
// short sleep that still yields a smooth, time-driven motion.
void WaitForDisplay() {
    if (!CompositionEnabled()) {
        Sleep(8);
        return;
    }

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);

    LARGE_INTEGER before{};
    LARGE_INTEGER after{};
    QueryPerformanceCounter(&before);
    const HRESULT hr = DwmFlush();
    QueryPerformanceCounter(&after);

    const double waitedMs =
        static_cast<double>(after.QuadPart - before.QuadPart) * 1000.0 /
        static_cast<double>(freq.QuadPart);
    if (FAILED(hr) || waitedMs < 1.0) {
        // DwmFlush returned at once (compositor gone or no pending frame):
        // do not spin, just pace the loop.
        Sleep(8);
    }
}

// Console code pages cannot print wide strings directly, so convert first.
void PrintW(const std::wstring& text) {
    if (text.empty()) {
        return;
    }
    UINT cp = GetConsoleOutputCP();
    if (cp == 0) {
        cp = CP_ACP;
    }
    const int need = WideCharToMultiByte(cp, 0, text.c_str(), -1, nullptr, 0, nullptr, nullptr);
    if (need <= 0) {
        return;
    }
    std::vector<char> buf(static_cast<size_t>(need));
    WideCharToMultiByte(cp, 0, text.c_str(), -1, buf.data(), need, nullptr, nullptr);
    printf("%s", buf.data());
}

void PrintMonitors() {
    auto monitors = wmove::EnumMonitorsSorted();
    printf("Detected %zu monitor(s):\n", monitors.size());
    for (size_t i = 0; i < monitors.size(); ++i) {
        const auto& m = monitors[i];
        printf("  [%zu]%s %ldx%ld at (%ld,%ld)  work area %ldx%ld\n",
               i + 1,
               m.primary ? " *primary" : "",
               m.rect.right - m.rect.left,
               m.rect.bottom - m.rect.top,
               m.rect.left, m.rect.top,
               m.work.right - m.work.left,
               m.work.bottom - m.work.top);
    }
}

void RegisterAllHotkeys() {
    for (const auto& b : kBindings) {
        if (!RegisterHotKey(nullptr, b.id, kModifiers, b.vk)) {
            printf("[FAILED] %s+%s : %s\n", kChord, b.key, b.desc);
        }
    }
    for (int n = 1; n <= 9; ++n) {
        RegisterHotKey(nullptr, app::kMonitorBase + n - 1, kModifiers,
                       static_cast<UINT>('0' + n));
    }
}

void UnregisterAllHotkeys() {
    for (const auto& b : kBindings) {
        UnregisterHotKey(nullptr, b.id);
    }
    for (int n = 0; n < 9; ++n) {
        UnregisterHotKey(nullptr, app::kMonitorBase + n);
    }
}

int RunApp(HINSTANCE instance, const std::wstring& chartFile) {
    HANDLE mutex = CreateMutexW(nullptr, TRUE, L"WindowsMove.SingleInstance");
    if (mutex && GetLastError() == ERROR_ALREADY_EXISTS) {
        printf("WindowsMove is already running.\n");
        CloseHandle(mutex);
        return 0;
    }

    if (!app::Init(instance)) {
        printf("Failed to create the main window.\n");
        return 1;
    }

    HWND console = GetConsoleWindow();
    if (console) {
        ShowWindow(console, SW_HIDE);
    }

    RegisterAllHotkeys();

    if (!chartFile.empty()) {
        app::LoadChart(chartFile, true);
    }

    MSG msg{};
    bool running = true;
    while (running) {
        if (app::Playing()) {
            // Drain everything that is pending, then advance exactly one frame
            // and wait for the next display refresh.
            while (PeekMessageW(&msg, nullptr, 0, 0, PM_REMOVE)) {
                if (msg.message == WM_QUIT) {
                    running = false;
                    break;
                }
                if (msg.message == WM_HOTKEY) {
                    app::OnHotkey(static_cast<int>(msg.wParam));
                    continue;
                }
                TranslateMessage(&msg);
                DispatchMessageW(&msg);
            }
            if (!running) {
                break;
            }
            if (!app::Playing()) {
                continue;
            }
            app::FrameTick();
            WaitForDisplay();
            continue;
        }

        if (!GetMessageW(&msg, nullptr, 0, 0)) {
            break;
        }
        if (msg.message == WM_HOTKEY) {
            app::OnHotkey(static_cast<int>(msg.wParam));
            continue;
        }
        TranslateMessage(&msg);
        DispatchMessageW(&msg);
    }

    UnregisterAllHotkeys();
    app::Shutdown();

    if (mutex) {
        ReleaseMutex(mutex);
        CloseHandle(mutex);
    }
    return 0;
}

void PrintChartSummary(const wmove::Chart& chart) {
    printf("params  : %zu   moves: %zu   sizes: %zu   objects: %zu   shows: %zu   "
           "pairs: %zu   clocks: %zu   colors: %zu   shapes: %zu\n",
           chart.ParamAnimCount(), chart.MoveCount(), chart.SizeCount(), chart.ObjectCount(),
           chart.ShowCount(), chart.transforms.size(), chart.clocks.size(),
           chart.colors.size(), chart.shapes.size());
    if (!chart.groups.empty()) {
        printf("groups  :");
        for (const wmove::Group& g : chart.groups) {
            const char* mod = wmove::GroupModName(g.mod);
            const char* sep = (mod[0] != '\0') ? "," : "";
            const char* tail = (mod[0] != '\0') ? mod : "";
            printf(" %d(%zu%s%s, %.0f-%.0f ms)", g.number, chart.GroupMemberCount(g.number),
                   sep, tail, g.startMs, g.endMs);
        }
        printf("\n");
    }
    if (!chart.windows.empty()) {
        printf("windows : %zu", chart.windows.size());
        for (const wmove::ChartWindow& w : chart.windows) {
            printf("  #%d %.0fx%.0f at (%ld,%ld) layer %.2f", w.index, w.width, w.height,
                   static_cast<long>(w.x), static_cast<long>(w.y), w.layer);
            if (std::fabs(w.anchorX - 0.5) > 1e-9 || std::fabs(w.anchorY - 0.5) > 1e-9) {
                printf(" anchor (%.2f,%.2f)", w.anchorX, w.anchorY);
            }
        }
        printf("\n");
    }
    if (!chart.bindings.empty()) {
        printf("binds   :");
        for (const wmove::WindowBinding& b : chart.bindings) {
            printf("  #%d ", b.index);
            if (b.self) {
                printf("self");
            } else {
                printf("\"");
                PrintW(b.title);
                printf("\"%s", b.exact ? " exact" : "");
            }
        }
        printf("\n");
    }
    const std::vector<int> need = chart.NeededWindows();
    if (!need.empty()) {
        printf("needs   :");
        for (const int n : need) {
            printf(" %d", n);
        }
        printf("\n");
    }
    printf("duration: %.2f s\n", chart.durationMs / 1000.0);
    printf("time    : %ls   coords: %ls   loop: %s\n",
           wmove::UnitsName(chart.units), wmove::CoordUnitsName(chart.coords),
           chart.loop ? "on" : "off");
    printf("offset  : %.0f ms\n", chart.audioOffsetMs);
    printf("target  : ");
    PrintW(chart.targetTitle.empty() ? std::wstring(L"(not set)") : chart.targetTitle);
    printf("\n");
}

bool IsCompiledFile(const std::wstring& path) {
    const size_t n = path.size();
    return n > 4 && _wcsicmp(path.c_str() + n - 4, L".wmb") == 0;
}

std::wstring WithExtension(const std::wstring& path, const wchar_t* ext) {
    const size_t dot = path.find_last_of(L'.');
    const size_t slash = path.find_last_of(L"\\/");
    if (dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash)) {
        return path.substr(0, dot) + ext;
    }
    return path + ext;
}

// --compile: text score -> compiled table, the step between authoring and
// playback. The .wmb file is for the player, not for people.
int RunCompile(const std::wstring& file, const std::wstring& outPath,
               wmove::ChartSyntax syntax = wmove::ChartSyntax::Legacy) {
    wmove::Chart chart;
    std::wstring error;
    if (!wmove::LoadChartFile(file, chart, error, syntax)) {
        printf("[FAIL] ");
        PrintW(error);
        printf("\n");
        return 1;
    }

    const double step = 4.0;
    const wmove::CompiledChart compiled = wmove::CompileChart(chart, step);

    const std::wstring out = outPath.empty() ? WithExtension(file, L".wmb") : outPath;
    if (!wmove::SaveCompiled(compiled, out, error)) {
        printf("[FAIL] ");
        PrintW(error);
        printf("\n");
        return 1;
    }

    size_t rows = 0;
    for (const auto& row : compiled.samples) {
        rows += row.size();
    }
    auto fileSize = [](const std::wstring& path) -> double {
        WIN32_FILE_ATTRIBUTE_DATA fa{};
        if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) {
            return 0.0;
        }
        return static_cast<double>(fa.nFileSizeLow) / 1024.0;
    };
    printf("[OK] compiled ");
    PrintW(file);
    printf(" -> ");
    PrintW(out);
    printf("\n");
    printf("windows : %zu   rows: %zu x %.0f ms   window samples: %zu\n",
           compiled.windows.size(), rows, step, compiled.windows.size() + rows);
    printf("duration: %.2f s   loop: %s\n", compiled.durationMs / 1000.0,
           compiled.loop ? "on" : "off");
    const double textKb = fileSize(file);
    const double wmbKb = fileSize(out);
    printf("file    : %.1f KB compiled from %.1f KB of text (%zu rows x %.0f ms)\n", wmbKb,
           textKb, rows, step);
    return 0;
}

int RunCheckCompiled(const std::wstring& file) {
    wmove::CompiledChart c;
    std::wstring error;
    if (!wmove::LoadCompiled(file, c, error)) {
        printf("[FAIL] ");
        PrintW(error);
        printf("\n");
        return 1;
    }
    printf("[OK] compiled ");
    PrintW(file);
    printf("\n");
    printf("duration: %.2f s   step: %.2f ms   loop: %s   windows: %zu\n", c.durationMs / 1000.0,
           c.stepMs, c.loop ? "on" : "off", c.windows.size());
    printf("segments: moves %d   sizes %d   clocks %d   params %d   objects %d   shows %d   "
           "colors %zu   shapes %zu\n",
           c.moves, c.sizes, c.clocks, c.params, c.objects, c.shows, c.colors.size(),
           c.shapes.size());
    for (const wmove::CompiledWindow& w : c.windows) {
        printf("  #%d layer %.2f", w.index, w.layer);
        if (w.hasRect) {
            printf("  %ldx%ld at (%ld,%ld)", static_cast<long>(w.rect.right - w.rect.left),
                   static_cast<long>(w.rect.bottom - w.rect.top),
                   static_cast<long>(w.rect.left), static_cast<long>(w.rect.top));
        }
        if (!w.bindingTitle.empty()) {
            printf("  -> \"");
            PrintW(w.bindingTitle);
            printf("\"%s", w.bindingExact ? " exact" : "");
        }
        const int slot = c.SlotOf(w.index);
        if (slot >= 0) {
            printf("   rows %zu", c.samples[static_cast<size_t>(slot)].size());
        }
        printf("\n");
    }
    return 0;
}

// --diff: compile in memory and compare the table against direct sampling, so
// the compile step can be verified without watching windows move.
int RunDiff(const std::wstring& file,
            wmove::ChartSyntax syntax = wmove::ChartSyntax::Legacy) {
    wmove::Chart chart;
    std::wstring error;
    if (!wmove::LoadChartFile(file, chart, error, syntax)) {
        printf("[FAIL] ");
        PrintW(error);
        printf("\n");
        return 1;
    }
    const double step = 4.0;
    const wmove::CompiledChart compiled = wmove::CompileChart(chart, step);

    double worstPos = 0.0;
    double worstSize = 0.0;
    double worstObj = 0.0;
    double worstAt = 0.0;
    double worstObjAt = 0.0;
    int worstIndex = -1;
    size_t checked = 0;
    for (double t = 0.0; t <= chart.durationMs; t += step) {
        for (int idx : chart.NeededWindows()) {
            wmove::ChartSample direct = wmove::SampleChart(chart, t, idx);
            wmove::ChartSample table = wmove::SampleCompiled(compiled, t, idx);
            ++checked;
            if (direct.hasPosition || direct.hasX || direct.hasY) {
                double cx = direct.hasPosition ? direct.center.x : (direct.hasX ? direct.x : 0.0);
                double cy = direct.hasPosition ? direct.center.y : (direct.hasY ? direct.y : 0.0);
                double tx = table.hasPosition ? table.center.x : (table.hasX ? table.x : 0.0);
                double ty = table.hasPosition ? table.center.y : (table.hasY ? table.y : 0.0);
                const double d = std::fmax(std::fabs(cx - tx), std::fabs(cy - ty));
                if (d > worstPos) {
                    worstPos = d;
                    worstAt = t;
                    worstIndex = idx;
                }
            }
            if (direct.hasSize && table.hasSize) {
                const double d = std::fmax(std::fabs(double(direct.size.cx - table.size.cx)),
                                          std::fabs(double(direct.size.cy - table.size.cy)));
                worstSize = std::fmax(worstSize, d);
            }
            if (chart.ObjectCount() > 0) {
                const std::vector<wmove::DrawnObject> a = wmove::ObjectsForWindow(chart, t, idx);
                const std::vector<wmove::DrawnObject> b = wmove::ObjectsForWindow(compiled, t, idx);
                double d = (a.size() == b.size()) ? 0.0 : 1000000.0;
                for (size_t k = 0; k < a.size() && k < b.size(); ++k) {
                    if (a[k].index != b[k].index || a[k].text != b[k].text) {
                        d = 1000000.0;
                        break;
                    }
                    d = std::fmax(d, std::fabs(a[k].x - b[k].x));
                    d = std::fmax(d, std::fabs(a[k].y - b[k].y));
                    d = std::fmax(d, std::fabs(a[k].width - b[k].width));
                    d = std::fmax(d, std::fabs(a[k].height - b[k].height));
                    if (a[k].shapeKind != b[k].shapeKind || a[k].degree != b[k].degree ||
                        a[k].shapeRadius != b[k].shapeRadius ||
                        a[k].shapeRadiusPercent != b[k].shapeRadiusPercent ||
                        a[k].shapeRadiusSet != b[k].shapeRadiusSet ||
                        a[k].hasShapeWidth != b[k].hasShapeWidth ||
                        a[k].hasShapeHeight != b[k].hasShapeHeight ||
                        a[k].shapeWidthPercent != b[k].shapeWidthPercent ||
                        a[k].shapeHeightPercent != b[k].shapeHeightPercent ||
                        std::fabs(a[k].shapeWidth - b[k].shapeWidth) > 1e-9 ||
                        std::fabs(a[k].shapeHeight - b[k].shapeHeight) > 1e-9 ||
                        a[k].colorR != b[k].colorR || a[k].colorG != b[k].colorG ||
                        a[k].colorB != b[k].colorB || std::fabs(a[k].colorA - b[k].colorA) > 1e-9 ||
                        a[k].textR != b[k].textR || a[k].textG != b[k].textG ||
                        a[k].textB != b[k].textB || std::fabs(a[k].textA - b[k].textA) > 1e-9) {
                        d = 1000000.0;
                        break;
                    }
                }
                if (d > worstObj) {
                    worstObj = d;
                    worstObjAt = t;
                }
            }
        }
    }
    printf("[OK] diff ");
    PrintW(file);
    printf("\n");
    printf("checked : %zu samples over %zu windows at %.0f ms\n", checked,
           chart.NeededWindows().size(), step);
    printf("position: max deviation %.2f px", worstPos);
    if (worstIndex >= 0) {
        printf(" (window %d at %.0f ms)", worstIndex, worstAt);
    }
    printf("\nsize    : max deviation %.2f px\n", worstSize);
    if (chart.ObjectCount() > 0) {
        printf("objects : max deviation %.4f (declaration units, at %.0f ms)\n", worstObj,
               worstObjAt);
    }
    return (worstPos <= 1.0 && worstSize <= 1.0 && worstObj <= 1e-3) ? 0 : 2;
}

int RunCheck(const std::wstring& file,
             wmove::ChartSyntax syntax = wmove::ChartSyntax::Legacy) {
    if (IsCompiledFile(file)) {
        return RunCheckCompiled(file);
    }
    wmove::Chart chart;
    std::wstring error;
    if (!wmove::LoadChartFile(file, chart, error, syntax)) {
        printf("[FAIL] ");
        PrintW(error);
        printf("\n");
        return 1;
    }

    printf("[OK] parsed ");
    PrintW(file);
    printf("\n");
    PrintChartSummary(chart);

    for (size_t ci = 0; ci < chart.clocks.size(); ++ci) {
        const wmove::Clock& c = chart.clocks[ci];
        if (c.number == 0) {
            printf("\n  clock=0 (master, %.0f ms)\n", c.endMs);
        } else {
            printf("\n  clock=%d (%.0f - %.0f ms, bpm %.0f)", c.number, c.startMs, c.endMs,
                   c.bpm);
            if (c.priority != 0.0) {
                printf("  priority %.3g", c.priority);
            }
            for (const wmove::ParamSegment& p : c.params) {
                printf("\n    bpm ramp %.0f - %.0f ms: %.0f -> %.0f", p.startMs, p.endMs,
                       p.from, p.to);
            }
            printf("\n");
        }

        for (size_t i = 0; i < c.moves.size(); ++i) {
            const wmove::MoveSegment& m = c.moves[i];
            printf("  movePosition  #%zu  %7.1f - %7.1f ms  %zu pts  (%ld,%ld)", i, m.startMs,
                   m.endMs, m.points.size(), static_cast<long>(m.points.front().x),
                   static_cast<long>(m.points.front().y));
            if (m.points.size() > 2) {
                printf("  ..  (%ld,%ld)", static_cast<long>(m.points.back().x),
                       static_cast<long>(m.points.back().y));
            }
            if (m.group != 0) {
                printf("  group=%d", m.group);
            }
            if (!m.windows.empty()) {
                printf("  win=");
                for (size_t k = 0; k < m.windows.size(); ++k) {
                    printf("%s%d", (k == 0) ? "" : ",", m.windows[k]);
                }
            }
            if (m.reference >= 0) {
                if (m.reference == wmove::kScreenRef) {
                    printf("  ref=screen");
                } else {
                    printf("  ref=%d", m.reference);
                }
            }
            printf("\n");
        }

        for (size_t i = 0; i < c.sizes.size(); ++i) {
            const wmove::SizeSegment& s = c.sizes[i];
            printf("  controlSize   #%zu  %7.1f - %7.1f ms  %ldx%ld -> %ldx%ld", i, s.startMs,
                   s.endMs, static_cast<long>(s.from.cx), static_cast<long>(s.from.cy),
                   static_cast<long>(s.to.cx), static_cast<long>(s.to.cy));
            if (s.group != 0) {
                printf("  group=%d", s.group);
            }
            if (!s.windows.empty()) {
                printf("  win=");
                for (size_t k = 0; k < s.windows.size(); ++k) {
                    printf("%s%d", (k == 0) ? "" : ",", s.windows[k]);
                }
            }
            if (s.reference >= 0) {
                if (s.reference == wmove::kScreenRef) {
                    printf("  ref=screen");
                } else {
                    printf("  ref=%d", s.reference);
                }
            }
            printf("\n");
        }

        for (size_t i = 0; i < c.winParams.size(); ++i) {
            const wmove::WindowParamSegment& p = c.winParams[i];
            const char* prop = "x";
            if (p.prop == wmove::WindowParamProp::Y) {
                prop = "y";
            } else if (p.prop == wmove::WindowParamProp::Width) {
                prop = "width";
            } else if (p.prop == wmove::WindowParamProp::Height) {
                prop = "height";
            }
            printf("  animateParameter #%zu  %7.1f - %7.1f ms  win=%d  %s  %.0f -> %.0f", i,
                   p.startMs, p.endMs, p.window, prop, p.from, p.to);
            if (p.group != 0) {
                printf("  group=%d", p.group);
            }
            printf("\n");
        }
    }

    printf("\n  time(ms)   centre(x,y)      w x h\n");
    const double step = chart.durationMs / 8.0;
    for (int i = 0; i <= 8; ++i) {
        const double t = step * i;
        const wmove::ChartSample s = wmove::SampleChart(chart, t);
        if (!s.hasPosition && !s.hasX && !s.hasY) {
            printf("  %8.0f   %-14s   -\n", t, "(hold)");
            continue;
        }
        char cx[24] = "  hold";
        char cy[24] = "  hold";
        if (s.hasPosition) {
            std::snprintf(cx, sizeof(cx), "%6ld", static_cast<long>(s.center.x));
            std::snprintf(cy, sizeof(cy), "%6ld", static_cast<long>(s.center.y));
        } else {
            if (s.hasX) {
                std::snprintf(cx, sizeof(cx), "%6.0f", s.x);
            }
            if (s.hasY) {
                std::snprintf(cy, sizeof(cy), "%6.0f", s.y);
            }
        }
        if (s.hasSize) {
            printf("  %8.0f   (%s,%s)   %ld x %ld\n", t, cx, cy,
                   static_cast<long>(s.size.cx), static_cast<long>(s.size.cy));
        } else {
            printf("  %8.0f   (%s,%s)   -\n", t, cx, cy);
        }
    }
    return 0;
}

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
        PrintW(error);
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
            PrintW(error);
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
            PrintW(error);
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
            PrintW(error);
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
            PrintW(error);
            printf("\n");
            ++failures;
        } else {
            const RECT vs = wmove::VirtualScreenBounds();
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
            PrintW(error);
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
            PrintW(error);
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
                PrintW(err);
                printf("\n");
            }
        }
    }

    // 7b) addClock + the <clock=N> marker: a sub clock only contributes while it
    //     exists, and statements without a marker belong to the master (clock 0).
    {
        const wchar_t* clockChart =
            L"Units:ms\n"
            L"Duration:3000\n"
            L"movePosition(0, 3000, 100, 500, 900, 500)\n"
            L"addClock(number: 2, start: 1000, duration: 1000)\n"
            L"<clock=2>\n"
            L"controlSize(0, 1000, 300, 200, 600, 400)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(clockChart, c, error)) {
            printf("[FAIL] clock chart: ");
            PrintW(error);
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
                printf("[OK] addClock + <clock=2>: size only inside 1000-2000 ms, "
                       "midpoint 450x300\n");
            }
        }
    }

    // 7c) A sub clock with its own bpm runs its own timeline faster.
    {
        const wchar_t* fastClock =
            L"Units:beat\nBPM:120\nDuration:4000\n"
            L"addClock(number: 2, start: 0, bpm: 240)\n"
            L"<clock=2>\n"
            L"movePosition(0, 4, 100, 500, 900, 500)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(fastClock, c, error)) {
            printf("[FAIL] bpm clock: ");
            PrintW(error);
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
            L"addClock(number: 1, priority: 5)\n"
            L"movePosition(0, 500, 100, 100, 300, 100)\n"
            L"<clock=1>\n"
            L"movePosition(0, 500, 500, 400, 700, 400)\n";
        wmove::Chart high;
        wmove::Chart low;
        const wchar_t* lowChart =
            L"Units:ms\nDuration:1000\n"
            L"addClock(number: 1, priority: -5)\n"
            L"movePosition(0, 500, 100, 100, 300, 100)\n"
            L"<clock=1>\n"
            L"movePosition(0, 500, 500, 400, 700, 400)\n";
        if (!wmove::ParseChartText(highChart, high, error) ||
            !wmove::ParseChartText(lowChart, low, error)) {
            printf("[FAIL] clock priority chart: ");
            PrintW(error);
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
                L"addWindow(index: 0, x: 0.1, y: 0.1, width: 0.2, height: 0.2, layer: 0)\n"
                L"addWindow(index: 1, x: 0.5, y: 0.5, width: 0.2, height: 0.2, layer: 1)\n"
                L"bindWindow(index: 0, target: \"MoveTarget\")\n"
                L"bindWindow(index: 1, target: \"Note - Pad\", match: exact)\n"
                L"controlSize(0, 2000, 0.2, 0.2, 0.4, 0.3)\n"
                L"<window=(1)>\nmovePosition(0, 2000, 0.6, 0.6, 0.8, 0.5)\n";
            wmove::Chart bc;
            std::wstring err;
            if (!wmove::ParseChartText(bindChart, bc, err)) {
                printf("[FAIL] bindWindow chart: ");
                PrintW(err);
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
                L"addWindow(index: 0, x: 0.1, y: 0.1, width: 0.1, height: 0.1, layer: 0)\n"
                L"bindWindow(index: 0, target: self)\n"
                L"movePosition(0, 1000, 0.5, 0.5, 0.6, 0.5)\n";
            wmove::Chart sc;
            std::wstring err;
            if (!wmove::ParseChartText(selfChart, sc, err)) {
                printf("[FAIL] bindWindow self: ");
                PrintW(err);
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

        // 13c) addObject — a text object hosted by a chart window.
        {
            const wchar_t* objChart =
                L"Units:ms\nDuration:2000\nCoordUnits:percent\n"
                L"addWindow(index: 0, x: 0.2, y: 0.2, width: 0.4, height: 0.3, layer: 0)\n"
                L"addObject(index: 1, window: 0, position: (0.1, 0.1), size: (0.8, 0.2), "
                L"text: \"hello, world\")\n"
                L"addObject(index: 2, window: 0, position: (0.1, 0.4), size: (0.8, 0.2), "
                L"text: \"view\", space: view)\n"
                L"bindWindow(index: 0, target: self)\n"
                L"movePosition(0, 2000, 0.5, 0.5, 0.6, 0.5)\n";
            wmove::Chart oc;
            std::wstring err;
            if (!wmove::ParseChartText(objChart, oc, err)) {
                printf("[FAIL] addObject: ");
                PrintW(err);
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
                    printf("[FAIL] addObject: parsed=%d compiled=%d\n", okObj ? 1 : 0,
                           okComp ? 1 : 0);
                    ++failures;
                } else {
                    printf("[OK] addObject: position/size/text parsed and compiled (%zu object)\n",
                           oc.objects.size());
                }
            }
        }

        // 13c2) object style: reusable colours / shapes, opacity and rotation.
        {
            const wchar_t* styleChart =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"addWindow(index: 0, x: 0.1, y: 0.1, width: 0.4, height: 0.3, layer: 0)\n"
                L"addColor(index: 0, value: \"#3366CC\")\n"
                L"addColor(index: 1, rgb: (255, 0, 0), alpha: 0.5)\n"
                L"addColor(index: 2, r: 10, g: 20, b: 30, alpha: 0.75)\n"
                L"addShape(index: 0, type: rounded, radius: 0.1)\n"
                L"addObject(index: 0, position: (0.1, 0.1), size: (0.8, 0.3), "
                L"shape: 0, color: 0, textColor: 1, transparent: 0.25, degree: 30, radius: 0.2)\n"
                L"addObject(index: 1, position: (0.1, 0.6), size: (0.8, 0.3), "
                L"shape: round, color: 1, text: \"ellipse\")\n"
                L"bindWindow(index: 0, target: self)\n"
                L"movePosition(0, 1000, 0.5, 0.5, 0.6, 0.5)\n";
            wmove::Chart style;
            std::wstring err;
            if (!wmove::ParseChartText(styleChart, style, err)) {
                printf("[FAIL] object style: ");
                PrintW(err);
                printf("\n");
                ++failures;
            } else {
                const wmove::CompiledChart cc = wmove::CompileChart(style);
                const bool tables = cc.colors.size() == 3 && cc.shapes.size() == 1 &&
                                    cc.colors[0].r == 0x33 && cc.colors[0].g == 0x66 &&
                                    cc.colors[0].b == 0xCC && cc.colors[1].a == 128 &&
                                    cc.colors[2].r == 10 && cc.colors[2].g == 20 &&
                                    cc.colors[2].b == 30 && cc.colors[2].a == 191 &&
                                    cc.shapes[0].kind == static_cast<int>(
                                                            wmove::ObjectShapeKind::Rounded);
                const bool fields = cc.objectTable.size() == 2 &&
                                    cc.objectTable[0].color == 0 &&
                                    cc.objectTable[0].textColor == 1 &&
                                    cc.objectTable[0].shapeKind == static_cast<int>(
                                                                    wmove::ObjectShapeKind::Rounded) &&
                                    cc.objectTable[0].shapeRadiusPercent &&
                                    std::fabs(cc.objectTable[0].shapeRadius - 0.2) < 1e-9 &&
                                    std::fabs(cc.objectTable[0].transparent - 0.25) < 1e-9 &&
                                    std::fabs(cc.objectTable[0].degree - 30.0) < 1e-9 &&
                                    cc.objectTable[1].shapeKind == static_cast<int>(
                                                                    wmove::ObjectShapeKind::Round);
                const wmove::DrawnObject a = wmove::ObjectsForWindow(cc, 0.0, 0)[0];
                const bool drawn = a.shapeKind == static_cast<int>(
                                                       wmove::ObjectShapeKind::Rounded) &&
                                   a.colorR == 0x33 && a.colorG == 0x66 && a.colorB == 0xCC &&
                                   std::fabs(a.colorA - 0.75) < 0.01 &&
                                   a.textR == 255 && std::fabs(a.textA - 0.375) < 0.01 &&
                                   std::fabs(a.degree - 30.0) < 1e-9;
                if (!tables || !fields || !drawn) {
                    printf("[FAIL] object style: tables=%d fields=%d drawn=%d\n", tables ? 1 : 0,
                           fields ? 1 : 0, drawn ? 1 : 0);
                    ++failures;
                } else {
                    printf("[OK] object style: color/shape tables, opacity & rotation compiled\n");
                }

                wchar_t tempDir[MAX_PATH] = L"";
                bool roundtrip = false;
                if (GetTempPathW(MAX_PATH, tempDir) > 0) {
                    std::wstring path = std::wstring(tempDir) + L"wmove-object-style-selftest.wmb";
                    std::wstring fileErr;
                    if (wmove::SaveCompiled(cc, path, fileErr)) {
                        wmove::CompiledChart loaded;
                        if (wmove::LoadCompiled(path, loaded, fileErr)) {
                            roundtrip = loaded.colors.size() == 3 && loaded.shapes.size() == 1 &&
                                        loaded.colors[2].r == 10 && loaded.colors[2].a == 191 &&
                                        loaded.objectTable.size() == 2 &&
                                        loaded.objectTable[0].color == 0 &&
                                        loaded.objectTable[0].textColor == 1 &&
                                        std::fabs(loaded.objectTable[0].shapeRadius - 0.2) < 1e-9 &&
                                        std::fabs(loaded.objectTable[0].degree - 30.0) < 1e-9 &&
                                        std::fabs(loaded.objectTable[0].transparent - 0.25) < 1e-9;
                        }
                    }
                    DeleteFileW(path.c_str());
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
                L"addWindow(index: 0, x: 0.1, y: 0.1, width: 0.4, height: 0.3, layer: 0)\n"
                L"addObject(index: 0, position: (0.1, 0.1), size: (0.8, 0.3), "
                L"shape: rectangle, radius: 0.1, text: \"x\")\n"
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
                L"addWindow(index: 0, x: 0.1, y: 0.1, width: 0.4, height: 0.3, layer: 0)\n"
                L"addColor(index: 0, r: 10)\n"
                L"bindWindow(index: 0, target: self)\n"
                L"movePosition(0, 1000, 0.5, 0.5, 0.6, 0.5)\n";
            const bool colorRejected =
                !wmove::ParseChartText(badColor, bad, badErr) &&
                badErr.find(L"r、g、b") != std::wstring::npos;
            if (!colorRejected) {
                printf("[FAIL] object style: incomplete addColor components were accepted\n");
                ++failures;
            } else {
                printf("[OK] object style: addColor requires r/g/b together\n");
            }
        }

        // 13c3) animateParameter dot paths: window[0].x, object.scale,
        // object.shape.radius / width, plus per-sample style baking.
        {
            const wchar_t* pathChart =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"addWindow(index: 0, x: 0.1, y: 0.1, width: 0.4, height: 0.3, layer: 0)\n"
                L"bindWindow(index: 0, target: self)\n"
                L"addColor(index: 0, value: \"#3366CC\")\n"
                L"addShape(index: 0, type: round)\n"
                L"addShape(index: 1, type: rectangle)\n"
                L"addObject(index: 0, window: 0, space: view, position: (0.1pt, 0.1pt), "
                L"size: (0.2pt, 0.4pt), shape: 0, radius: 0.05pt, color: 0, text: \"a\")\n"
                L"addObject(index: 1, window: 0, space: view, position: (0.5pt, 0.1pt), "
                L"size: (0.3pt, 0.3pt), shape: 1, color: 0, text: \"b\", "
                L"shapeWidth: 0.3pt, shapeHeight: 0.2pt)\n"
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
                PrintW(err);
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
                wchar_t tempDir[MAX_PATH] = L"";
                if (bakeOk && GetTempPathW(MAX_PATH, tempDir) > 0) {
                    std::wstring file = std::wstring(tempDir) + L"wmove-path-selftest.wmb";
                    std::wstring fileErr;
                    wmove::CompiledChart loaded;
                    bakeOk = wmove::SaveCompiled(cc, file, fileErr) &&
                             wmove::LoadCompiled(file, loaded, fileErr) &&
                             loaded.objectTable.size() == 2 &&
                             loaded.objectTable[0].samples.size() > 1 &&
                             loaded.objectTable[0].samples[0].hasStyle &&
                             std::fabs(loaded.objectTable[0].samples[0].degree) < 1e-9 &&
                             loaded.objectTable[1].hasShapeWidth;
                    DeleteFileW(file.c_str());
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
                L"addWindow(index: 0, x: 0.1, y: 0.1, width: 0.3, height: 0.2, layer: 0)\n"
                L"addWindow(index: 1, x: 0.5, y: 0.1, width: 0.3, height: 0.2, layer: 0)\n"
                L"addObject(index: 1, position: (0.1, 0.1), size: (0.8, 0.2), text: \"hi\")\n"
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
                PrintW(err);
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
                const RECT vs = wmove::VirtualScreenBounds();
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

        // 13d2) grouped syntax: six parameter groups, colour resource, template
        // + override, layer, anchor/center, border, font. Legacy stays untouched.
        {
            const wchar_t* groupedChart =
                L"Syntax: grouped\n"
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"addWindow(index: 0, x: 0.1, y: 0.1, width: 0.4, height: 0.3, layer: 0)\n"
                L"bindWindow(index: 0, target: self)\n"
                L"addColor(index: 0, type: pure, rgb: \"#3366CC\", transparent: 0)\n"
                L"addColor(index: 1, colorTemplate: sunset)\n"
                L"addColor(index: 2, type: gradient, gradientType: linear, direction: 90, "
                L"colorGroup((0.0, \"#000000\", 0), (1.0, \"#FFFFFF\", 1)))\n"
                L"addObject(index: 0, template: rect, x: 0.05, y: 0.05, width: 0.3, "
                L"height: 0.2, color: 0)\n"
                L"addObject(index: 1, size: (width: 0.2, height: 0.2), "
                L"position: (x: 0.5, y: 0.5, layer: -5, anchor: (0.5, 0.5), "
                L"center: (0.25, 0.25)), "
                L"fill: (type: color, color: 2), "
                L"border: (type: line, lineType: dashed, color: 0, thick: 2px), "
                L"text: (content: \"六组\", align: left, margin: (0.01, 0.02), color: 0, "
                L"font: (family: \"Segoe UI\", size: 0.1pt, weight: bold, italic: true)), "
                L"shape: (type: rounded, radius: 0.1), space: view, window: 0)\n"
                L"addObject(index: 2, template: round, x: 0.8, y: 0.3, width: 0.1, "
                L"height: 0.1, color: 1, "
                L"override: (position: (x: 0.7, y: 0.3), size: (width: 0.12, "
                L"height: 0.12)))\n";
            wmove::Chart gc;
            std::wstring err;
            if (!wmove::ParseChartText(groupedChart, gc, err,
                                       wmove::ChartSyntax::Grouped)) {
                printf("[FAIL] grouped syntax: ");
                PrintW(err);
                printf("\n");
                ++failures;
            } else {
                int stage = 0;
                bool ok = gc.syntax == wmove::ChartSyntax::Grouped &&
                          gc.objects.size() == 3 && gc.colors.size() == 3;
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
                    printf("[FAIL] grouped syntax: stage %d (drawn=%zu x=%.4f layer=%.2f "
                           "center=%.2f fill=%d line=%d)\n",
                           stage, drawn.size(), drawn.empty() ? -1.0 : drawn[0].x,
                           drawn.empty() ? 0.0 : drawn[0].layer,
                           drawn.empty() ? 0.0 : drawn[0].centerX,
                           drawn.empty() ? -9 : drawn[0].fillKind,
                           drawn.empty() ? -9 : drawn[0].borderLine);
                    ++failures;
                } else {
                    printf("[OK] grouped syntax: six groups, colour gradient, template + override, "
                           "layer/anchor sampled\n");
                }
            }
        }

        // 13e) transform(…) { A } { B }: two trajectories in different systems,
        // blended around offset with an overlay zone.
        {
            const wchar_t* pairChart =
                L"Units:ms\nDuration:4000\nCoordUnits:px\n"
                L"addWindow(index: 0, x: 100, y: 100, width: 200, height: 100, layer: 0)\n"
                L"addWindow(index: 1, x: 900, y: 400, width: 200, height: 100, layer: 1)\n"
                L"tangent(group: 2, mod: transform)\n"
                L"transform(overlay: 0.4, offset: 0.5, group: 2)\n"
                L"{\n"
                L"    movePosition(0, 4000, 300, 300, 900, 300) <transform:(screen, screen)>\n"
                L"}\n"
                L"{\n"
                L"    movePosition(0, 4000, -100, 0, 0, 0) <transform:((window,1), (window,1))>\n"
                L"}\n";
            wmove::Chart pc;
            std::wstring err;
            if (!wmove::ParseChartText(pairChart, pc, err)) {
                printf("[FAIL] transform blocks: ");
                PrintW(err);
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
            const wchar_t* pairChart =
                L"Units:ms\nDuration:4000\nCoordUnits:px\n"
                L"addWindow(index: 0, x: 100, y: 100, width: 200, height: 100, layer: 0)\n"
                L"addWindow(index: 1, x: 900, y: 400, width: 200, height: 100, layer: 1)\n"
                L"tangent(group: 2, mod: transform)\n"
                L"<window=(0), transform=(screen, window(1)), overlay=0.4, offset=0.5, group=2>{\n"
                L"    movePosition(0, 4000, 300, 300, 900, 300)\n"
                L"}~>{\n"
                L"    movePosition(0, 4000, -100, 0, 0, 0)\n"
                L"}\n";
            wmove::Chart pc;
            std::wstring err;
            if (!wmove::ParseChartText(pairChart, pc, err)) {
                printf("[FAIL] transform blocks (new syntax): ");
                PrintW(err);
                printf("\n");
                ++failures;
            } else if (pc.transforms.size() != 1 || pc.transforms[0].group != 2 ||
                       pc.transforms[0].coordA.kind != wmove::CoordKind::Screen ||
                       pc.transforms[0].coordB.kind != wmove::CoordKind::Window ||
                       pc.transforms[0].coordB.index != 1) {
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

        // 13g) inline units: chart-wide beat/percent with local ms/s/px/pt.
        {
            const wchar_t* unitChart =
                L"Units:beat\nBPM:120\nCoordUnits:percent\nDuration:2s\nAudioOffset:500\n"
                L"addWindow(index: 0, x: 100px, y: 0.1, width: 640px, height: 0.2, layer: 0)\n"
                L"addObject(index: 0, window: 0, space: view, position: (32px, 0.1pt), "
                L"size: (480px, 0.12pt), text: \"u\")\n"
                L"movePosition(0ms, 500ms, 0.1, 0.2, 100px, 300px)=[group:1, 0ms, 2s]\n"
                L"controlSize(1s, 2s, 0.2pt, 0.3pt, 480px, 240px)=[group:2]\n"
                L"animateParameter(0s, 1s, object: obj(0), parameter: x, value: (32px, 96px))\n"
                L"showObject(0s, 1.5s, object: 0, window: 0)\n";
            wmove::Chart uc;
            std::wstring err;
            if (!wmove::ParseChartText(unitChart, uc, err)) {
                printf("[FAIL] units: ");
                PrintW(err);
                printf("\n");
                ++failures;
            } else {
                const RECT vs = wmove::VirtualScreenBounds();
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
                L"addWindow(index: 0, x: 0.1pt, y: 50px, width: 0.2pt, height: 100px, layer: 0)\n"
                L"movePosition(0, 1bt, 10px, 20px, 100px, 120px)\n";
            wmove::Chart mc;
            std::wstring err;
            if (!wmove::ParseChartText(mixChart, mc, err)) {
                printf("[FAIL] units (ms/base): ");
                PrintW(err);
                printf("\n");
                ++failures;
            } else {
                const RECT vs = wmove::VirtualScreenBounds();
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
        // stage window; a legacy window argument still limits the default view.
        {
            const wchar_t* freeChart =
                L"Units:ms\nDuration:1000\n"
                L"addWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, layer: 0)\n"
                L"addWindow(index: 1, x: 500px, y: 100px, width: 200px, height: 100px, layer: 0)\n"
                L"addObject(index: 0, position: (50px, 50px), size: (100px, 50px), text: \"x\")\n";
            wmove::Chart fc;
            std::wstring err;
            if (!wmove::ParseChartText(freeChart, fc, err)) {
                printf("[FAIL] object without window: ");
                PrintW(err);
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
                L"addWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, layer: 0)\n";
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
                PrintW(ea.empty() ? eb : ea);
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
                L"addWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, layer: 0)\n"
                L"movePosition(0, 1000, 0, 0, 100px, 0)<transform=(window(-1), screen)>\n";
            const wchar_t* t2 =
                L"Units:ms\nDuration:1000\n"
                L"addWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, layer: 0)\n"
                L"movePosition(0, 1000, 0, 0, 100px, 0)<transform=(screen, screen)>\n";
            wmove::Chart c1;
            wmove::Chart c2;
            std::wstring e1;
            std::wstring e2;
            if (!wmove::ParseChartText(t1, c1, e1) || !wmove::ParseChartText(t2, c2, e2)) {
                printf("[FAIL] window(-1) transform parse: ");
                PrintW(e1.empty() ? e2 : e1);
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
                L"addWindow(index: 1, x: 400px, y: 100px, width: 200px, height: 100px, layer: 0)\n"
                L"<window=(1), reference=0>\n"
                L"movePosition(0, 1000, 0, 0, 0, 0)\n";
            const wchar_t* anchored =
                L"Units:ms\nDuration:1000\n"
                L"addWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, "
                L"layer: 0, anchor: top-left)\n";
            const wchar_t* centred =
                L"Units:ms\nDuration:1000\n"
                L"addWindow(index: 0, x: 100px, y: 100px, width: 200px, height: 100px, layer: 0)\n";
            wmove::Chart ca;
            wmove::Chart cc;
            std::wstring ea;
            std::wstring ec;
            if (!wmove::ParseChartText(std::wstring(anchored) + tail, ca, ea) ||
                !wmove::ParseChartText(std::wstring(centred) + tail, cc, ec)) {
                printf("[FAIL] window anchor parse: ");
                PrintW(ea.empty() ? ec : ea);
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
                PrintW(err);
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
              L"addClock(number: 2, start: 0)\n"
              L"adjustClock(500, 1000, number: 2, start: (100, 200))\n",
              L"不该随时间变", "changing a clock's identity" },
            { L"Units:ms\nDuration:1000\naddClock(number: 2, priority: high)\n",
              L"priority 要是", "addClock bad priority" },
            { L"Units:ms\nDuration:2000\nmovePosition(0, 2000, 100, 500, 900, 500)\n"
              L"addClock(number: 2, start: 500)\n"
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
                PrintW(err);
                printf("\n");
                ++failures;
            } else {
                printf("[OK] rejected: %s\n", b.what);
            }
        }

        const wchar_t* clipped =
            L"Units:ms\nDuration:2000\nmovePosition(0, 2000, 100, 500, 900, 500)\n"
            L"addClock(number: 2, start: 100, duration: 500)\n"
            L"<clock=2>\n"
            L"movePosition(0, 1000, 100, 200, 500, 200)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(clipped, c, error)) {
            printf("[FAIL] clipped chart rejected: ");
            PrintW(error);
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
            L"addClock(number: 1)\n"
            L"<clock=1>{\n"
            L"movePosition(0, 800, 500, 500, 800, 500)\n"
            L"}=[group:2]\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(groupChart, c, error)) {
            printf("[FAIL] group chart: ");
            PrintW(error);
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
            { L"Units:ms\nDuration:1000\naddClock(number: 1)=[group:1]\n"
              L"movePosition(0, 1000, 100, 500, 500, 500)\n",
              L"只能加在", "tag on addClock" },
            { L"Units:ms\nDuration:1000\n<clock=1>{=[group:1]\n}\n"
              L"addClock(number: 1)\n",
              L"组标记要写在块的", "tag on the opening brace" },
        };
        for (const Bad& b : bad) {
            wmove::Chart bc;
            std::wstring err;
            if (wmove::ParseChartText(b.text, bc, err)) {
                printf("[FAIL] accepted: %s\n", b.what);
                ++failures;
            } else if (err.find(b.needle) == std::wstring::npos) {
                printf("[FAIL] wrong error for %s: ", b.what);
                PrintW(err);
                printf("\n");
                ++failures;
            } else {
                printf("[OK] rejected: %s\n", b.what);
            }
        }
    }


    // 7f) tangent(group: N, mod: sine) eases the whole group. Sine at u=0.25 is
    //     0.5 - 0.5*cos(45 deg) = 0.1464, so a 100->500 line lands on 159, not 200.
    {
        const wchar_t* sineChart =
            L"Units:ms\nDuration:2000\n"
            L"movePosition(0, 1000, 100, 500, 500, 500)=[group:1]\n"
            L"movePosition(1000, 2000, 100, 700, 500, 700)\n"
            L"tangent(group: 1, mod: sine)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(sineChart, c, error)) {
            printf("[FAIL] sine chart: ");
            PrintW(error);
            printf("\n");
            ++failures;
        } else if (c.groups.empty() || c.groups[0].mod != wmove::GroupMod::SineInOut ||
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

        // More curves on the same 100 -> 500 line, sampled at 250 ms (u = 0.25):
        //   cubic-out   = 1-0.75^3 = 0.578 -> x=331
        //   back-in     = 2.70*0.0156-1.70*0.0625 = -0.064 -> x=74 (before the start)
        //   elastic-out = 2^-2.5 * sin(-30deg) + 1 = 0.912 -> x=465
        //   bounce-out  = 7.5625*0.25^2 = 0.473 -> x=289
        const struct { const wchar_t* mod; long wantX; const char* what; } curves[] = {
            { L"cubic-out",   331, "cubic-out" },
            { L"back-in",      74, "back-in overshoots backwards" },
            { L"elastic-out", 465, "elastic-out" },
            { L"bounce-out",  289, "bounce-out" },
        };
        for (const auto& cur : curves) {
            std::wstring text =
                L"Units:ms\nDuration:1000\n"
                L"movePosition(0, 1000, 100, 500, 500, 500)=[group:1]\n"
                L"tangent(group: 1, mod: " +
                std::wstring(cur.mod) + L")\n";
            wmove::Chart cc;
            std::wstring err;
            if (!wmove::ParseChartText(text, cc, err)) {
                printf("[FAIL] %s: ", cur.what);
                PrintW(err);
                printf("\n");
                ++failures;
                continue;
            }
            const wmove::ChartSample s = wmove::SampleChart(cc, 250.0);
            if (s.center.x != cur.wantX) {
                printf("[FAIL] %s at 250 ms gave x=%ld (want %ld)\n", cur.what,
                       static_cast<long>(s.center.x), cur.wantX);
                ++failures;
            } else {
                printf("[OK] easing %s: 250 ms -> x=%ld\n", cur.what, cur.wantX);
            }
        }

        // 7g) A group can declare its own span: =[group:1, 0, 2000]. Easing is
        //     applied once over that span, so a 1000 ms move and a 1600 ms resize
        //     still move together, and both hold their endpoint when the group
        //     runs on past them.
        {
            const wchar_t* spanChart =
                L"Units:ms\nDuration:2000\n"
                L"movePosition(0, 1000, 100, 500, 500, 500)=[group:1, 0, 2000]\n"
                L"controlSize(0, 1600, 400, 300, 500, 350)=[group:1, 0, 2000]\n"
                L"tangent(group: 1, mod: sine)\n";
            wmove::Chart rangeChart;
            wmove::ChartSample s0{}, s500{}, s2000{};
            if (!wmove::ParseChartText(spanChart, rangeChart, error)) {
                printf("[FAIL] group range chart: ");
                PrintW(error);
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
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"controlState(0, 400, position: (0.1, 0.1, 0.5, 0.5), "
                L"size: (0.2, 0.2, 0.4, 0.3))=[group:1, 0, 400]\n"
                L"tangent(group: 1, mod: sine)\n";
            wmove::Chart sc;
            if (!wmove::ParseChartText(stateChart, sc, error)) {
                printf("[FAIL] controlState chart: ");
                PrintW(error);
                printf("\n");
                ++failures;
            } else if (sc.MoveCount() != 1 || sc.SizeCount() != 1 ||
                       sc.groups.size() != 1 || sc.groups[0].mod != wmove::GroupMod::SineInOut) {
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

        // 9) addWindow: declaration with index, initial geometry and layer.
        {
            const wchar_t* winChart =
                L"Units:ms\nDuration:1000\nCoordUnits:percent\n"
                L"addWindow(index: 2, x: 0.10, y: 0.20, width: 0.25, height: 0.10, layer: 2.5)\n"
                L"addWindow(index: 5, x: 0.60, y: 0.50, width: 0.20, height: 0.20, layer: 2.5)\n"
                L"movePosition(0, 1000, 0.1, 0.2, 0.6, 0.5)\n";
            wmove::Chart wc;
            if (!wmove::ParseChartText(winChart, wc, error)) {
                printf("[FAIL] addWindow chart: ");
                PrintW(error);
                printf("\n");
                ++failures;
            } else if (wc.WindowCount() != 2 || wc.FindWindow(2) == nullptr ||
                       wc.FindWindow(5) == nullptr) {
                fail("addWindow should register two windows");
            } else if (wc.FindWindow(2)->x != 192 || wc.FindWindow(2)->y != 216 ||
                       wc.FindWindow(2)->width != 480.0 || wc.FindWindow(2)->height != 108.0 ||
                       wc.FindWindow(2)->layer != 2.5) {
                fail("addWindow should store the converted initial geometry and layer");
            } else {
                printf("[OK] addWindow: index 2 at (192,216) 480x108 layer 2.5, index 5 registered\n");
            }
        }

        // 10) <clock=N, window=(A,B)> scopes the next statement / block.
        {
            const wchar_t* scopeChart =
                L"Units:ms\nDuration:1000\n"
                L"addWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 0)\n"
                L"addWindow(index: 2, x: 0, y: 0, width: 100, height: 100, layer: 0)\n"
                L"<clock=0, window=(1, 2)>\n"
                L"movePosition(0, 500, 100, 100, 200, 100)\n"
                L"<window=(2)>{\n"
                L"movePosition(500, 1000, 100, 100, 300, 100)\n"
                L"controlSize(500, 1000, 100, 100, 200, 200)\n"
                L"}\n";
            wmove::Chart tc;
            if (!wmove::ParseChartText(scopeChart, tc, error)) {
                printf("[FAIL] window scope chart: ");
                PrintW(error);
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
                L"addWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 0)\n"
                L"addWindow(index: 2, x: 0, y: 0, width: 100, height: 100, layer: 0)\n"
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
                PrintW(error);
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
                L"addWindow(index: 0, x: 0.2, y: 0.2, width: 0.2, height: 0.2, layer: 0)\n"
                L"addWindow(index: 2, x: 0.5, y: 0.5, width: 0.2, height: 0.2, layer: 1)\n"
                L"animateParameter(0, 500, object: window(0), parameter: x, value: (0.2, 0.8))\n"
                L"animateParameter(500, 1000, window: (2), width: (0.2, 0.6))\n"
                L"addClock(number: 2, bpm: 120)\n"
                L"animateParameter(0, 1000, object: clock(2), parameter: bpm, value: (120, 360))\n";
            wmove::Chart ac;
            if (!wmove::ParseChartText(animChart, ac, error)) {
                printf("[FAIL] animateParameter chart: ");
                PrintW(error);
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
                                     ac.FindWindow(0) != nullptr;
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

        struct AnimBad { const wchar_t* text; const wchar_t* needle; const char* what; };
        const AnimBad animBad[] = {
            { L"Units:ms\nDuration:1000\nanimateParameter(0, 500, x: (0.2))\n",
              L"两个数", "animateParameter arity" },
            { L"Units:ms\nDuration:1000\nanimateParameter(0, 500, window: (9), x: (0, 1))\n",
              L"还没有用 addWindow 声明", "animateParameter undeclared window" },
            { L"Units:ms\nDuration:1000\nanimateParameter(0, 500, x: (0, 1))\n",
              L"0 号窗口（主窗口）", "animateParameter undeclared main window" },
            { L"Units:ms\nDuration:1000\naddClock(number: 2)\n"
              L"animateParameter(0, 500, object: clock(0), parameter: bpm, value: (120, 240))\n",
              L"主计时器", "animateParameter master bpm" },
            { L"Units:ms\nDuration:1000\naddWindow(index: 2, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 1)\nanimateParameter(0, 500, window: (2), clock: 2, x: (0, 1))\n",
              L"只能二选一", "animateParameter both targets" },
            { L"Units:ms\nDuration:1000\naddWindow(index: 0, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 0)\nanimateParameter(0, 500, object: window(0), parameter: bpm, "
              L"value: (120, 240))\n",
              L"指向窗口时不支持 bpm", "animateParameter bpm on window" },
            { L"Units:ms\nDuration:1000\naddWindow(index: 0, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 0)\naddObject(index: 0, x: 0, y: 0, width: 10, height: 10, text: \"x\")\n"
              L"animateParameter(0, 500, object: object[0], parameter: wobble, "
              L"value: (0, 90))\n",
              L"不认识", "animateParameter unknown parameter" },
            { L"Units:ms\nDuration:1000\naddWindow(index: 0, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 0)\nanimateParameter(0, 500, object: window(0), window: (0), "
              L"parameter: x, value: (0, 1))\n",
              L"只能写一种", "animateParameter object plus window" },
            { L"Units:ms\nDuration:1000\naddClock(number: 2)\nanimateParameter(0, 500, "
              L"object: clock(2), parameter: bpm)\n",
              L"要给初末值", "animateParameter clock without values" },
            { L"Units:ms\nDuration:1000\naddWindow(index: 0, x: 0, y: 0, width: 10, height: 10, "
              L"layer: 0)\nanimateParameter(0, 500, object: window(0), parameter: x, "
              L"value: (0, 1))\nanimateParameter(200, 700, object: window(0), parameter: x, "
              L"value: (1, 2))\n",
              L"时段重叠了", "animateParameter overlap" },
            { L"Units:ms\nDuration:1000\nanimateParameter(0, 500, rotation: (0, 90))\n",
              L"不支持参数", "animateParameter unknown key" },
        };
        for (const AnimBad& b : animBad) {
            wmove::Chart bc;
            std::wstring err;
            if (wmove::ParseChartText(b.text, bc, err)) {
                printf("[FAIL] accepted: %s\n", b.what);
                ++failures;
            } else if (err.find(b.needle) == std::wstring::npos) {
                printf("[FAIL] wrong error for %s: ", b.what);
                PrintW(err);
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
            { L"Units:ms\nDuration:1000\nmovePosition(0, 1000, 100, 500, 500, 500)\n"
              L"tangent(group: 4, mod: sine)\n",
              L"找不到", "group that does not exist" },
            { L"Units:ms\nDuration:1000\nmovePosition(0, 1000, 100, 500, 500, 500)=[group:1]\n"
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
              L"addWindow(index: 1, x: 0, y: 0, width: 100, height: 100)\n"
              L"movePosition(0, 1000, 100, 500, 500, 500)\n",
              L"必须指定 layer", "addWindow without layer" },
            { L"Units:ms\nDuration:1000\n"
              L"addWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 1)\n"
              L"addWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 1)\n",
              L"重复了", "addWindow duplicate index" },
            { L"Units:ms\nDuration:1000\n"
              L"addWindow(index: 300, x: 0, y: 0, width: 100, height: 100, layer: 1)\n",
              L"0 到 255", "addWindow index out of range" },
            { L"Units:ms\nDuration:1000\n"
              L"addWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: deep)\n",
              L"layer 不是数字", "addWindow bad layer" },
            { L"Units:ms\nDuration:1000\n"
              L"addWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 1, "
              L"anchor: diagonal)\n",
              L"anchor 要写成", "addWindow bad anchor" },
            { L"Units:ms\nDuration:1000\n"
              L"addWindow(index: 1, x: 0, y: 0, height: 100, layer: 1)=[group:1]\n",
              L"不能打组", "addWindow with group tag" },
            { L"Units:ms\nDuration:1000\n"
              L"addWindow(index: 1, x: 0, y: 0, width: 100, height: 100, layer: 1, "
              L"title: notepad)\n",
              L"只接受 index", "addWindow unknown parameter" },
            { L"Units:ms\nDuration:1000\n"
              L"<clock=0, window=(9)>\n"
              L"movePosition(0, 1000, 100, 500, 500, 500)\n",
              L"还没有用 addWindow 声明", "window scope unknown index" },
            { L"Units:ms\nDuration:1000\n"
              L"<window=(1)>\n"
              L"addClock(number: 1, start: 300)\n",
              L"只能给排动作的语句用", "window scope on addClock" },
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
            if (wmove::ParseChartText(b.text, bc, err)) {
                printf("[FAIL] accepted: %s\n", b.what);
                ++failures;
            } else if (err.find(b.needle) == std::wstring::npos) {
                printf("[FAIL] wrong error for %s: ", b.what);
                PrintW(err);
                printf("\n");
                ++failures;
            } else {
                printf("[OK] rejected: %s\n", b.what);
            }
        }
    }

    // 8) Drive a real (hidden) window through the chart and check the end state.
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"WindowsMoveSelfTest";
    if (!RegisterClassExW(&wc)) {
        printf("[FAIL] RegisterClassExW: %lu\n", GetLastError());
        return 1;
    }

    HWND probe = CreateWindowExW(0, wc.lpszClassName, L"probe", WS_OVERLAPPEDWINDOW,
                                 200, 150, 400, 300, nullptr, nullptr, wc.hInstance, nullptr);
    if (!probe) {
        printf("[FAIL] CreateWindowExW: %lu\n", GetLastError());
        UnregisterClassW(wc.lpszClassName, wc.hInstance);
        return 1;
    }

    RECT r{};
    GetWindowRect(probe, &r);
    printf("     probe starts at (%ld,%ld) %ldx%ld\n", r.left, r.top, r.right - r.left,
           r.bottom - r.top);

    {
        const wchar_t* moveChart =
            L"Units:ms\n"
            L"movePosition(0, 1000, 200, 150, 400, 900)\n"
            L"controlSize(600, 1000, 400, 300, 600, 400)\n";
        wmove::Chart c;
        if (!wmove::ParseChartText(moveChart, c, error)) {
            printf("[FAIL] probe chart: ");
            PrintW(error);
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
                Sleep(3);
            }
            GetWindowRect(probe, &r);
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
            PrintW(error);
            printf("\n");
            ++failures;
        }
        wmove::WindowPlayer player;
        if (!player.Start(&c, {{0, probe}}, 8.0)) {
            printf("[FAIL] player did not start on the position-only chart\n");
            ++failures;
        } else {
            GetWindowRect(probe, &r);
            const long w0 = r.right - r.left;
            const long h0 = r.bottom - r.top;
            while (player.Active()) {
                player.Tick();
                Sleep(3);
            }
            GetWindowRect(probe, &r);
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
            PrintW(error);
            printf("\n");
            ++failures;
        }
        wmove::WindowPlayer player;
        if (!player.Start(&c, {{0, probe}}, 8.0)) {
            printf("[FAIL] player did not start on the size-only chart\n");
            ++failures;
        } else {
            RECT before{};
            GetWindowRect(probe, &before);
            while (player.Active()) {
                player.Tick();
                Sleep(3);
            }
            GetWindowRect(probe, &r);
            if (r.left != before.left || r.top != before.top) {
                printf("[FAIL] size-only chart moved the window: (%ld,%ld) -> (%ld,%ld)\n",
                       before.left, before.top, r.left, r.top);
                ++failures;
            } else if (r.right - r.left < 480 || r.right - r.left > 520) {
                fail("size-only chart did not reach 500 px width");
            } else {
                printf("[OK] size-only chart resized in place to %ldx%ld\n", r.right - r.left,
                       r.bottom - r.top);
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
            PrintW(seekErr);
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
                GetWindowRect(probe, &r);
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
                    Sleep(120);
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
            L"addWindow(index: 0, x: 0.10, y: 0.15, width: 0.20, height: 0.20, layer: 0)\n"
            L"addWindow(index: 1, x: 0.60, y: 0.60, width: 0.10, height: 0.10, layer: 1)\n"
            L"movePosition(0, 2000, 0.10, 0.15, 0.60, 0.55)\n"
            L"<window=(1), reference=0>{\n"
            L"  movePosition(0, 2000, 0, 0, 0, 0)\n"
            L"  controlSize(0, 2000, 0.5, 0.5, 0.5, 0.5)\n"
            L"}\n";
        wmove::Chart c;
        std::wstring refErr;
        if (!wmove::ParseChartText(refChart, c, refErr)) {
            printf("[FAIL] reference chart: ");
            PrintW(refErr);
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
                RECT vs{};
                vs.right = GetSystemMetrics(SM_CXVIRTUALSCREEN);
                vs.bottom = GetSystemMetrics(SM_CYVIRTUALSCREEN);
                const int wantW = static_cast<int>(std::llround(vs.right * 0.5));
                const int wantH = static_cast<int>(std::llround(vs.bottom * 0.5));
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
          L"还没有用 addWindow 声明", "reference undeclared" },
        { L"Units:ms\nDuration:1000\nCoordUnits:percent\naddWindow(index: 1, x: 0.1, y: 0.1, "
          L"width: 0.1, height: 0.1, layer: 0)\n<window=(1), reference=1>\n"
          L"movePosition(0, 1000, 0.1, 0.1, 0.2, 0.2)\n",
          L"不能是这个语句自己动的窗口", "reference is the target" },
        { L"Units:ms\nDuration:1000\n<reference=0>\nmovePosition(0, 1000, 0.1, 0.1, 0.2, 0.2)\n",
          L"自己参考自己", "reference 0 on window 0" },
        { L"Units:ms\nDuration:1000\n<reference=0>\naddClock(number: 2)\n",
          L"只能给排动作的语句用", "reference on addClock" },
    };
    for (const RefBad& b : refBad) {
        wmove::Chart c;
        std::wstring badErr;
        if (wmove::ParseChartText(b.text, c, badErr)) {
            printf("[FAIL] accepted: %s\n", b.what);
            ++failures;
        } else if (badErr.find(b.needle) == std::wstring::npos) {
            printf("[FAIL] wrong error for %s: ", b.what);
            PrintW(badErr);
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
            L"addWindow(index: 0, x: 0, y: 0, width: 100, height: 100, layer: 1)\n"
            L"addWindow(index: 3, x: 0, y: 0, width: 100, height: 100, layer: 1)\n"
            L"addWindow(index: 5, x: 0, y: 0, width: 100, height: 100, layer: 0)\n"
            L"addWindow(index: 7, x: 0, y: 0, width: 100, height: 100, layer: 2.5)\n"
            L"movePosition(0, 500, 0, 0, 10, 10)\n";
        wmove::Chart lc;
        std::wstring lerr;
        if (!wmove::ParseChartText(layerChart, lc, lerr)) {
            printf("[FAIL] layer chart: ");
            PrintW(lerr);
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
        HWND probe2 = CreateWindowExW(0, wc.lpszClassName, L"probe2", WS_OVERLAPPEDWINDOW,
                                      800, 500, 400, 300, nullptr, nullptr, wc.hInstance, nullptr);
        HWND probe3 = CreateWindowExW(0, wc.lpszClassName, L"probe3", WS_OVERLAPPEDWINDOW,
                                      1000, 600, 400, 300, nullptr, nullptr, wc.hInstance, nullptr);
        if (!probe2 || !probe3) {
            printf("[FAIL] extra probe window: %lu\n", GetLastError());
            ++failures;
            if (probe2) {
                DestroyWindow(probe2);
            }
            if (probe3) {
                DestroyWindow(probe3);
            }
        } else {
            const wchar_t* twoChart =
                L"Units:ms\nDuration:1200\nCoordUnits:percent\n"
                L"addWindow(index: 0, x: 0.10, y: 0.15, width: 0.15, height: 0.15, layer: 0)\n"
                L"addWindow(index: 1, x: 0.70, y: 0.15, width: 0.15, height: 0.15, layer: 1)\n"
                L"addWindow(index: 2, x: 0.40, y: 0.60, width: 0.15, height: 0.15, layer: 2)\n"
                L"bindWindow(index: 0, target: \"probe\")\n"
                L"addWindow(index: 3, x: 0.20, y: 0.30, width: 0.15, height: 0.15, layer: 2)\n"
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
                PrintW(twoErr);
                printf("\n");
                ++failures;
            } else {
                RECT a0{}, b0{};
                GetWindowRect(probe, &a0);
                GetWindowRect(probe2, &b0);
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
                    int seen2 = -1;
                    int seen3 = -1;
                    int step = 0;
                    for (HWND h = GetWindow(probe, GW_HWNDPREV); h;
                         h = GetWindow(h, GW_HWNDPREV)) {
                        ++step;
                        if (h == probe2) {
                            seen2 = step;
                        }
                        if (h == probe3) {
                            seen3 = step;
                        }
                    }
                    const bool above = seen2 > 0 && seen3 > seen2;
                    if (!above) {
                        printf("[FAIL] z-order: probe2/probe3 are not stacked above probe "
                               "(pos %d/%d)\n",
                               seen2, seen3);
                        int k = 0;
                        for (HWND h = probe; h && k < 12; h = GetWindow(h, GW_HWNDPREV), ++k) {
                            wchar_t title[128]{};
                            GetWindowTextW(h, title, 128);
                            printf("   chain[%d] %p '%ls'%s\n", k, static_cast<void*>(h), title,
                                   IsWindowVisible(h) ? "" : " (hidden)");
                        }
                        ++failures;
                    } else {
                        printf("[OK] z-order: real windows stacked 0 < 1 < 2 by layer\n");
                    }
                    while (player.Active()) {
                        player.Tick();
                        Sleep(3);
                    }
                    RECT a1{}, b1{};
                    GetWindowRect(probe, &a1);
                    GetWindowRect(probe2, &b1);
                    const bool aRight = a1.left > a0.left + 40;
                    const bool bLeft = b1.left < b0.left - 40;
                    const bool bDown = b1.top > b0.top + 40;
                    if (!aRight || !bLeft || !bDown) {
                        printf("[FAIL] two-window chart: a %ld->%ld b (%ld,%ld)->(%ld,%ld)\n",
                               a0.left, a1.left, b0.left, b0.top, b1.left, b1.top);
                        ++failures;
                    } else {
                        printf("[OK] two windows drove independently: #0 right %ld -> %ld, "
                               "#1 left+down %ld -> %ld\n",
                               a0.left, a1.left, b0.left, b1.left);
                    }
                }
            }
            DestroyWindow(probe2);
            DestroyWindow(probe3);
        }
    }

    DestroyWindow(probe);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);

    printf("\n%s (%d failure(s))\n", failures == 0 ? "[PASS]" : "[FAIL]", failures);
    return failures == 0 ? 0 : 1;
}

int RunBench(int frames) {
    if (frames < 30) {
        frames = 120;
    }

    printf("composition: %s\n", CompositionEnabled() ? "on, frames wait for vblank"
                                                    : "off, frames pace with a sleep");

    LARGE_INTEGER freq{};
    QueryPerformanceFrequency(&freq);

    std::vector<double> gaps;
    gaps.reserve(static_cast<size_t>(frames));

    LARGE_INTEGER prev{};
    QueryPerformanceCounter(&prev);
    for (int i = 0; i < frames; ++i) {
        WaitForDisplay();
        LARGE_INTEGER now{};
        QueryPerformanceCounter(&now);
        gaps.push_back(static_cast<double>(now.QuadPart - prev.QuadPart) * 1000.0 /
                       static_cast<double>(freq.QuadPart));
        prev = now;
    }

    // Drop the first few frames: the first vblank wait after a cold start is
    // always long and would skew the statistics.
    const size_t skip = gaps.size() > 20 ? 5 : 0;
    std::vector<double> sorted(gaps.begin() + static_cast<ptrdiff_t>(skip), gaps.end());
    std::sort(sorted.begin(), sorted.end());

    const double median = sorted[sorted.size() / 2];
    double sum = 0.0;
    int longFrames = 0;
    for (double g : sorted) {
        sum += g;
        if (g > median * 1.5) {
            ++longFrames;
        }
    }
    const double avg = sum / static_cast<double>(sorted.size());

    printf("frames: %zu   median %.2f ms (%.1f fps)   avg %.2f ms\n",
           sorted.size(), median, median > 0.0 ? 1000.0 / median : 0.0, avg);
    printf("min %.2f   max %.2f   p95 %.2f ms   gaps >1.5x median: %d\n",
           sorted.front(), sorted.back(),
           sorted[static_cast<size_t>(sorted.size() * 95 / 100)], longFrames);
    return 0;
}

} // namespace


int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    EnableDpiAwareness();
    timeBeginPeriod(1);

    std::wstring chartFile;
    std::wstring checkFile;
    std::wstring diffFile;
    std::wstring compileFile;
    std::wstring compileOut;
    bool wantInfo = false;
    bool wantSelfTest = false;
    bool wantBench = false;

    int argcw = 0;
    LPWSTR* argw = CommandLineToArgvW(GetCommandLineW(), &argcw);

    wmove::ChartSyntax cliSyntax = wmove::ChartSyntax::Legacy;
    if (argw) {
        for (int i = 1; i < argcw; ++i) {
            const std::wstring a = argw[i];
            if (a == L"--play" && i + 1 < argcw) {
                chartFile = argw[++i];
            } else if (a.rfind(L"--play=", 0) == 0) {
                chartFile = a.substr(7);
            } else if (a == L"--check" && i + 1 < argcw) {
                checkFile = argw[++i];
            } else if (a.rfind(L"--check=", 0) == 0) {
                checkFile = a.substr(8);
            } else if (a == L"--compile" && i + 1 < argcw) {
                compileFile = argw[++i];
                if (i + 1 < argcw && argw[i + 1][0] != L'-') {
                    compileOut = argw[++i];
                }
            } else if (a.rfind(L"--compile=", 0) == 0) {
                compileFile = a.substr(10);
            } else if (a == L"--diff" && i + 1 < argcw) {
                diffFile = argw[++i];
            } else if (a == L"--syntax" && i + 1 < argcw) {
                const std::wstring s = argw[++i];
                if (s == L"grouped" || s == L"new" || s == L"six") {
                    cliSyntax = wmove::ChartSyntax::Grouped;
                }
            } else if (a.rfind(L"--syntax=", 0) == 0) {
                const std::wstring s = a.substr(9);
                if (s == L"grouped" || s == L"new" || s == L"six") {
                    cliSyntax = wmove::ChartSyntax::Grouped;
                }
            } else if (a == L"--info") {
                wantInfo = true;
            } else if (a == L"--selftest") {
                wantSelfTest = true;
            } else if (a == L"--bench") {
                wantBench = true;
            }
        }
    }

    int result = 0;
    bool anyConsoleTask = false;

    if (wantInfo) {
        PrintMonitors();
        anyConsoleTask = true;
    }
    if (wantSelfTest) {
        result = RunSelfTest();
        anyConsoleTask = true;
    }
    if (wantBench) {
        result = RunBench(200);
        anyConsoleTask = true;
    }
    if (!compileFile.empty()) {
        const int rc = RunCompile(compileFile, compileOut, cliSyntax);
        if (rc != 0) {
            result = rc;
        }
        anyConsoleTask = true;
    }
    if (!diffFile.empty()) {
        const int rc = RunDiff(diffFile, cliSyntax);
        if (rc != 0) {
            result = rc;
        }
        anyConsoleTask = true;
    }
    if (!checkFile.empty()) {
        const int rc = RunCheck(checkFile, cliSyntax);
        if (rc != 0) {
            result = rc;
        }
        anyConsoleTask = true;
    }

    if (argw) {
        LocalFree(argw);
    }

    if (!anyConsoleTask) {
        app::SetDefaultSyntax(cliSyntax);
        result = RunApp(GetModuleHandleW(nullptr), chartFile);
    }

    timeEndPeriod(1);
    return result;
}


