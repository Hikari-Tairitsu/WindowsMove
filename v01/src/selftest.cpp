#include "selftest.h"

#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "compile.h"
#include "diag.h"
#include "pipeline.h"
#include "player.h"
#include "wmb.h"

namespace {

// 一行断言：|got - want| <= 容差
struct Tally {
    int pass = 0;
    int fail = 0;

    void near(const char* name, double got, double want) {
        const double tol = 1e-9 * (1.0 + std::fabs(want));
        if (std::fabs(got - want) <= tol) {
            ++pass;
            std::printf("  ok    %-46s %g\n", name, got);
        } else {
            ++fail;
            std::printf("  FAIL  %-46s got %g, want %g\n", name, got, want);
        }
    }

    void truth(const char* name, bool cond) {
        if (cond) {
            ++pass;
            std::printf("  ok    %s\n", name);
        } else {
            ++fail;
            std::printf("  FAIL  %s\n", name);
        }
    }
};

const wm::Track* findTrack(const wm::Program& prog, const std::string& path) {
    for (const wm::Track& t : prog.tracks) {
        if (t.pathText == path) return &t;
    }
    return nullptr;
}

// 取样表里某个参数的值；没有就是 NaN
double sample(const wm::Program& prog, double t, const std::string& path) {
    for (const auto& kv : wm::sampleAt(prog, t)) {
        if (kv.first == path) return kv.second;
    }
    return std::nan("");
}

bool hasCode(const std::vector<wm::Diag>& diags, int code) {
    for (const wm::Diag& d : diags) {
        if (d.code == code) return true;
    }
    return false;
}

std::string tempPath() {
    char* dir = nullptr;
    size_t len = 0;
    if (_dupenv_s(&dir, &len, "TEMP") != 0 || dir == nullptr) {
        return "wm01-selftest.wmb";
    }
    std::string base(dir);
    std::free(dir);
    if (base.empty()) base = ".";
    return base + "\\wm01-selftest.wmb";
}

} // namespace

namespace wm {

int runSelfTest(const SymTable& kernel) {
    Tally t;

    // ---- 1. 时刻：单位后缀、clock 的单位、一条换算式 ----
    std::printf("[1] time\n");
    {
        const Loaded L = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0.2, 0.8, 0))
  attachComponent(window, size:(300, 400), displayOffset:(-150, -200, 0))
}
generateObject(metro){
  attachComponent(clock, bpm:150)
}
generateObject(bare){
  attachComponent(transformer)
}
begin
animate(0ms, 8b, from:0, to:1) => card.transformer.position.x
<clock:metro> animate(0ms, 8b, from:0, to:1) => card.transformer.position.y
animate(0ms, 1.5s, from:0, to:1) => card.window.size.height
bindWindow(500ms, "wm01test", fuzzy:true) => card.window
selfGenerate(2s) => card.window
)A", "selftest:units", kernel);

        t.truth("chart A compiles clean", errorCount(L.diags) == 0);
        const Track* tx = findTrack(L.prog, "card.transformer.position.x");
        const Track* ty = findTrack(L.prog, "card.transformer.position.y");
        const Track* th = findTrack(L.prog, "card.window.size.height");
        t.truth("x track exists", tx != nullptr);
        t.truth("y track exists", ty != nullptr);
        t.truth("height track exists", th != nullptr);
        if (tx != nullptr) {
            t.near("global clock 120bpm: 8b -> 4000ms", tx->end - tx->start, 4000.0);
        }
        if (ty != nullptr) {
            t.near("<clock:metro> 150bpm: 8b -> 3200ms", ty->end - ty->start, 3200.0);
        }
        if (th != nullptr) {
            t.near("1.5s -> 1500ms", th->end - th->start, 1500.0);
            t.near("from-to halfway", trackValue(*th, 750.0), 0.5);
        }
        t.near("events = tracks", static_cast<double>(L.prog.events.size()),
               static_cast<double>(L.prog.tracks.size()));
        // 窗口左上角 = position + displayOffset：偏移是 attach 时给的像素，不是比例
        t.near("displayOffset.x from the chart", sample(L.prog, 0.0, "card.window.displayOffset.x"), -150.0);
        t.near("displayOffset.y from the chart", sample(L.prog, 0.0, "card.window.displayOffset.y"), -200.0);
        t.near("displayOffset.z defaults to 0", sample(L.prog, 0.0, "card.window.displayOffset.z"), 0.0);
        // 没写 position 就取 (0,0,0)：左上角贴屏幕左上角，不再默认落在屏幕正中
        t.near("position.x defaults to 0", sample(L.prog, 0.0, "bare.transformer.position.x"), 0.0);
        t.near("position.y defaults to 0", sample(L.prog, 0.0, "bare.transformer.position.y"), 0.0);
    }

    // ---- 1b. 窗口怎么活：三条动词进 wops 表，不占轨道 ----
    std::printf("[1b] window ops\n");
    {
        const Loaded L = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0.2, 0.8, 0))
  attachComponent(window, size:(300, 400))
}
generateObject(hint){
  attachComponent(window, targetTitle:"wm01test")
}
generateObject(mute){
  attachComponent(window, ifBind:true, targetTitle:"命令行")
}
begin
bindWindow(500ms, "wm01test", fuzzy:true) => card.window
selfGenerate(2s) => card.window
unbindWindow(3s) => card.window
)A", "selftest:wops", kernel);

        t.truth("chart E compiles clean", errorCount(L.diags) == 0);
        // attach 时给了 targetTitle 就等于 0 时刻精确绑定；三处加起来 5 条
        t.near("window ops counted", static_cast<double>(L.prog.wops.size()), 5.0);
        if (L.prog.wops.size() == 5) {
            const wm::WindowOp& hint = L.prog.wops[0];
            t.truth("targetTitle at attach binds at 0, exact",
                    hint.kind == wm::WinOpKind::bind && hint.time == 0.0 && !hint.fuzzy &&
                        hint.object == "hint" && hint.title == "wm01test");
            t.truth("ifBind:true with a title also binds",
                    L.prog.wops[1].object == "mute" && L.prog.wops[1].kind == wm::WinOpKind::bind);
            const wm::WindowOp& bind = L.prog.wops[2];
            t.truth("bindWindow keeps time, title, fuzzy",
                    bind.kind == wm::WinOpKind::bind && bind.time == 500.0 &&
                        bind.title == "wm01test" && bind.fuzzy && bind.object == "card");
            t.truth("selfGenerate is a spawn op",
                    L.prog.wops[3].kind == wm::WinOpKind::spawn && L.prog.wops[3].time == 2000.0);
            t.truth("unbindWindow is an unbind op",
                    L.prog.wops[4].kind == wm::WinOpKind::unbind && L.prog.wops[4].time == 3000.0);
        }
        // 窗口动词不产轨道：card 上只有 position 那两条，一条都不来自 wops
        t.near("window verbs make no tracks", static_cast<double>(L.prog.tracks.size()), 0.0);
        t.near("wops stretch the play length", programDuration(L.prog), 3000.0);
    }

    // ---- 2. 表达式：t / u、平移、夹取、到点就改 ----
    std::printf("[2] expressions\n");
    {
        const Loaded L = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0.5, 0.5, 0))
  attachComponent(window, size:(480, 640))
}
begin
animate(0ms, 1000ms, expr:$cubicout(u)$) => card.transformer.position.x
animate(0ms, 1000ms, expr:$sinein(u)$0.25) => card.transformer.position.y
animate(0ms, 1000ms, expr:$t$100) => card.transformer.position.z
animate(0ms, 1000ms, from:0, to:10) => card.window.size.height
card.window.size.width =()= 500ms 300
)A", "selftest:expr", kernel);

        t.truth("chart B compiles clean", errorCount(L.diags) == 0);
        const Track* tx = findTrack(L.prog, "card.transformer.position.x");
        const Track* ty = findTrack(L.prog, "card.transformer.position.y");
        const Track* tz = findTrack(L.prog, "card.transformer.position.z");
        t.truth("x/y/z tracks exist", tx != nullptr && ty != nullptr && tz != nullptr);

        if (tx != nullptr) {
            t.near("cubicout(u) at u=0", trackValue(*tx, 0.0), 0.0);
            t.near("cubicout(u) at u=0.5", trackValue(*tx, 500.0), 0.875);
            t.near("cubicout(u) at u=1", trackValue(*tx, 1000.0), 1.0);
            t.near("cubicout past the end holds", trackValue(*tx, 2000.0), 1.0);
        }
        if (ty != nullptr) {
            // u=0.25 平移 0.25 -> 0.5；sinein(0.5) = 1 - cos(π/4) = 0.292893
            t.near("$sinein(u)$0.25 at t=250", trackValue(*ty, 250.0),
                   1.0 - std::cos(0.5 * 3.14159265358979323846 / 2.0));
            // 不平移的话是 sinein(0.25) = 0.076120，与上面那个值不同
            t.truth("the shift moved the argument, not the result",
                    std::fabs(trackValue(*ty, 250.0) - 0.076120) > 0.1);
            // u 夹到 1：1.25 也算 1
            t.near("shifted u clamps at 1", trackValue(*ty, 1000.0), 1.0);
        }
        if (tz != nullptr) {
            // $t$100 是 f(t+100)，不是 f(t)+100
            t.near("$t$100 at t=0 is 100", trackValue(*tz, 0.0), 100.0);
            t.near("$t$100 at t=400 is 500", trackValue(*tz, 400.0), 500.0);
        }
        t.near("set applies at its time", sample(L.prog, 500.0, "card.window.size.width"), 300.0);
        t.near("set does not reach back", sample(L.prog, 400.0, "card.window.size.width"), 640.0);
        t.near("init from attach is kept", sample(L.prog, 0.0, "card.window.size.width"), 640.0);
    }

    // ---- 3. 该报的错要报出来 ----
    std::printf("[3] diagnostics\n");
    {
        const Loaded both = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0.5, 0.5, 0))
}
begin
animate(0ms, 1s, from:0, to:1, expr:$u$) => card.transformer.position.x
)A", "selftest:both", kernel);
        t.truth("expr + from/to is WM2059", hasCode(both.diags, 2059));

        const Loaded nobegin = loadSource("generateObject(a){\n}\n", "selftest:begin", kernel);
        t.truth("no begin is WM2001", hasCode(nobegin.diags, 2001));

        const Loaded unknown = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0.5, 0.5, 0))
}
begin
animate(0ms, 1s, expr:$nosuchfunc(u)$) => card.transformer.position.x
)A", "selftest:func", kernel);
        t.truth("unknown function is WM1050", hasCode(unknown.diags, 1050));

        const Loaded wrongTarget = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
bindWindow(0ms, "x") => card.transformer
)A", "selftest:target", kernel);
        t.truth("binding a non-window is WM2063", hasCode(wrongTarget.diags, 2063));

        const Loaded noTitle = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window, ifBind:true)
}
begin
)A", "selftest:notitle", kernel);
        t.truth("ifBind without targetTitle is WM2064", hasCode(noTitle.diags, 2064));

        const Loaded contradict = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window, ifBind:false, targetTitle:"x")
}
begin
)A", "selftest:contradict", kernel);
        t.truth("targetTitle with ifBind:false is WM2065", hasCode(contradict.diags, 2065));

        // 位置参数按位置读：第一个是时间，写个字符串进去就是"时间必须是数"
        const Loaded titleFirst = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window)
}
begin
bindWindow("x") => card.window
)A", "selftest:notime", kernel);
        t.truth("a title in the time slot is WM2062", hasCode(titleFirst.diags, 2062));

        const Loaded noTitleAgain = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window)
}
begin
bindWindow(0ms, fuzzy:true) => card.window
)A", "selftest:notitle2", kernel);
        t.truth("bindWindow without a title is WM2066", hasCode(noTitleAgain.diags, 2066));
    }

    // ---- 4. .wmb 写出去再读回来，数值不许变 ----
    std::printf("[4] wmb round trip\n");
    {
        const Loaded L = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0.5, 0.5, 0))
  attachComponent(window, size:(480, 640))
}
begin
animate(0ms, 1000ms, expr:$cubicout(u)$) => card.transformer.position.x
animate(0ms, 1000ms, from:0, to:10) => card.window.size.height
card.window.size.width =()= 500ms 300
bindWindow(700ms, "wm01test", fuzzy:true) => card.window
)A", "selftest:wmb", kernel);
        t.truth("chart D compiles clean", errorCount(L.diags) == 0);

        std::vector<Diag> wdiags;
        const std::string path = tempPath();
        const bool wrote = writeWmb(path, L.prog, wdiags);
        t.truth("writeWmb succeeds", wrote && errorCount(wdiags) == 0);

        if (wrote) {
            Program back;
            std::vector<Diag> rdiags;
            const bool read = readWmb(path, kernel, back, rdiags);
            t.truth("readWmb succeeds", read && errorCount(rdiags) == 0);
            if (read) {
                t.near("tracks survive", static_cast<double>(back.tracks.size()),
                       static_cast<double>(L.prog.tracks.size()));
                t.near("events survive", static_cast<double>(back.events.size()),
                       static_cast<double>(L.prog.events.size()));
                t.near("inits survive", static_cast<double>(back.inits.size()),
                       static_cast<double>(L.prog.inits.size()));
                bool initsSame = back.inits.size() == L.prog.inits.size();
                if (initsSame) {
                    for (size_t i = 0; i < back.inits.size(); ++i) {
                        const InitEntry& a = L.prog.inits[i];
                        const InitEntry& b = back.inits[i];
                        if (a.path != b.path || a.value != b.value || a.fromChart != b.fromChart) {
                            initsSame = false;
                            break;
                        }
                    }
                }
                // --compile 与 --dump 要一字不差，靠的就是 fromChart 也存进了文件
                t.truth("init entries match field by field", initsSame);
                t.near("window ops survive", static_cast<double>(back.wops.size()),
                       static_cast<double>(L.prog.wops.size()));
                bool opsSame = back.wops.size() == L.prog.wops.size();
                if (opsSame) {
                    for (size_t i = 0; i < back.wops.size(); ++i) {
                        const WindowOp& a = L.prog.wops[i];
                        const WindowOp& b = back.wops[i];
                        if (a.time != b.time || a.kind != b.kind || a.object != b.object ||
                            a.title != b.title || a.fuzzy != b.fuzzy) {
                            opsSame = false;
                            break;
                        }
                    }
                }
                t.truth("window op fields match field by field", opsSame);
                const double times[4] = {0.0, 400.0, 500.0, 1000.0};
                for (double at : times) {
                    const auto a = sampleAt(L.prog, at);
                    const auto b = sampleAt(back, at);
                    bool same = (a.size() == b.size());
                    if (same) {
                        for (size_t i = 0; i < a.size(); ++i) {
                            if (a[i].first != b[i].first || a[i].second != b[i].second) {
                                same = false;
                                break;
                            }
                        }
                    }
                    char name[64];
                    std::snprintf(name, sizeof name, "same values at %gms", at);
                    t.truth(name, same);
                }
            }
            std::remove(path.c_str());
        }
    }

    // ---- 5. 同一份谱面编译两次，结果必须一样 ----
    std::printf("[5] determinism\n");
    {
        const char* src = R"A(
#lang 1
generateObject(a){
  attachComponent(transformer, position:(0.1, 0.2, 0))
}
begin
animate(0ms, 500ms, from:0, to:1) => a.transformer.position.x
animate(500ms, 1s, from:1, to:0) => a.transformer.position.x
)A";
        const Loaded one = loadSource(src, "selftest:det", kernel);
        const Loaded two = loadSource(src, "selftest:det", kernel);
        bool same = one.prog.tracks.size() == two.prog.tracks.size();
        if (same) {
            for (size_t i = 0; i < one.prog.tracks.size(); ++i) {
                const Track& x = one.prog.tracks[i];
                const Track& y = two.prog.tracks[i];
                if (x.pathText != y.pathText || x.start != y.start || x.end != y.end ||
                    x.kind != y.kind || x.from != y.from || x.to != y.to) {
                    same = false;
                    break;
                }
            }
        }
        t.truth("two compiles agree", same);
        t.near("two tracks, one parameter", static_cast<double>(one.prog.tracks.size()), 2.0);
        t.near("the second track wins at 600ms",
               sample(one.prog, 600.0, "a.transformer.position.x"), 0.8);
    }

    std::printf("\n%d passed, %d failed\n", t.pass, t.fail);
    return t.fail;
}

} // namespace wm