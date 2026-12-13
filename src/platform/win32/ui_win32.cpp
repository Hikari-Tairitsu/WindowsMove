#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include "platform/win32/ui_win32.h"

#include <windows.h>
#include <commctrl.h>
#include <commdlg.h>
#include <shellapi.h>
#include <windowsx.h>
#include <algorithm>
#include <cwchar>
#include <cwctype>
#include <map>
#include <string>
#include <vector>
#include <set>

#include "chart.h"
#include "platform/window.h"
#include "player.h"
#include "plugins.h"
#include "compiled.h"

#pragma comment(lib, "comctl32.lib")
#pragma comment(lib, "comdlg32.lib")
#pragma comment(lib, "shell32.lib")

namespace app {
namespace {

const wchar_t kPanelClass[] = L"WindowsMovePanel";
const wchar_t kPickClass[]  = L"WindowsMovePicker";

constexpr int kIdLoad   = 2001;
constexpr int kIdReload = 2002;
constexpr int kIdPlay   = 2003;
constexpr int kIdStop   = 2004;
constexpr int kIdCompile = 2005;
constexpr int kIdBind   = 2006;
constexpr int kIdUnbind = 2007;
constexpr int kIdList   = 2008;
constexpr int kIdSpawn  = 2009;
constexpr int kIdSpeedEdit = 2012;   // typed speed, 0.25x .. 4.00x
constexpr int kIdProgEdit  = 2013;   // typed playhead, in seconds
constexpr int kIdSpeed  = 2010;
constexpr int kIdProgress = 2011;
constexpr int kIdStatus = 2014;      // the message box, read-only multiline edit

HWND g_hwnd      = nullptr;
HWND g_btnLoad   = nullptr;
HWND g_btnReload = nullptr;
HWND g_btnPlay   = nullptr;

HWND g_btnCompile = nullptr;
HWND g_btnBind   = nullptr;
HWND g_btnUnbind = nullptr;
HWND g_btnSpawn  = nullptr;
HWND g_list      = nullptr;
HWND g_speedBar  = nullptr;
HWND g_progBar   = nullptr;
HWND g_lblProgress = nullptr;
bool g_scrubbing = false;
HWND g_lblSpeed  = nullptr;
HWND g_speedEdit = nullptr;
HWND g_progEdit  = nullptr;
HWND g_lblProgUnit = nullptr;
bool g_speedTyping = false;   // user is inside the speed box: do not overwrite it
bool g_progTyping  = false;   // same for the progress box
HWND g_info      = nullptr;
HWND g_status    = nullptr;
HFONT g_font     = nullptr;
HFONT g_fontBig  = nullptr;   // windows list and the message box: readable at a glance

wmove::Chart        g_chart;
wmove::WindowPlayer g_player;
wmove::CompiledChart g_compiled;          // set when the loaded file is a .wmb
bool g_compiledActive = false;
std::wstring        g_chartPath;
HWND                g_target = nullptr;
HWND                g_pick = nullptr;
std::map<int, HWND> g_binds;       // manual bindings from the panel (index -> hwnd)
int                 g_pendingBind = -1;   // index the picker will bind next
std::set<int>       g_unbound;              // indexes the user explicitly left empty
std::set<int>       g_self;                 // indexes the player spawns itself
double              g_speedScale = 1.0;
ULONGLONG           g_lastInfo = 0;
int                 g_frames = 0;
double              g_fps = 0.0;
ULONGLONG           g_fpsSince = 0;

void RefreshInfo(bool force);

void SetStatus(const std::wstring& text) {
    if (g_status) {
        SetWindowTextW(g_status, text.c_str());
    }
}

// Playback faults land in the status line, which is one line high: no source row,
// no caret, no note. The code still goes in front so it can be looked up, and so
// the console and the panel speak the same vocabulary.
std::wstring RunCode(const wchar_t* code, const std::wstring& message) {
    return std::wstring(code) + L" " + message;
}

std::wstring FileNameOf(const std::wstring& path) {
    size_t sep = path.find_last_of(L"\\/");
    return (sep == std::wstring::npos) ? path : path.substr(sep + 1);
}

HWND Native(wmove::platform::WindowId id) {
    return reinterpret_cast<HWND>(id);
}

std::wstring WindowTitleOf(HWND hwnd) {
    if (!hwnd || !IsWindow(hwnd)) {
        return L"(无)";
    }
    wchar_t buf[256] = {0};
    GetWindowTextW(hwnd, buf, 256);
    return (buf[0] == L'\0') ? std::wstring(L"(无标题窗口)") : std::wstring(buf);
}

struct TitleSearch {
    const std::wstring* needle = nullptr;
    HWND                skip = nullptr;
    bool                exact = false;
    HWND                found = nullptr;
};

BOOL CALLBACK FindByTitleProc(HWND hwnd, LPARAM lp) {
    auto* ctx = reinterpret_cast<TitleSearch*>(lp);
    if (hwnd == ctx->skip || !IsWindowVisible(hwnd)) {
        return TRUE;
    }
    if (GetWindowLongPtrW(hwnd, GWL_EXSTYLE) & WS_EX_TOOLWINDOW) {
        return TRUE;
    }

    wchar_t title[512] = {0};
    GetWindowTextW(hwnd, title, 512);
    if (title[0] == L'\0') {
        return TRUE;
    }

    std::wstring hay(title);
    for (wchar_t& c : hay) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    const bool hit = ctx->exact ? (hay == *ctx->needle)
                                : (hay.find(*ctx->needle) != std::wstring::npos);
    if (!hit) {
        return TRUE;
    }

    ctx->found = hwnd;
    return FALSE;
}

HWND FindWindowByTitle(const std::wstring& needle, bool exact = false) {
    if (needle.empty()) {
        return nullptr;
    }
    std::wstring low = needle;
    for (wchar_t& c : low) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    TitleSearch ctx;
    ctx.needle = &low;
    ctx.skip = g_hwnd;
    ctx.exact = exact;
    EnumWindows(FindByTitleProc, reinterpret_cast<LPARAM>(&ctx));
    return ctx.found;
}

void RefreshButtons() {
    const bool has = !g_chart.Empty();
    if (g_btnPlay) {
        SetWindowTextW(g_btnPlay,
                       g_player.Active() ? (g_player.Paused() ? L"继续" : L"暂停") : L"播放");
        EnableWindow(g_btnPlay, has ? TRUE : FALSE);
    }
    if (g_btnReload) {
        EnableWindow(g_btnReload, g_chartPath.empty() ? FALSE : TRUE);
    }
    if (g_progBar) {
        EnableWindow(g_progBar, g_chartPath.empty() ? FALSE : TRUE);
    }
    if (g_progEdit) {
        EnableWindow(g_progEdit, g_chartPath.empty() ? FALSE : TRUE);
    }
    if (g_btnCompile) {
        const size_t n = g_chartPath.size();
        const bool compiledFile =
            n > 4 && _wcsicmp(g_chartPath.c_str() + n - 4, L".wmb") == 0;
        EnableWindow(g_btnCompile,
                     (!g_chartPath.empty() && !g_chart.Empty() && !compiledFile) ? TRUE
                                                                                  : FALSE);
    }
}

std::vector<wmove::WindowTarget> CollectTargets() {
    std::vector<wmove::WindowTarget> out;
    for (const int idx : g_chart.NeededWindows()) {
        HWND h = nullptr;
        if (g_unbound.count(idx)) {          // user asked for an empty window
            wmove::WindowTarget t;
            t.index = idx;
            t.hwnd = wmove::platform::kNoWindow;
            out.push_back(t);
            continue;
        }
        if (g_self.count(idx)) {             // user asked the player to spawn it
            wmove::WindowTarget t;
            t.index = idx;
            t.hwnd = wmove::platform::kNoWindow;
            t.selfHosted = true;
            out.push_back(t);
            continue;
        }
        const auto it = g_binds.find(idx);
        if (it != g_binds.end() && IsWindow(it->second)) {
            h = it->second;
        }
        bool selfHosted = false;
        if (!h) {
            if (const wmove::WindowBinding* b = g_chart.FindBinding(idx)) {
                if (b->self) {
                    selfHosted = true;
                } else {
                    h = FindWindowByTitle(b->title, b->exact);
                }
            } else if (idx == 0 && !g_chart.targetTitle.empty()) {
                h = FindWindowByTitle(g_chart.targetTitle, false);
            }
        }
        wmove::WindowTarget t;
        t.index = idx;
        t.hwnd = wmove::platform::FromNativeHandle(h);
        t.selfHosted = selfHosted;
        out.push_back(t);
    }
    return out;
}

// Which chart window the panel list currently points at (-1 = nothing selected).
int SelectedBindIndex() {
    if (!g_list) {
        return -1;
    }
    const int sel = static_cast<int>(SendMessageW(g_list, LB_GETCURSEL, 0, 0));
    if (sel < 0) {
        return -1;
    }
    return static_cast<int>(SendMessageW(g_list, LB_GETITEMDATA, sel, 0));
}

// Rebuilds the "which index is bound to what" list after a load or a bind.
void RefreshBindingList();

std::wstring BindingSummary(const std::vector<wmove::WindowTarget>& targets) {
    std::wstring text;
    for (size_t i = 0; i < targets.size(); ++i) {
        if (i) {
            text += L"　";
        }
        wchar_t buf[80] = {0};
        swprintf_s(buf, L"%d→", targets[i].index);
        text += buf;
        if (targets[i].hwnd) {
            text += WindowTitleOf(Native(targets[i].hwnd));
        } else {
            text += targets[i].selfHosted ? L"(自行生成)" : L"(空)";
        }
    }
    return text.empty() ? std::wstring(L"(无)") : text;
}

void RefreshBindingList() {
    if (!g_list) {
        return;
    }
    const int keep = SelectedBindIndex();
    SendMessageW(g_list, LB_RESETCONTENT, 0, 0);

    const std::vector<wmove::WindowTarget> targets = CollectTargets();
    for (const wmove::WindowTarget& t : targets) {
        std::wstring text = std::to_wstring(t.index) + L" → ";
        if (t.hwnd) {
            text += WindowTitleOf(Native(t.hwnd));
        } else {
            text += t.selfHosted ? L"(自行生成)" : L"(空)";
        }
        const int pos = static_cast<int>(
            SendMessageW(g_list, LB_ADDSTRING, 0, reinterpret_cast<LPARAM>(text.c_str())));
        if (pos >= 0) {
            SendMessageW(g_list, LB_SETITEMDATA, pos, static_cast<LPARAM>(t.index));
            if (t.index == keep) {
                SendMessageW(g_list, LB_SETCURSEL, pos, 0);
            }
        }
    }
    if (SendMessageW(g_list, LB_GETCURSEL, 0, 0) < 0 && !targets.empty()) {
        SendMessageW(g_list, LB_SETCURSEL, 0, 0);
    }
}

void RefreshInfo(bool force) {
    if (!g_info) {
        return;
    }
    const ULONGLONG now = GetTickCount64();
    if (!force && now - g_lastInfo < 200) {
        return;
    }
    g_lastInfo = now;

    std::wstring info;
    wchar_t buf[320] = {0};

    if (!g_compiledActive && g_chart.Empty()) {
        info = L"谱面：未载入\n把 .wmc 谱面拖到这个窗口，或者点「载入谱面…」。";
    } else {
        swprintf_s(buf,
                   L"谱面：%s\n移动段：%zu　尺寸段：%zu　计时器：%zu　时长：%.2f s\n时间：%s　坐标：%s　循环：%s\n",
                   FileNameOf(g_chartPath).c_str(),
                   g_chart.MoveCount(),
                   g_chart.SizeCount(),
                   g_chart.clocks.size(),
                   g_chart.durationMs / 1000.0,
                   wmove::UnitsName(g_chart.units),
                   wmove::CoordUnitsName(g_chart.coords),
                   g_chart.loop ? L"开" : L"关");
        info += buf;
        info += L"绑定：" + BindingSummary(CollectTargets()) + L"\n";
        {
            const size_t objs = g_compiledActive ? static_cast<size_t>(g_compiled.objects)
                                                 : g_chart.ObjectCount();
            if (objs > 0) {
                const size_t shows = g_compiledActive ? static_cast<size_t>(g_compiled.shows)
                                                      : g_chart.ShowCount();
                swprintf_s(buf, L"显示对象：%zu 个　出场段：%zu\n", objs, shows);
                info += buf;
            }
        }

        const double total = g_compiledActive ? g_compiled.durationMs : g_chart.durationMs;
        const double pos = g_player.Active() ? g_player.PositionMs() : 0.0;
        if (g_player.Active()) {
            swprintf_s(buf, L"进度：%.2f / %.2f s　倍速 %.2fx　帧率 %.0f",
                       pos / 1000.0, total / 1000.0, g_speedScale, g_fps);
        } else {
            swprintf_s(buf, L"进度：%.2f / %.2f s　倍速 %.2fx",
                       pos / 1000.0, total / 1000.0, g_speedScale);
        }
        info += buf;

        if (g_lblProgress && g_progBar) {
            wchar_t pb[96] = {0};
            swprintf_s(pb, L"进度：%.2f / %.2f s", pos / 1000.0, total / 1000.0);
            SetWindowTextW(g_lblProgress, pb);
            if (total > 0.0 && !g_scrubbing) {
                double f = pos / total;
                f = f < 0.0 ? 0.0 : (f > 1.0 ? 1.0 : f);
                SendMessageW(g_progBar, TBM_SETPOS, TRUE,
                             static_cast<LPARAM>(static_cast<int>(f * 1000.0 + 0.5)));
            }
        }
        if (g_progEdit && !g_progTyping) {
            wchar_t pe[32] = {0};
            swprintf_s(pe, L"%.2f", pos / 1000.0);
            SetWindowTextW(g_progEdit, pe);
        }
    }

    if (g_lblProgress && g_progBar && !g_compiledActive && g_chart.Empty()) {
        SetWindowTextW(g_lblProgress, L"进度：-- / --");
        SendMessageW(g_progBar, TBM_SETPOS, TRUE, 0);
    }
    if (g_progEdit && !g_progTyping && g_chart.Empty()) {
        SetWindowTextW(g_progEdit, L"0.00");
    }

    SetWindowTextW(g_info, info.c_str());
}

// ---------------- playback ----------------

void ResetFrameStats() {
    g_frames = 0;
    g_fps = 0.0;
    g_fpsSince = GetTickCount64();
}

void StopPlay() {
    const bool was = g_player.Active();
    g_player.Stop();
    g_fps = 0.0;
    RefreshButtons();
    RefreshInfo(true);
    if (was) {
        SetStatus(L"已停止。");
    }
}

bool StartPlay() {
    if (g_player.Active()) {
        return true;
    }
    if (!g_compiledActive && g_chart.Empty()) {
        SetStatus(L"还没有谱面：点「载入谱面…」，或者把 .wmc 拖进来。");
        return false;
    }
    const std::vector<wmove::WindowTarget> targets = CollectTargets();
    size_t bound = 0;
    for (const wmove::WindowTarget& t : targets) {
        if (t.hwnd || t.selfHosted) {
            ++bound;
        }
    }
    if (bound == 0) {
        SetStatus(RunCode(L"RUN1001", L"没有任何窗口可播：在谱面里写 bindWindow，或者点「绑定选中」「自行生成」。"));
        return false;
    }
    const bool started = g_compiledActive
                             ? g_player.Start(g_compiled, targets, g_speedScale, wmove::platform::FromNativeHandle(g_hwnd))
                             : g_player.Start(&g_chart, targets, g_speedScale, wmove::platform::FromNativeHandle(g_hwnd));
    if (!started) {
        SetStatus(RunCode(L"RUN1002", L"播放启动失败：绑定的窗口已经不在，或者谱面里没有可播的动作。"));
        return false;
    }
    ResetFrameStats();
    SetStatus(L"播放中…" + std::to_wstring(bound) + L" 个窗口正按谱面移动。");
    RefreshButtons();
    RefreshInfo(true);
    return true;
}

void TogglePlay() {
    if (!g_player.Active()) {
        StartPlay();
        return;
    }
    if (g_player.Paused()) {
        g_player.Resume();
        SetStatus(L"继续播放。");
    } else {
        g_player.Pause();
        SetStatus(L"已暂停：再点一次「继续」接着走；把进度条拖回 0 就是回到开头。");
    }
    RefreshButtons();
    RefreshInfo(true);
}

// ---------------- chart loading ----------------

bool LoadChartFromFile(const std::wstring& path, bool playNow) {
    if (g_player.Active()) {
        StopPlay();
    }

    wmove::Chart parsed;
    std::wstring error;
    const size_t n = path.size();
    const bool isCompiled = n > 4 && _wcsicmp(path.c_str() + n - 4, L".wmb") == 0;
    if (isCompiled) {
        wmove::CompiledChart compiled;
        if (!wmove::LoadCompiled(path, compiled, error)) {
            SetStatus(error);   // already a rendered diagnostic, with its BIN code
            return false;
        }
        // A compiled file names the plugins it was built with; every one of them
        // has to be here and has to accept its own bytes, or the file is not
        // played with a hole in it.
        if (!wmove::plugins::Accept(compiled.plugins, error)) {
            SetStatus(error);   // already a rendered diagnostic, with its PLG code
            return false;
        }
        // The file's handler and method tables say who answers which number. The
        // numbers used to be resolved only in the self-test, which meant a played
        // .wmb reached its first plugin event and stopped with RUN3002 -- the table
        // was there, nobody had bound it.
        if (!wmove::plugins::BindHandlers(compiled.handlers, error) ||
            !wmove::plugins::BindMethods(compiled.methods, error)) {
            SetStatus(error);
            return false;
        }
        g_compiled = compiled;
        g_compiledActive = true;

        // Rebuild just enough of a Chart for the panel: window list, bindings,
        // duration and loop. Playback itself uses the table, not this.
        wmove::Chart synth;
        synth.durationMs = compiled.durationMs;
        synth.loop = compiled.loop;
        synth.targetTitle = compiled.targetTitle;
        synth.units = static_cast<wmove::ChartUnits>(compiled.units);
        synth.coords = static_cast<wmove::CoordUnits>(compiled.coords);
        for (const wmove::CompiledWindow& w : compiled.windows) {
            wmove::ChartWindow cw{};
            cw.index = w.index;
            cw.layer = w.layer;
            if (w.hasRect) {
                cw.x = w.rect.left;
                cw.y = w.rect.top;
                cw.width = static_cast<double>(w.rect.right - w.rect.left);
                cw.height = static_cast<double>(w.rect.bottom - w.rect.top);
            }
            synth.windows.push_back(cw);
            if (!w.bindingTitle.empty() || w.bindingSelf) {
                wmove::WindowBinding b{};
                b.index = w.index;
                b.title = w.bindingTitle;
                b.exact = w.bindingExact;
                b.self = w.bindingSelf;
                synth.bindings.push_back(b);
            }
        }
        parsed = synth;
    } else {
        if (!wmove::LoadChartFile(path, parsed, error)) {
            SetStatus(error);   // already a rendered diagnostic, with its PRE/WM code
            return false;
        }
        // Program mode: the text is parsed once and every frame evaluates the
        // curves, the easing and the objects' parameters. A .wmc is the file the
        // author is editing, so playback must show what the text says right now;
        // compiling in the middle would hide the difference. 「编译」 still turns
        // it into a .wmb for table mode.
        g_compiledActive = false;
        g_compiled = wmove::CompiledChart{};
    }

    g_chart = parsed;
    g_chartPath = path;
    g_player.Stop();
    g_binds.clear();   // panel bindings belong to the chart that was loaded with them
    g_unbound.clear();
    g_self.clear();

    if (!g_chart.targetTitle.empty()) {
        HWND found = FindWindowByTitle(g_chart.targetTitle);
        if (found) {
            g_target = found;
        }
    }

    RefreshBindingList();
    RefreshInfo(true);
    RefreshButtons();

    wchar_t buf[320] = {0};
    if (isCompiled) {
        swprintf_s(buf,
                   L"已载入 %s（编译文件）：%zu 个窗口，步长 %.0f ms，%.2f s，循环 %s，播放时不再解析文本。",
                   FileNameOf(path).c_str(), g_compiled.windows.size(), g_compiled.stepMs,
                   g_compiled.durationMs / 1000.0, g_compiled.loop ? L"开" : L"关");
    } else {
        swprintf_s(buf, L"已载入 %s：移动段 %zu，尺寸段 %zu，计时器 %zu，%.2f s，时间 %s，坐标 %s。播放走 program 模式（每帧求值，改文本重载即生效）。",
                   FileNameOf(path).c_str(),
                   g_chart.MoveCount(),
                   g_chart.SizeCount(),
                   g_chart.clocks.size(),
                   g_chart.durationMs / 1000.0,
                   wmove::UnitsName(g_chart.units),
                   wmove::CoordUnitsName(g_chart.coords));
    }
    SetStatus(buf);

    if (playNow) {
        StartPlay();
    }
    return true;
}

// Compile the loaded text score into a .wmb next to it: the same thing --compile
// does, but from the panel, so the button and the command line cannot drift.
void CompileCurrent() {
    if (g_chartPath.empty() || g_chart.Empty()) {
        SetStatus(L"先载入一份 .wmc 谱面，再编译。");
        return;
    }
    const size_t n = g_chartPath.size();
    if (n > 4 && _wcsicmp(g_chartPath.c_str() + n - 4, L".wmb") == 0) {
        SetStatus(L"当前载入的就是编译文件，不用再编译；改文本后重新载入 .wmc。");
        return;
    }

    const wmove::CompiledChart compiled = wmove::CompileChart(g_chart, 4.0);
    std::wstring out = g_chartPath;
    const size_t dot = out.find_last_of(L'.');
    const size_t slash = out.find_last_of(L"\\/");
    out = (dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash))
              ? out.substr(0, dot) + L".wmb"
              : out + L".wmb";

    std::wstring error;
    if (!wmove::SaveCompiled(compiled, out, error)) {
        SetStatus(error);   // already a rendered diagnostic, with its PRE/WM code
        return;
    }

    size_t rows = 0;
    for (const auto& row : compiled.samples) {
        rows += row.size();
    }
    wchar_t buf[320] = {0};
    swprintf_s(buf, L"已编译 %s：%zu 个窗口，%zu 行（步长 %.0f ms），共 %.2f s。",
               FileNameOf(out).c_str(), compiled.windows.size(), rows, compiled.stepMs,
               compiled.durationMs / 1000.0);
    SetStatus(buf);
}

void OpenChartDialog() {
    wchar_t file[MAX_PATH] = {0};
    OPENFILENAMEW ofn{};
    ofn.lStructSize = sizeof(ofn);
    ofn.hwndOwner = g_hwnd;
    ofn.lpstrFilter = L"谱面 (*.wmc;*.txt)\0*.wmc;*.txt\0所有文件\0*.*\0";
    ofn.lpstrFile = file;
    ofn.nMaxFile = MAX_PATH;
    ofn.lpstrDefExt = L"txt";
    ofn.lpstrTitle = L"选择一个谱面文件";
    ofn.Flags = OFN_FILEMUSTEXIST | OFN_PATHMUSTEXIST | OFN_EXPLORER;

    if (GetOpenFileNameW(&ofn) == FALSE) {
        SetStatus(L"已取消。");
        return;
    }
    LoadChartFromFile(file, false);
}

void ReloadChart() {
    if (g_chartPath.empty()) {
        SetStatus(L"还没有载入过谱面。");
        return;
    }
    LoadChartFromFile(g_chartPath, true);
}

void HandleDroppedFiles(HDROP drop) {
    wchar_t file[MAX_PATH] = {0};
    if (DragQueryFileW(drop, 0, file, MAX_PATH) > 0) {
        LoadChartFromFile(file, true);
    }
    DragFinish(drop);
}

// Progress scrubbing: with nothing playing it binds the windows and pauses at
// that instant (a still frame to look at); once running it just jumps.
void SeekTo(double fraction) {
    const double total = g_compiledActive ? g_compiled.durationMs : g_chart.durationMs;
    const double ms = std::clamp(fraction, 0.0, 1.0) * total;
    if (!g_player.Active()) {
        if (!StartPlay()) {
            return;
        }
        g_player.Pause();
        g_player.Seek(ms);
        SetStatus(L"已定位，点「继续」从这里播。");
    } else {
        g_player.Seek(ms);
        SetStatus(g_player.Paused() ? L"已定位（暂停中）。" : L"已跳到这里。");
    }
    RefreshButtons();
    RefreshInfo(true);
}

void ApplySpeed(double scale) {
    g_speedScale = scale;
    g_player.SetSpeedScale(scale);
    if (g_speedEdit && !g_speedTyping) {
        wchar_t buf[32] = {0};
        swprintf_s(buf, L"%.2f", scale);
        SetWindowTextW(g_speedEdit, buf);
    }
    if (g_speedBar) {
        SendMessageW(g_speedBar, TBM_SETPOS, TRUE,
                     static_cast<LPARAM>(static_cast<int>(scale * 100.0 + 0.5)));
    }
    RefreshInfo(true);
}

double TotalDurationMs() {
    return g_compiledActive ? g_compiled.durationMs : g_chart.durationMs;
}

// Typed "2.5" in the speed box: accept 0.25x .. 4.00x, snap the slider with it.
void CommitSpeedEdit() {
    if (!g_speedEdit) {
        return;
    }
    wchar_t buf[64] = {0};
    GetWindowTextW(g_speedEdit, buf, 64);
    wchar_t* end = nullptr;
    const double v = wcstod(buf, &end);
    while (end && *end && iswspace(*end)) {
        ++end;
    }
    const bool ok = end != buf && end && *end == L'\0' && v > 0.0;
    const double scale = ok ? std::clamp(v, 0.25, 4.0) : g_speedScale;
    ApplySpeed(scale);
    wchar_t shown[32] = {0};
    swprintf_s(shown, L"%.2f", scale);
    SetWindowTextW(g_speedEdit, shown);
    if (!ok) {
        SetStatus(L"倍速要填 0.25 到 4 之间的数字。");
    } else if (v > 4.0 || v < 0.25) {
        wchar_t msg[160] = {0};
        swprintf_s(msg, L"倍速只支持 0.25x ~ 4.00x，已按 %.2fx 播放。", scale);
        SetStatus(msg);
    } else {
        wchar_t msg[160] = {0};
        swprintf_s(msg, L"倍速改为 %.2fx。", scale);
        SetStatus(msg);
    }
}

// Typed "3.4" in the progress box: jump to 3.4 s, same three-state seek rules
// as dragging the bar.
void CommitProgressEdit() {
    if (!g_progEdit) {
        return;
    }
    const double total = TotalDurationMs();
    wchar_t buf[64] = {0};
    GetWindowTextW(g_progEdit, buf, 64);
    wchar_t* end = nullptr;
    const double sec = wcstod(buf, &end);
    while (end && *end && iswspace(*end)) {
        ++end;
    }
    const bool ok = end != buf && end && (*end == L'\0') && sec >= 0.0;
    if (!ok) {
        wchar_t shown[32] = {0};
        swprintf_s(shown, L"%.2f", g_player.Active() ? g_player.PositionMs() / 1000.0 : 0.0);
        SetWindowTextW(g_progEdit, shown);
        SetStatus(L"进度要填秒数，例如 3.4。");
        return;
    }
    if (total <= 0.0) {
        SetStatus(L"先载入谱面，再输入进度。");
        return;
    }
    const double secClamped = std::clamp(sec, 0.0, total / 1000.0);
    SeekTo(secClamped * 1000.0 / total);
    if (sec > total / 1000.0) {
        wchar_t msg[160] = {0};
        swprintf_s(msg, L"谱面只有 %.2f s，已跳到结尾。", total / 1000.0);
        SetStatus(msg);
    }
    wchar_t shown[32] = {0};
    swprintf_s(shown, L"%.2f", g_player.Active() ? g_player.PositionMs() / 1000.0 : secClamped);
    SetWindowTextW(g_progEdit, shown);
}

void CommitEdit(int id) {
    if (id == kIdSpeedEdit) {
        CommitSpeedEdit();
    } else if (id == kIdProgEdit) {
        CommitProgressEdit();
    }
}

// Enter commits, Esc cancels, focus selects the whole number so typing replaces
// it. Plain window-proc chaining (not SetWindowSubclass) so it also works on
// systems where the comctl32 subclass helper is unavailable.
WNDPROC g_speedOldProc = nullptr;
WNDPROC g_progOldProc = nullptr;

LRESULT CALLBACK EditProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    const bool isSpeed = (hwnd == g_speedEdit);
    const int id = isSpeed ? kIdSpeedEdit : kIdProgEdit;
    WNDPROC old = isSpeed ? g_speedOldProc : g_progOldProc;

    switch (msg) {
    case WM_SETFOCUS:
        (isSpeed ? g_speedTyping : g_progTyping) = true;
        if (old) {
            CallWindowProcW(old, hwnd, msg, wp, lp);
        }
        SendMessageW(hwnd, EM_SETSEL, 0, -1);
        return 0;
    case WM_KILLFOCUS:
        (isSpeed ? g_speedTyping : g_progTyping) = false;
        if (old) {
            CallWindowProcW(old, hwnd, msg, wp, lp);
        }
        RefreshInfo(true);   // discard uncommitted text, show the live value again
        return 0;
    case WM_KEYDOWN:
        if (wp == VK_RETURN) {
            CommitEdit(id);
            SendMessageW(hwnd, EM_SETSEL, 0, -1);
            return 0;
        }
        if (wp == VK_ESCAPE) {
            if (isSpeed) {
                g_speedTyping = false;
            } else {
                g_progTyping = false;
            }
            RefreshInfo(true);
            SetFocus(g_hwnd);
            return 0;
        }
        break;
    case WM_CHAR:
        if (wp == L'\r' || wp == L'\n' || wp == 27) {
            return 0;   // no ding for Enter / Esc
        }
        break;
    case WM_GETDLGCODE:
        return DLGC_WANTALLKEYS;
    default:
        break;
    }
    return old ? CallWindowProcW(old, hwnd, msg, wp, lp) : DefWindowProcW(hwnd, msg, wp, lp);
}

void StopAllInternal() {
    StopPlay();
    SetStatus(L"已停止。");
}

// ---------------- target picker ----------------

LRESULT CALLBACK PickProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_LBUTTONDOWN: {
            POINT pt{ GET_X_LPARAM(lp), GET_Y_LPARAM(lp) };
            ShowWindow(hwnd, SW_HIDE);

            HWND hit = WindowFromPoint(pt);
            HWND root = hit ? GetAncestor(hit, GA_ROOT) : nullptr;
            if (root && root != g_hwnd && root != hwnd) {
                if (g_pendingBind >= 0) {
                    g_binds[g_pendingBind] = root;
                    g_unbound.erase(g_pendingBind);
                    g_self.erase(g_pendingBind);
                    wchar_t bindBuf[200] = {0};
                    swprintf_s(bindBuf, L"已把 %d 号窗口绑定到：%s", g_pendingBind,
                               WindowTitleOf(root).c_str());
                    SetStatus(bindBuf);
                    RefreshBindingList();
                    g_pendingBind = -1;
                } else {
                    g_target = root;
                    SetStatus(L"目标已选定：" + WindowTitleOf(root));
                }
            } else {
                SetStatus(L"选中的是本程序窗口，已忽略。");
            }
            DestroyWindow(hwnd);
            g_pick = nullptr;
            RefreshInfo(true);
            return 0;
        }

        case WM_RBUTTONDOWN:
            DestroyWindow(hwnd);
            g_pick = nullptr;
            SetStatus(L"已取消选择。");
            return 0;

        case WM_KEYDOWN:
            if (wp == VK_ESCAPE) {
                DestroyWindow(hwnd);
                g_pick = nullptr;
                SetStatus(L"已取消选择。");
            }
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void StartPick();

// Binds the index picked in the panel list (or the first empty one when the
// list has no selection).
void StartBind() {
    if (!g_compiledActive && g_chart.Empty()) {
        SetStatus(L"先载入一个谱面，才知道要绑几个窗口。");
        return;
    }
    const int picked = SelectedBindIndex();
    if (picked >= 0) {
        g_pendingBind = picked;
        StartPick();
        return;
    }
    const std::vector<wmove::WindowTarget> targets = CollectTargets();
    for (const wmove::WindowTarget& t : targets) {
        if (!t.hwnd) {
            g_pendingBind = t.index;
            StartPick();
            return;
        }
    }
    SetStatus(L"谱面需要的窗口都已经绑好了，在上面的列表里选一个再点「绑定选中」。");
}

// Leaves the selected index without a window: its moves are parsed but never shown.
void UnbindSelected() {
    const int picked = SelectedBindIndex();
    if (picked < 0) {
        SetStatus(L"先在列表里选一个窗口编号。");
        return;
    }
    g_binds.erase(picked);
    g_self.erase(picked);
    g_unbound.insert(picked);
    wchar_t buf[200] = {0};
    swprintf_s(buf, L"%d 号已解绑：它是空窗口，动作会照常解析但不会显示。", picked);
    SetStatus(buf);
    RefreshBindingList();
}

// The player spawns its own stage window for the selected index instead of
// borrowing one from the desktop.
void SpawnSelected() {
    const int picked = SelectedBindIndex();
    if (picked < 0) {
        SetStatus(L"先在列表里选一个窗口编号。");
        return;
    }
    g_binds.erase(picked);
    g_unbound.erase(picked);
    g_self.insert(picked);
    wchar_t buf[220] = {0};
    swprintf_s(buf, L"%d 号改为「自行生成」：播放时程序会自己开一个窗口来演。", picked);
    SetStatus(buf);
    RefreshBindingList();
    RefreshInfo(true);
}

void StartPick() {
    if (g_pick) {
        return;
    }

    HINSTANCE inst = GetModuleHandleW(nullptr);
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = PickProc;
    wc.hInstance = inst;
    wc.hCursor = LoadCursor(nullptr, IDC_CROSS);
    wc.lpszClassName = kPickClass;
    RegisterClassExW(&wc);

    const wmove::platform::Rect vs = wmove::platform::VirtualScreenRect();
    g_pick = CreateWindowExW(WS_EX_LAYERED | WS_EX_TOPMOST | WS_EX_TOOLWINDOW,
                             kPickClass, L"pick", WS_POPUP,
                             vs.left, vs.top, vs.right - vs.left, vs.bottom - vs.top,
                             nullptr, nullptr, inst, nullptr);
    if (!g_pick) {
        SetStatus(RunCode(L"RUN2001", L"无法进入选择模式（覆盖全屏的取点窗口建不出来）。"));
        return;
    }
    SetLayeredWindowAttributes(g_pick, 0, 120, LWA_ALPHA);
    ShowWindow(g_pick, SW_SHOW);
    SetForegroundWindow(g_pick);
    SetFocus(g_pick);
    if (g_pendingBind >= 0) {
        wchar_t bindBuf[200] = {0};
        swprintf_s(bindBuf, L"绑定模式：点任意窗口绑给 %d 号，右键或 Esc 取消。", g_pendingBind);
        SetStatus(bindBuf);
    } else {
        SetStatus(L"选择模式：点任意窗口设为目标，右键或 Esc 取消。");
    }
}

// ---------------- panel ----------------

void CreateControls(HWND parent) {
    HINSTANCE inst = GetModuleHandleW(nullptr);

    auto make = [&](const wchar_t* cls, const wchar_t* text, DWORD style,
                    int x, int y, int w, int h, int id) {
        HWND c = CreateWindowExW(0, cls, text, WS_CHILD | WS_VISIBLE | style,
                                 x, y, w, h, parent,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(id)),
                                 inst, nullptr);
        SendMessageW(c, WM_SETFONT, reinterpret_cast<WPARAM>(g_font), TRUE);
        return c;
    };

    // The panel is 720 wide now: the left column keeps the buttons, everything
    // below them gets the full width, because that is where the two things worth
    // reading live -- the window list and the message box.
    g_btnLoad   = make(L"BUTTON", L"载入谱面…", BS_PUSHBUTTON, 16, 14, 200, 30, kIdLoad);
    g_btnReload = make(L"BUTTON", L"重新载入并播放", BS_PUSHBUTTON, 16, 48, 200, 30, kIdReload);
    g_btnPlay   = make(L"BUTTON", L"播放", BS_PUSHBUTTON, 16, 96, 200, 30, kIdPlay);
    g_btnCompile = make(L"BUTTON", L"编译为 .wmb", BS_PUSHBUTTON, 16, 130, 200, 30,
                        kIdCompile);
    g_lblProgress = make(L"STATIC", L"进度：-- / --", SS_LEFT, 16, 168, 200, 18, 0);
    g_progBar = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
                                WS_CHILD | WS_VISIBLE | TBS_AUTOTICKS | TBS_HORZ,
                                16, 188, 200, 26, parent,
                                reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdProgress)),
                                inst, nullptr);
    SendMessageW(g_progBar, TBM_SETRANGE, TRUE, MAKELPARAM(0, 1000));
    SendMessageW(g_progBar, TBM_SETTICFREQ, 100, 0);
    SendMessageW(g_progBar, TBM_SETPOS, TRUE, 0);

    g_progEdit = make(L"EDIT", L"0.00", ES_LEFT | ES_AUTOHSCROLL | WS_TABSTOP,
                      232, 190, 120, 24, kIdProgEdit);
    g_progOldProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(g_progEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditProc)));
    g_lblProgUnit = make(L"STATIC", L"秒", SS_LEFT, 358, 196, 24, 18, 0);

    g_lblSpeed = make(L"STATIC", L"倍速", SS_LEFT, 16, 230, 40, 20, 0);
    g_speedEdit = make(L"EDIT", L"1.00", ES_LEFT | ES_AUTOHSCROLL | WS_TABSTOP,
                       58, 227, 64, 24, kIdSpeedEdit);
    g_speedOldProc = reinterpret_cast<WNDPROC>(
        SetWindowLongPtrW(g_speedEdit, GWLP_WNDPROC, reinterpret_cast<LONG_PTR>(EditProc)));
    make(L"STATIC", L"x　0.25 ~ 4.00", SS_LEFT, 128, 230, 150, 18, 0);
    g_speedBar = CreateWindowExW(0, TRACKBAR_CLASSW, L"",
                                 WS_CHILD | WS_VISIBLE | TBS_AUTOTICKS | TBS_HORZ,
                                 16, 254, 688, 30, parent,
                                 reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdSpeed)),
                                 inst, nullptr);
    SendMessageW(g_speedBar, TBM_SETRANGE, TRUE, MAKELPARAM(25, 400));
    SendMessageW(g_speedBar, TBM_SETPOS, TRUE, 100);
    SendMessageW(g_speedBar, TBM_SETTICFREQ, 25, 0);

    // Windows list: a list box, not a combo box. A combo box shows one row and
    // hides the rest behind a click; when eight windows are bound, seeing all of
    // them at once is the whole point.
    make(L"STATIC", L"窗口列表（1→ 表示谱面里的编号）", SS_LEFT, 16, 292, 400, 18, 0);
    g_list = CreateWindowExW(WS_EX_CLIENTEDGE, L"LISTBOX", L"",
                             WS_CHILD | WS_VISIBLE | WS_VSCROLL | LBS_NOTIFY |
                                 LBS_NOINTEGRALHEIGHT,
                             16, 312, 688, 168, parent,
                             reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdList)),
                             inst, nullptr);
    SendMessageW(g_list, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontBig), TRUE);

    g_btnBind   = make(L"BUTTON", L"绑定选中…", BS_PUSHBUTTON, 16, 490, 150, 30, kIdBind);
    g_btnUnbind = make(L"BUTTON", L"解绑选中", BS_PUSHBUTTON, 174, 490, 150, 30, kIdUnbind);
    g_btnSpawn  = make(L"BUTTON", L"自行生成", BS_PUSHBUTTON, 332, 490, 172, 30, kIdSpawn);

    g_info = make(L"STATIC", L"", SS_LEFT, 232, 12, 472, 160, 0);

    // Message box: an edit control, so a rendered diagnostic keeps its line
    // breaks, can be selected and copied, and scrolls when it is longer than the
    // box. A static control could only clip.
    make(L"STATIC", L"信息 / 报错", SS_LEFT, 16, 530, 200, 18, 0);
    g_status = CreateWindowExW(WS_EX_CLIENTEDGE, L"EDIT",
                               L"把 .wmc 谱面拖进这个窗口，或点「载入谱面…」。",
                               WS_CHILD | WS_VISIBLE | ES_MULTILINE | ES_READONLY |
                                   ES_AUTOVSCROLL | WS_VSCROLL | WS_TABSTOP,
                               16, 550, 688, 124, parent,
                               reinterpret_cast<HMENU>(static_cast<INT_PTR>(kIdStatus)),
                               inst, nullptr);
    SendMessageW(g_status, WM_SETFONT, reinterpret_cast<WPARAM>(g_fontBig), TRUE);
}

LRESULT CALLBACK MainProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
        case WM_CREATE:
            CreateControls(hwnd);
            DragAcceptFiles(hwnd, TRUE);
            RefreshInfo(true);
            RefreshButtons();
            return 0;

        case WM_DROPFILES:
            HandleDroppedFiles(reinterpret_cast<HDROP>(wp));
            return 0;

        case WM_COMMAND:
            switch (LOWORD(wp)) {
                case kIdLoad:
                    OpenChartDialog();
                    return 0;
                case kIdReload:
                    ReloadChart();
                    return 0;
                case kIdPlay:
                    TogglePlay();
                    return 0;
                case kIdStop:
                    StopAllInternal();
                    return 0;
                case kIdCompile:
                    CompileCurrent();
                    return 0;
                case kIdBind:
                    StartBind();
                    return 0;
                case kIdUnbind:
                    UnbindSelected();
                    return 0;
                case kIdSpawn:
                    SpawnSelected();
                    return 0;
                default:
                    break;
            }
            break;

        case WM_HSCROLL:
            if (reinterpret_cast<HWND>(lp) == g_progBar) {
                const int code = LOWORD(wp);
                if (code == TB_THUMBTRACK) {
                    g_scrubbing = true;
                } else if (code == TB_ENDTRACK) {
                    g_scrubbing = false;
                }
                const int pos = static_cast<int>(SendMessageW(g_progBar, TBM_GETPOS, 0, 0));
                SeekTo(static_cast<double>(pos) / 1000.0);
                return 0;
            }
            if (reinterpret_cast<HWND>(lp) == g_speedBar) {
                const int pos = static_cast<int>(SendMessageW(g_speedBar, TBM_GETPOS, 0, 0));
                ApplySpeed(static_cast<double>(pos) / 100.0);
            }
            return 0;

        case WM_CLOSE:
            PostQuitMessage(0);
            return 0;

        default:
            break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

} // namespace

void SetSpeedScale(double scale) { ApplySpeed(scale); }

bool LoadChart(const std::wstring& path, bool playNow) {
    return LoadChartFromFile(path, playNow);
}

void StopAll() { StopAllInternal(); }

bool Init(HINSTANCE instance) {
    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_BAR_CLASSES | ICC_STANDARD_CLASSES;
    InitCommonControlsEx(&icc);

    g_font = reinterpret_cast<HFONT>(GetStockObject(DEFAULT_GUI_FONT));

    // One size up for the two things people actually read: the windows list and
    // the message box. Falls back to the stock font when the face is missing.
    g_fontBig = CreateFontW(-16, 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
                            DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS,
                            CLEARTYPE_QUALITY, DEFAULT_PITCH | FF_DONTCARE,
                            L"Microsoft YaHei UI");
    if (g_fontBig == nullptr) {
        g_fontBig = g_font;
    }

    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.lpfnWndProc = MainProc;
    wc.hInstance = instance;
    wc.hCursor = LoadCursor(nullptr, IDC_ARROW);
    wc.hbrBackground = reinterpret_cast<HBRUSH>(COLOR_BTNFACE + 1);
    wc.lpszClassName = kPanelClass;
    RegisterClassExW(&wc);

    RECT want{ 0, 0, 720, 690 };
    AdjustWindowRectEx(&want, WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                       FALSE, 0);

    // Centred in the work area instead of CW_USEDEFAULT: the panel is 690 tall now,
    // and a cascaded window would hang off the bottom of a 1080p screen.
    RECT work{ 0, 0, 1280, 800 };
    SystemParametersInfoW(SPI_GETWORKAREA, 0, &work, 0);
    const int winW = want.right - want.left;
    const int winH = want.bottom - want.top;
    int winX = work.left + (work.right - work.left - winW) / 2;
    int winY = work.top + (work.bottom - work.top - winH) / 2;
    if (winX < work.left) {
        winX = work.left;
    }
    if (winY < work.top) {
        winY = work.top;
    }

    g_hwnd = CreateWindowExW(0, kPanelClass, L"WindowsMove",
                             WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX,
                             winX, winY, winW, winH,
                             nullptr, nullptr, instance, nullptr);
    if (!g_hwnd) {
        return false;
    }

    ShowWindow(g_hwnd, SW_SHOW);
    UpdateWindow(g_hwnd);
    return true;
}

void Shutdown() {
    g_player.Stop();
    if (g_pick) {
        DestroyWindow(g_pick);
        g_pick = nullptr;
    }
    if (g_hwnd) {
        DragAcceptFiles(g_hwnd, FALSE);
        DestroyWindow(g_hwnd);
        g_hwnd = nullptr;
    }
    if (g_fontBig != nullptr && g_fontBig != g_font) {
        DeleteObject(g_fontBig);
    }
    g_fontBig = nullptr;
}

HWND Window() { return g_hwnd; }

bool Playing() { return g_player.Active(); }

void FrameTick() {
    if (!g_player.Active()) {
        return;
    }

    g_player.Tick();
    ++g_frames;

    const ULONGLONG now = GetTickCount64();
    const ULONGLONG span = now - g_fpsSince;
    if (span >= 1000) {
        g_fps = static_cast<double>(g_frames) * 1000.0 / static_cast<double>(span);
        g_frames = 0;
        g_fpsSince = now;
    }

    if (!g_player.Active()) {
        // Stopping by itself is either the natural end or the cursor refusing to
        // go on; the player keeps the reason, so the panel can say which.
        if (!g_player.RuntimeError().empty()) {
            SetStatus(g_player.RuntimeError());
        } else {
            SetStatus(L"谱面播放完成，窗口停在最后一帧。");
        }
        RefreshButtons();
    }
    RefreshInfo(false);
}

void OnHotkey(int hotkeyId) {
    if (hotkeyId == kQuit) {
        PostQuitMessage(0);
        return;
    }
    if (hotkeyId == kReload) {
        ReloadChart();
        return;
    }
    if (hotkeyId == kPlayToggle) {
        TogglePlay();
        return;
    }
    if (hotkeyId == kStopAll) {
        StopAllInternal();
        return;
    }

    HWND target = GetForegroundWindow();
    if (!target) {
        return;
    }
    switch (hotkeyId) {
        case kSnapLeft:
            (void)wmove::platform::SnapToSide(wmove::platform::FromNativeHandle(target), 0);
            break;
        case kSnapRight:
            (void)wmove::platform::SnapToSide(wmove::platform::FromNativeHandle(target), 1);
            break;
        case kMaximize:
            (void)wmove::platform::ToggleMaximize(wmove::platform::FromNativeHandle(target));
            break;
        case kCenter:
            (void)wmove::platform::CenterOnMonitor(wmove::platform::FromNativeHandle(target));
            break;
        case kNextMonitor:
            (void)wmove::platform::MoveToAdjacentMonitor(wmove::platform::FromNativeHandle(target), +1);
            break;
        default:
            if (hotkeyId >= kMonitorBase && hotkeyId < kMonitorBase + 9) {
                (void)wmove::platform::MoveToMonitorIndex(wmove::platform::FromNativeHandle(target), hotkeyId - kMonitorBase + 1);
            }
            break;
    }
}

} // namespace app


