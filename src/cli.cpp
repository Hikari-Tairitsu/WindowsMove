#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cwchar>
#include <string>
#include <vector>

#include "cli.h"

#include "compiled.h"
#include "diagnostics.h"
#include "framesource.h"
#include "plugins.h"
#include "platform/file.h"
#include "platform/system.h"
#include "platform/window.h"

namespace cli {

using wmove::platform::WriteStdout;

// A rendered diagnostic already starts with the file, the position and the code,
// and carries its own three-line layout. Prefixing it with "[FAIL] " would shift
// the first line out from under the caret block below it.
void PrintFailure(const std::wstring& error) {
    if (wmove::diag::IsRendered(error)) {
        WriteStdout(error);
        printf("\n");
        return;
    }
    printf("[FAIL] ");
    WriteStdout(error);
    printf("\n");
}

void PrintMonitors() {
    auto monitors = wmove::platform::Monitors();
    printf("Detected %zu monitor(s):\n", monitors.size());
    for (size_t i = 0; i < monitors.size(); ++i) {
        const auto& m = monitors[i];
        printf("  [%zu]%s %dx%d at (%d,%d)  work area %dx%d\n",
               i + 1,
               m.primary ? " *primary" : "",
               m.rect.Width(), m.rect.Height(),
               m.rect.left, m.rect.top,
               m.work.Width(), m.work.Height());
    }
}

void PrintPlugins() {
    const std::vector<std::wstring> problems = wmove::plugins::InstalledProblems();
    const std::vector<wmove::plugins::Plugin> list = wmove::plugins::List();
    printf("directory: ");
    WriteStdout(wmove::plugins::InstallDirectory());
    printf("\n");
    printf("installed: %zu\n", list.size());
    for (const wmove::plugins::Plugin& plugin : list) {
        printf("  %-16ls %-6ls  %ls\n", plugin.name.c_str(), plugin.versionText.c_str(),
               plugin.origin.c_str());
        for (const wmove::plugins::Entry& entry : plugin.entries) {
            printf("      %-9ls %ls\n", wmove::plugins::KindName(entry.kind),
                   entry.name.c_str());
        }
    }
    if (!problems.empty()) {
        printf("problems :\n");
        for (const std::wstring& problem : problems) {
            printf("  ! ");
            WriteStdout(problem);
            printf("\n");
        }
    }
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
            if (!g.curve.name.empty()) {
                printf(" %d(%zu,%ls, %.0f-%.0f ms)", g.number,
                       chart.GroupMemberCount(g.number), g.curve.name.c_str(), g.startMs,
                       g.endMs);
            } else {
                printf(" %d(%zu, %.0f-%.0f ms)", g.number, chart.GroupMemberCount(g.number),
                       g.startMs, g.endMs);
            }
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
                WriteStdout(b.title);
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
    WriteStdout(chart.targetTitle.empty() ? std::wstring(L"(not set)") : chart.targetTitle);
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
int RunCompile(const std::wstring& file, const std::wstring& outPath) {
    wmove::Chart chart;
    std::wstring error;
    if (!wmove::LoadChartFile(file, chart, error)) {
        PrintFailure(error);
        return 1;
    }
    wmove::diag::FlushPending();

    const double step = 4.0;
    const wmove::CompiledChart compiled = wmove::CompileChart(chart, step);

    const std::wstring out = outPath.empty() ? WithExtension(file, L".wmb") : outPath;
    if (!wmove::SaveCompiled(compiled, out, error)) {
        PrintFailure(error);
        return 1;
    }

    size_t rows = 0;
    for (const auto& row : compiled.samples) {
        rows += row.size();
    }
    auto fileSize = [](const std::wstring& path) -> double {
        return static_cast<double>(wmove::platform::FileSizeBytes(path)) / 1024.0;
    };
    printf("[OK] compiled ");
    WriteStdout(file);
    printf(" -> ");
    WriteStdout(out);
    printf("\n");
    printf("windows : %zu   rows: %zu x %.0f ms   window samples: %zu\n",
           compiled.windows.size(), rows, step, compiled.windows.size() + rows);
    printf("duration: %.2f s   loop: %s\n", compiled.durationMs / 1000.0,
           compiled.loop ? "on" : "off");
    if (!compiled.events.empty()) {
        printf("events  : %zu in the instruction table, %zu B of arguments\n",
               compiled.events.size(), compiled.payloadPool.size());
    }
    const double textKb = fileSize(file);
    const double wmbKb = fileSize(out);
    printf("file    : %.1f KB compiled from %.1f KB of text (%zu rows x %.0f ms)\n", wmbKb,
           textKb, rows, step);
    if (!compiled.plugins.empty()) {
        printf("plugins : %zu declared", compiled.plugins.size());
        for (const wmove::CompiledPlugin& p : compiled.plugins) {
            printf(" ");
            WriteStdout(p.name);
            if (!p.version.empty()) {
                printf("(");
                WriteStdout(p.version);
                printf(")");
            }
        }
        printf("\n");
    }
    return 0;
}

int RunCheckCompiled(const std::wstring& file) {
    wmove::CompiledChart c;
    std::wstring error;
    if (!wmove::LoadCompiled(file, c, error)) {
        PrintFailure(error);
        return 1;
    }
    // Playback would refuse this file, so --check must too: a manifest that no
    // installed plugin can satisfy is a failure, not a footnote.
    if (!wmove::plugins::Accept(c.plugins, error)) {
        PrintFailure(error);
        return 1;
    }
    // …and every number the events use has to reach the code that answers it. A
    // .wmb that names a verb or a method nobody installed is a file that cannot be
    // played, so --check says so here rather than letting the player discover it at
    // the frame where the event would have run.
    if (!wmove::plugins::BindHandlers(c.handlers, error)) {
        PrintFailure(error);
        return 1;
    }
    if (!wmove::plugins::BindMethods(c.methods, error)) {
        PrintFailure(error);
        return 1;
    }
    wmove::diag::FlushPending();
    printf("[OK] compiled ");
    WriteStdout(file);
    printf("\n");
    printf("duration: %.2f s   step: %.2f ms   loop: %s   windows: %zu\n", c.durationMs / 1000.0,
           c.stepMs, c.loop ? "on" : "off", c.windows.size());
    printf("segments: moves %d   sizes %d   clocks %d   params %d   objects %d   shows %d   "
           "colors %zu   shapes %zu\n",
           c.moves, c.sizes, c.clocks, c.params, c.objects, c.shows, c.colors.size(),
           c.shapes.size());
    if (!c.events.empty()) {
        printf("events  : %zu, first at %.0f ms, last at %.0f ms\n", c.events.size(),
               c.events.front().timeMs, c.events.back().timeMs);
    }
    if (!c.plugins.empty()) {
        printf("plugins : %zu declared", c.plugins.size());
        for (const wmove::CompiledPlugin& p : c.plugins) {
            printf(" ");
            WriteStdout(p.name);
            if (!p.version.empty()) {
                printf("(");
                WriteStdout(p.version);
                printf(")");
            }
        }
        printf("\n");
    }
    for (const wmove::CompiledWindow& w : c.windows) {
        printf("  #%d layer %.2f", w.index, w.layer);
        if (w.hasRect) {
            printf("  %ldx%ld at (%ld,%ld)", static_cast<long>(w.rect.right - w.rect.left),
                   static_cast<long>(w.rect.bottom - w.rect.top),
                   static_cast<long>(w.rect.left), static_cast<long>(w.rect.top));
        }
        if (!w.bindingTitle.empty()) {
            printf("  -> \"");
            WriteStdout(w.bindingTitle);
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
int RunDiff(const std::wstring& file) {
    wmove::Chart chart;
    std::wstring error;
    if (!wmove::LoadChartFile(file, chart, error)) {
        PrintFailure(error);
        return 1;
    }
    wmove::diag::FlushPending();
    const double step = 4.0;
    const wmove::CompiledChart compiled = wmove::CompileChart(chart, step);
    // Compare the two playback modes themselves, not the free functions: the two
    // sources share one object assembler, so a difference here is a difference the
    // player would actually show.
    const wmove::ChartSource program(&chart);
    const wmove::TableSource tableSource(&compiled);

    double worstPos = 0.0;
    double worstSize = 0.0;
    double worstObj = 0.0;
    double worstAt = 0.0;
    double worstObjAt = 0.0;
    double worstPath = 0.0;
    double worstPathAt = 0.0;
    std::wstring worstWhy;
    int worstIndex = -1;
    size_t checked = 0;
    for (double t = 0.0; t <= chart.durationMs; t += step) {
        for (int idx : chart.NeededWindows()) {
            wmove::ChartSample direct = program.Sample(t, idx);
            wmove::ChartSample table = tableSource.Sample(t, idx);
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
                const std::vector<wmove::DrawnObject> a = program.ObjectsAt(t, idx);
                const std::vector<wmove::DrawnObject> b = tableSource.ObjectsAt(t, idx);
                double d = (a.size() == b.size()) ? 0.0 : 1000000.0;
                std::wstring why;
                if (a.size() != b.size()) {
                    why = L"对象数量不同，谱面 " + std::to_wstring(a.size()) + L" 个，编译表 " +
                          std::to_wstring(b.size()) + L" 个";
                }
                for (size_t k = 0; k < a.size() && k < b.size(); ++k) {
                    if (a[k].index != b[k].index || a[k].text != b[k].text) {
                        d = 1000000.0;
                        why = L"第 " + std::to_wstring(k) + L" 个对象的编号或文字不同";
                        break;
                    }
                    d = std::fmax(d, std::fabs(a[k].x - b[k].x));
                    d = std::fmax(d, std::fabs(a[k].y - b[k].y));
                    d = std::fmax(d, std::fabs(a[k].width - b[k].width));
                    d = std::fmax(d, std::fabs(a[k].height - b[k].height));
                    // v12: a generator that moves is evaluated on one side and
                    // looked up on the other, so the outline itself is compared.
                    bool pathSame = a[k].shapePath.size() == b[k].shapePath.size();
                    for (size_t i = 0; pathSame && i < a[k].shapePath.size(); ++i) {
                        if (a[k].shapePath[i].cmd != b[k].shapePath[i].cmd) {
                            pathSame = false;
                            break;
                        }
                        for (int j = 0; j < 3; ++j) {
                            const double dx = std::fabs(a[k].shapePath[i].p[j].x -
                                                        b[k].shapePath[i].p[j].x);
                            const double dy = std::fabs(a[k].shapePath[i].p[j].y -
                                                        b[k].shapePath[i].p[j].y);
                            if (std::fmax(dx, dy) > worstPath) {
                                worstPath = std::fmax(dx, dy);
                                worstPathAt = t;
                            }
                        }
                    }
                    const wchar_t* field = nullptr;
                    if (!pathSame) {
                        field = L"shapePath";
                    } else if (a[k].shapeKind != b[k].shapeKind) {
                        field = L"shapeKind";
                    } else if (a[k].degree != b[k].degree) {
                        field = L"degree";
                    } else if (a[k].shapeRadius != b[k].shapeRadius) {
                        field = L"shapeRadius";
                    } else if (a[k].shapeRadiusPercent != b[k].shapeRadiusPercent) {
                        field = L"shapeRadiusPercent";
                    } else if (a[k].shapeRadiusSet != b[k].shapeRadiusSet) {
                        field = L"shapeRadiusSet";
                    } else if (a[k].hasShapeWidth != b[k].hasShapeWidth) {
                        field = L"hasShapeWidth";
                    } else if (a[k].hasShapeHeight != b[k].hasShapeHeight) {
                        field = L"hasShapeHeight";
                    } else if (a[k].hasShapeWidth && a[k].shapeWidthPercent != b[k].shapeWidthPercent) {
                        // The unit only means something when a shape-only width
                        // was written; otherwise each side leaves its default.
                        field = L"shapeWidthPercent";
                    } else if (a[k].hasShapeHeight &&
                               a[k].shapeHeightPercent != b[k].shapeHeightPercent) {
                        field = L"shapeHeightPercent";
                    } else if (std::fabs(a[k].shapeWidth - b[k].shapeWidth) > 1e-9) {
                        field = L"shapeWidth";
                    } else if (std::fabs(a[k].shapeHeight - b[k].shapeHeight) > 1e-9) {
                        field = L"shapeHeight";
                    } else if (a[k].fillKind != b[k].fillKind) {
                        field = L"fillKind";
                    } else if (a[k].imagePath != b[k].imagePath) {
                        field = L"imagePath";
                    } else if (std::fabs(a[k].fillPaint.a - b[k].fillPaint.a) > 1e-9 ||
                               a[k].fillPaint.r != b[k].fillPaint.r ||
                               a[k].fillPaint.g != b[k].fillPaint.g ||
                               a[k].fillPaint.b != b[k].fillPaint.b) {
                        field = L"fillPaint";
                    } else if (std::fabs(a[k].textPaint.a - b[k].textPaint.a) > 1e-9 ||
                               a[k].textPaint.r != b[k].textPaint.r ||
                               a[k].textPaint.g != b[k].textPaint.g ||
                               a[k].textPaint.b != b[k].textPaint.b) {
                        field = L"textPaint";
                    }
                    if (field != nullptr) {
                        d = 1000000.0;
                        why = L"对象 " + std::to_wstring(a[k].index) + L" 的 " + field + L" 不同";
                        break;
                    }
                }
                if (d > worstObj) {
                    worstObj = d;
                    worstObjAt = t;
                    worstWhy = why;
                }
            }
        }
    }
    printf("[OK] diff ");
    WriteStdout(file);
    printf("\n");
    printf("modes   : %ls (parse once, evaluate per frame) vs %ls (compiled table)\n",
           program.ModeName(), tableSource.ModeName());
    printf("table   : duration %.2f s vs %.2f s   loop %s vs %s\n",
           program.DurationMs() / 1000.0, tableSource.DurationMs() / 1000.0,
           program.Looping() ? "on" : "off", tableSource.Looping() ? "on" : "off");
    if (std::fabs(program.DurationMs() - tableSource.DurationMs()) > 1.0 ||
        program.Looping() != tableSource.Looping()) {
        printf("why     : 两种模式对时长或循环的判断不一致，编译期没有把时间轴完整记下来\n");
        return 2;
    }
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
        printf("outline : max deviation %.4f (0..1 box units)", worstPath);
        if (worstPath > 0.0) {
            printf(" at %.0f ms", worstPathAt);
        }
        printf("\n");
    }
    if (!worstWhy.empty()) {
        printf("why     : ");
        WriteStdout(worstWhy);
        printf("\n");
    }
    return (worstPos <= 1.0 && worstSize <= 1.0 && worstObj <= 1e-3 && worstPath <= 2e-3) ? 0 : 2;
}

int RunCheck(const std::wstring& file) {
    if (IsCompiledFile(file)) {
        return RunCheckCompiled(file);
    }
    wmove::Chart chart;
    std::wstring error;
    if (!wmove::LoadChartFile(file, chart, error)) {
        PrintFailure(error);
        return 1;
    }
    wmove::diag::FlushPending();

    printf("[OK] parsed ");
    WriteStdout(file);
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

int RunBench(int frames) {
    if (frames < 30) {
        frames = 120;
    }

    std::vector<double> gaps;
    gaps.reserve(static_cast<size_t>(frames));

    double prev = wmove::platform::NowSeconds();
    for (int i = 0; i < frames; ++i) {
        wmove::platform::WaitForFrame();
        const double now = wmove::platform::NowSeconds();
        gaps.push_back((now - prev) * 1000.0);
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
} // namespace cli