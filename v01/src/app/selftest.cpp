#include "selftest.h"

#include <cmath>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "buffer.h"
#include "diag.h"
#include "emit.h"
#include "modifier.h"
#include "pipeline.h"
#include "pronouns.h"
#include "render.h"
#include "seeds.h"
#include "wmb.h"
#include "wma.h"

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

// 取样表里某个参数的值；没有（或不是数）就是 NaN
double sample(const wm::Program& prog, double t, const std::string& path) {
    return wm::numAt(wm::sampleAt(prog, t), path, std::nan(""));
}

// 取样表里某个参数的类型化值
wm::Val valOf(const wm::Program& prog, double t, const std::string& path) {
    const wm::Frame frame = wm::sampleAt(prog, t);
    const wm::Val* v = wm::valAt(frame, path);
    return v ? *v : wm::Val{};
}

bool hasCode(const std::vector<wm::Diag>& diags, int code) {
    for (const wm::Diag& d : diags) {
        if (d.code == code) return true;
    }
    return false;
}

int countLevel(const std::vector<wm::Diag>& diags, wm::Level level) {
    int n = 0;
    for (const wm::Diag& d : diags) {
        if (d.level == level) ++n;
    }
    return n;
}

int countKind(const wm::Program& prog, wm::EventKind kind) {
    int n = 0;
    for (const wm::Event& e : prog.events) {
        if (e.kind == kind) ++n;
    }
    return n;
}

bool sameEvent(const wm::Event& a, const wm::Event& b) {
    return a.time == b.time && a.kind == b.kind && a.track == b.track && a.path == b.path &&
           wm::sameVal(a.value, b.value) && a.object == b.object;
}

std::string tempPathOf(const char* name) {
    char* dir = nullptr;
    size_t len = 0;
    if (_dupenv_s(&dir, &len, "TEMP") != 0 || dir == nullptr) {
        return std::string(name);
    }
    std::string base(dir);
    std::free(dir);
    if (base.empty()) base = ".";
    return base + "\\" + name;
}

std::string tempPath() {
    return tempPathOf("wm01-selftest.wmb");
}

// ---- 自测用的修饰词代理（两段式的样板，docs/FEATURES.md）----
//
// 读段只读、产段只产，中间只有捕获袋。这里的单位约定是自测自己的：
// `<aside:100ms>` 的值直接当毫秒数用（换算是功能侧的事，解析器不管）。

// 让位型：自己的值是个时刻，前置在那一刻写一条 set，收尾晚 200ms 再写一条
wm::Claim readAside(wm::ReadSurface&, const wm::Modifier& m, wm::DelegateCapture& cap) {
    if (!m.hasValue || m.value.kind != wm::VKind::number) return wm::Claim::declined;
    cap.value    = m.value;
    cap.hasValue = true;
    return wm::Claim::body;
}

void emitAsideBefore(wm::EmitSurface& es) {
    if (!es.cap.hasValue) return;
    wm::emitSet(es.prog, es.cap.value.num, "card.transformer.position.z", wm::numVal(0.25), es.stmt);
}

void emitAsideAfter(wm::EmitSurface& es) {
    if (!es.cap.hasValue) return;
    wm::emitSet(es.prog, es.cap.value.num + 200.0, "card.transformer.position.z",
                wm::numVal(0.75), es.stmt);
}

// 第二个让位型，写的是另一条参数：用来验"一句里挂两个代理时前后嵌套的次序"
wm::Claim readAside2(wm::ReadSurface& surf, const wm::Modifier& m, wm::DelegateCapture& cap) {
    return readAside(surf, m, cap);
}

void emitAside2Before(wm::EmitSurface& es) {
    if (!es.cap.hasValue) return;
    wm::emitSet(es.prog, es.cap.value.num, "card.transformer.position.y", wm::numVal(0.5), es.stmt);
}

void emitAside2After(wm::EmitSurface& es) {
    if (!es.cap.hasValue) return;
    wm::emitSet(es.prog, es.cap.value.num + 200.0, "card.transformer.position.y",
                wm::numVal(0.75), es.stmt);
}

// 全吃型：整句归它——吃一条路径、一个值，收口必须正好到行尾
wm::Claim readSink(wm::ReadSurface& surf, const wm::Modifier&, wm::DelegateCapture& cap) {
    std::vector<std::string> path;
    if (!surf.takePath(path)) return wm::Claim::declined;
    cap.path = path;
    wm::Value v;
    if (!surf.takeValue(v)) return wm::Claim::declined;
    cap.value    = v;
    cap.hasValue = true;
    return wm::Claim::whole;
}

void emitSinkAfter(wm::EmitSurface& es) {
    if (!es.cap.hasValue || es.cap.value.kind != wm::VKind::number) return;
    std::string path;
    for (size_t i = 0; i < es.cap.path.size(); ++i) {
        if (i) path.push_back('.');
        path += es.cap.path[i];
    }
    wm::emitSet(es.prog, 0.0, path, wm::numVal(es.cap.value.num), es.stmt);
}

// 不认领型：挂着代理却说"这句不归我" → WM2069
wm::Claim readRefuse(wm::ReadSurface&, const wm::Modifier&, wm::DelegateCapture&) {
    return wm::Claim::declined;
}

// 吃一半型：说"整句归我"却一个记号也没吃 → WM2069
wm::Claim readHalf(wm::ReadSurface& surf, const wm::Modifier&, wm::DelegateCapture&) {
    if (surf.atEnd()) return wm::Claim::declined;
    return wm::Claim::whole;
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
        // 一条轨道一个 track 事件；窗口那两件事另算，不占轨道的数
        t.near("one track event per track", static_cast<double>(countKind(L.prog, EventKind::track)),
               static_cast<double>(L.prog.tracks.size()));
        t.near("bindWindow writes three values", static_cast<double>(countKind(L.prog, EventKind::set)),
               3.0);
        t.near("selfGenerate writes one spawn", static_cast<double>(countKind(L.prog, EventKind::spawn)),
               1.0);
        // 窗口左上角 = position + displayOffset：偏移是 attach 时给的像素，不是比例
        t.near("displayOffset.x from the chart", sample(L.prog, 0.0, "card.window.displayOffset.x"), -150.0);
        t.near("displayOffset.y from the chart", sample(L.prog, 0.0, "card.window.displayOffset.y"), -200.0);
        t.near("displayOffset.z defaults to 0", sample(L.prog, 0.0, "card.window.displayOffset.z"), 0.0);
        // 没写 position 就取 (0,0,0)：左上角贴屏幕左上角，不再默认落在屏幕正中
        t.near("position.x defaults to 0", sample(L.prog, 0.0, "bare.transformer.position.x"), 0.0);
        t.near("position.y defaults to 0", sample(L.prog, 0.0, "bare.transformer.position.y"), 0.0);
    }

    // ---- 1b. 窗口怎么活：不是第四种事件，只是三个值的赋值 ----
    std::printf("[1b] window state is assignments\n");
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
)A", "selftest:winstate", kernel);

        t.truth("chart E compiles clean", errorCount(L.diags) == 0);
        t.near("window verbs make no tracks", static_cast<double>(L.prog.tracks.size()), 0.0);
        // bind 三条（标题、匹配方式、开关）+ unbind 一条
        t.near("set events: title, fuzzy, bind, unbind", static_cast<double>(countKind(L.prog, EventKind::set)), 4.0);
        t.near("one spawn", static_cast<double>(countKind(L.prog, EventKind::spawn)), 1.0);

        const wm::Event* first = nullptr;
        for (const wm::Event& e : L.prog.events) {
            if (e.kind == EventKind::set) { first = &e; break; }
        }
        bool orderOk = false;
        if (first != nullptr && L.prog.events.size() >= 3) {
            const wm::Event& a = *first;
            const wm::Event& b = L.prog.events[1];
            const wm::Event& c = L.prog.events[2];
            orderOk = a.time == 500.0 && a.path == "card.window.targetTitle" &&
                      a.value.kind == ValKind::text && a.value.text == "wm01test" &&
                      b.path == "card.window.ifFuzzy" && b.value.kind == ValKind::boo && b.value.boo &&
                      c.path == "card.window.ifBind" && c.value.kind == ValKind::boo && c.value.boo;
        }
        t.truth("bind writes title, then fuzzy, then the switch", orderOk);

        // 三个值一起读，才知道"这一刻它要绑谁"
        const Val bind = valOf(L.prog, 600.0, "card.window.ifBind");
        t.truth("ifBind is true at 600ms", bind.kind == ValKind::boo && bind.boo);
        const Val title = valOf(L.prog, 600.0, "card.window.targetTitle");
        t.truth("targetTitle is the chart's title", title.kind == ValKind::text && title.text == "wm01test");
        const Val fuzzy = valOf(L.prog, 600.0, "card.window.ifFuzzy");
        t.truth("ifFuzzy follows the verb", fuzzy.kind == ValKind::boo && fuzzy.boo);
        t.truth("nothing is bound before its time",
                valOf(L.prog, 400.0, "card.window.ifBind").kind == ValKind::boo &&
                    !valOf(L.prog, 400.0, "card.window.ifBind").boo);
        t.truth("unbind clears the switch",
                valOf(L.prog, 3000.0, "card.window.ifBind").kind == ValKind::boo &&
                    !valOf(L.prog, 3000.0, "card.window.ifBind").boo);
        t.truth("unbind keeps the title written",
                valOf(L.prog, 3000.0, "card.window.targetTitle").text == "wm01test");

        // 标题写在对象上、ifBind 是假：记着，不用它。这是"写不写"的问题，不是错
        const Val hintBind = valOf(L.prog, 0.0, "hint.window.ifBind");
        const Val hintTitle = valOf(L.prog, 0.0, "hint.window.targetTitle");
        t.truth("a title without ifBind just sits there, asleep",
                hintBind.kind == ValKind::boo && !hintBind.boo &&
                    hintTitle.kind == ValKind::text && hintTitle.text == "wm01test");
        const Val muteBind = valOf(L.prog, 0.0, "mute.window.ifBind");
        t.truth("ifBind:true at attach means bound from t=0",
                muteBind.kind == ValKind::boo && muteBind.boo);
        t.near("spawn stretches the play length", programDuration(L.prog), 3000.0);
    }

    // ---- 1c. 赋值的两个边界：只能写成员、成员只装一个值 ----
    std::printf("[1c] assignment targets\n");
    {
        // 整体（`position` 这种结构）不能一次全写：一个成员只装一个值，元组不是"一个值"
        const Loaded whole = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0.2, 0.8, 0))
}
begin
card.transformer.position =()= 1s (0.3, 0.5, 0)
)A", "selftest:assign-whole", kernel);
        t.truth("assigning a whole structure is WM2058",
                hasCode(whole.diags, 2058) && errorCount(whole.diags) == 1);

        // 整个组件更不行：它不是成员
        const Loaded comp = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0.2, 0.8, 0))
}
begin
card.transformer =()= 1s 0.3
)A", "selftest:assign-component", kernel);
        t.truth("assigning a whole component is WM2057",
                hasCode(comp.diags, 2057) && errorCount(comp.diags) == 1);

        // 一个成员只装一个值
        const Loaded many = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0.2, 0.8, 0))
}
begin
card.transformer.position.x =()= 1s 0.3 0.5
)A", "selftest:assign-many", kernel);
        t.truth("two values for one member is WM2058",
                hasCode(many.diags, 2058) && errorCount(many.diags) == 1);

        // 三个分量各写一条就是"整体"的正解；同一刻写两次，后写的赢
        const Loaded parts = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0.2, 0.8, 0))
  attachComponent(window, size:(300, 400), ifShow:false)
}
begin
card.transformer.position.x =()= 1s 0.3
card.transformer.position.y =()= 1s 0.5
card.transformer.position.z =()= 1s 0
card.transformer.position.x =()= 1s 0.9
card.window.ifShow =()= 2s true
card.window.targetTitle =()= 3s "wm01test"
)A", "selftest:assign-parts", kernel);
        t.truth("three parts compile clean", errorCount(parts.diags) == 0);
        t.near("later assignment wins at the same instant",
                valOf(parts.prog, 1000.0, "card.transformer.position.x").num, 0.9);
        t.truth("a boolean switches at its instant",
                valOf(parts.prog, 2000.0, "card.window.ifShow").kind == ValKind::boo &&
                    valOf(parts.prog, 2000.0, "card.window.ifShow").boo);
        t.truth("a string switches at its instant",
                valOf(parts.prog, 3000.0, "card.window.targetTitle").kind == ValKind::text &&
                    valOf(parts.prog, 3000.0, "card.window.targetTitle").text == "wm01test");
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
card.window.ifBind =()= 700ms true
card.window.targetTitle =()= 800ms "later"
card.window.ifShow =()= 900ms false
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
        // 赋值能给的不只是数：布尔与字符串一样是"到点就改"
        const Val b = valOf(L.prog, 700.0, "card.window.ifBind");
        t.truth("=()= can set a boolean", b.kind == ValKind::boo && b.boo);
        const Val s = valOf(L.prog, 800.0, "card.window.targetTitle");
        t.truth("=()= can set a string", s.kind == ValKind::text && s.text == "later");
        // ifShow 也有初值了：窗口既然造出来，默认就该看得见
        const Val sh = valOf(L.prog, 0.0, "card.window.ifShow");
        t.truth("ifShow defaults to showing", sh.kind == ValKind::boo && sh.boo);
        const Val sh2 = valOf(L.prog, 950.0, "card.window.ifShow");
        t.truth("=()= can hide a window", sh2.kind == ValKind::boo && !sh2.boo);
    }

    // ---- 3. 该报的错要报出来；"写不写、用不用"不是错 ----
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

        // 下面三条是"参量只是写不写、用不用"：都不该出声
        const Loaded ifBindOnly = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window, ifBind:true)
}
begin
)A", "selftest:ifbindonly", kernel);
        t.truth("ifBind without a title is not an error", errorCount(ifBindOnly.diags) == 0);

        const Loaded titleAsleep = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window, ifBind:false, targetTitle:"x")
}
begin
)A", "selftest:asleep", kernel);
        t.truth("targetTitle with ifBind:false is not an error",
                errorCount(titleAsleep.diags) == 0);
        t.truth("and it really stays unbound",
                valOf(titleAsleep.prog, 0.0, "card.window.ifBind").kind == ValKind::boo &&
                    !valOf(titleAsleep.prog, 0.0, "card.window.ifBind").boo);

        const Loaded extraArgs = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window)
}
begin
unbindWindow(500ms, "随便写") => card.window
selfGenerate(1s, "也随便") => card.window
)A", "selftest:extra", kernel);
        t.truth("extra arguments are unused, not an error",
                errorCount(extraArgs.diags) == 0 && countLevel(extraArgs.diags, Level::warn) == 0);
    }

    // ---- 3b. 编译器收口：该报的都报，块与指令按文档走 ----
    std::printf("[3b] compiler closure\n");
    {
        // 尾逗号：值表、参数表都算错（WM1041），不当宽容
        const Loaded tailArgs = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window)
}
begin
bindWindow(0ms, "x",) => card.window
)A", "selftest:tailargs", kernel);
        t.truth("a trailing ',' in an argument list is WM1041", hasCode(tailArgs.diags, 1041));

        const Loaded tailValue = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window, size:(300, 400,))
}
begin
)A", "selftest:tailvalue", kernel);
        t.truth("a trailing ',' in a value list is WM1041", hasCode(tailValue.diags, 1041));

        // 认不出的指令现在会说出来（以前静默吞掉）
        const Loaded unknownDir = loadSource(R"A(
#lang 1
#nosuchdirective 1
generateObject(card){
  attachComponent(window)
}
begin
)A", "selftest:unknown-dir", kernel);
        t.truth("an unknown directive is PRE2004", hasCode(unknownDir.diags, 2004));

        // 指令区之后又出现指令：位置错
        const Loaded lateDir = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window)
}
begin
#module late
)A", "selftest:late-dir", kernel);
        t.truth("a directive after the first statement is PRE2005", hasCode(lateDir.diags, 2005));

        // 语言版本只认 1
        const Loaded badLang = loadSource(R"A(
#lang 2
generateObject(card){
  attachComponent(window)
}
begin
)A", "selftest:lang", kernel);
        t.truth("#lang 2 is PRE2006", hasCode(badLang.diags, 2006));

        // #randseed：认下的名字记进 world，不认的报 LNK2010
        const Loaded seedOk = loadSource(R"A(
#lang 1
#randseed entropy
generateObject(card){
  attachComponent(window)
}
begin
)A", "selftest:seed", kernel);
        t.truth("#randseed entropy is accepted and recorded",
                errorCount(seedOk.diags) == 0 && seedOk.world.seedSource == "entropy");
        t.truth("the source name reaches the static area",
                seedOk.prog.seedSource == "entropy");

        {
            // 开播那一刻取一次：名字不认得时退回 default，并把真正用的名字报回来
            std::string used;
            const std::uint64_t seed = takeSessionSeed("nosuchsource", used);
            t.truth("an unknown source falls back to default at playback", used == "default");
            t.truth("a session seed is a real 64-bit value", seed != 0);
            std::string used2;
            const std::uint64_t seed2 = takeSessionSeed("entropy", used2);
            t.truth("a named source reports itself", used2 == "entropy" && seed2 != 0);
        }

        const Loaded seedDefault = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window)
}
begin
)A", "selftest:seed-default", kernel);
        t.truth("no #randseed means the default source", seedDefault.world.seedSource == "default");

        const Loaded seedBad = loadSource(R"A(
#lang 1
#randseed nosuchsource
generateObject(card){
  attachComponent(window)
}
begin
)A", "selftest:seed-bad", kernel);
        t.truth("an unknown seed source is LNK2010", hasCode(seedBad.diags, 2010));

        // begin 之前的动作动词：说错，不静默跳过
        const Loaded earlyAction = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
begin
)A", "selftest:early-action", kernel);
        t.truth("an action before 'begin' is WM2003", hasCode(earlyAction.diags, 2003));

        // 带修饰词的块：块头是块内默认值，块体照编（块内那条 animate 造出一条轨道）
        const Loaded blockOk = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
generateObject(metro){
  attachComponent(clock, bpm:60)
}
begin
<clock:metro> {
  animate(0b, 4b, from:0, to:1) => card.transformer.position.x
}
)A", "selftest:block", kernel);
        t.truth("a block with a modifier compiles its body",
                errorCount(blockOk.diags) == 0 && blockOk.prog.tracks.size() == 1);
        // bpm 60：4b = 4 拍 = 4000ms。若块头没下传，全局默认 bpm 120 会给出 2000ms
        t.truth("the block header's clock is inherited by the body",
                !blockOk.prog.tracks.empty() && blockOk.prog.tracks[0].end > 3999.0);

        // 裸块：v0.1 不编，说一句（PRE3010）
        const Loaded bareBlock = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
{
  animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
}
)A", "selftest:bare-block", kernel);
        t.truth("a bare block is PRE3010 and produces nothing",
                hasCode(bareBlock.diags, 3010) && bareBlock.prog.tracks.empty());

        // 块内补全：块里的残缺宾语由外层块宾语补成完整宾语（GRAMMAR §2）
        const Loaded complete1 = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
{
  animate(0ms, 1s, from:0, to:1) => .position.x
} => card.transformer
)A", "selftest:completion", kernel);
        t.truth("a partial object is completed by the enclosing block",
                errorCount(complete1.diags) == 0 && complete1.prog.tracks.size() == 1 &&
                !complete1.prog.tracks.empty() &&
                complete1.prog.tracks[0].pathText == "card.transformer.position.x");

        // 完整宾语在块里不受影响，绝不加前缀（先判完整，再谈补全）
        const Loaded complete2 = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
  attachComponent(window, size:(100, 100))
}
begin
{
  animate(0ms, 1s, from:0, to:1) => card.window.size.height
} => card.transformer
)A", "selftest:completion-complete", kernel);
        t.truth("a complete object inside a block stays as written",
                errorCount(complete2.diags) == 0 && complete2.prog.tracks.size() == 1 &&
                !complete2.prog.tracks.empty() &&
                complete2.prog.tracks[0].pathText == "card.window.size.height");

        // 一路回溯也拼不出来：WM2070（块自己没给宾语，外层也没有）
        const Loaded noPrefix = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
generateObject(metro){
  attachComponent(clock, bpm:60)
}
begin
<clock:metro> {
  animate(0ms, 1s, from:0, to:1) => .position.x
}
)A", "selftest:completion-fail", kernel);
        t.truth("an uncompletable partial object is WM2070",
                hasCode(noPrefix.diags, 2070) && noPrefix.prog.tracks.empty());

        // 登记了却不生效的修饰词：明说它不改变结果（WM3015）
        const Loaded inertMod = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<transform:(1, 2)> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:inert-mod", kernel);
        t.truth("a registered but inert modifier is WM3015", hasCode(inertMod.diags, 3015));

        // begin 之后的生成动词：说"不排期"（PRE3011）
        const Loaded spawnAfter = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(window)
}
begin
generateObject(late){
  attachComponent(window)
}
)A", "selftest:spawn-after", kernel);
        t.truth("a spawn verb after 'begin' is PRE3011", hasCode(spawnAfter.diags, 3011));

        // 函数的参数个数：符号表说了算（插件补的名字可以不登记个数，那就不检查）
        const Loaded arity = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, expr:$clamp(u, 0)$) => card.transformer.position.x
)A", "selftest:arity", kernel);
        t.truth("wrong argument count is WM1058", hasCode(arity.diags, 1058));
    }

    // ---- 3c. 代词：绑定、展开、选取、装载期挑选 ----
    std::printf("[3c] pronouns\n");
    {
        // 表可补：插件/宿主 registerPronoun 加一族，与内核的没有特权差别
        PronounDef solo;
        solo.name    = "solo";
        solo.target  = PronounTarget::group;
        solo.card    = Card::one;
        solo.compare = "default";
        t.truth("a pronoun can be registered", registerPronoun(solo));

        PronounDef pool;
        pool.name    = "pool";
        pool.target  = PronounTarget::group;
        pool.card    = Card::many;
        pool.compare = "random";            // 要洗牌的那种
        pool.modes.push_back(CompareMode{"lexical", compareLexical});
        t.truth("a random pronoun can be registered", registerPronoun(pool));

        // 绑定 + 用处展开：`[group, a1]` 在宾语位上就是那句 `into` 挂上去的产物
        const Loaded use1 = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => hero.transformer.position.x into [group, a1]
animate(0ms, 1s, from:0, to:5) => hero.transformer.position.y into [group, a2]
animate(0ms, 1s, from:0, to:9) => [group, a1]
)A", "selftest:pronoun-use", kernel);
        t.truth("a bound pronoun expands at the use site",
                errorCount(use1.diags) == 0 && use1.prog.tracks.size() == 3 &&
                use1.prog.tracks[2].pathText == "hero.transformer.position.x");

        // 位次按绑定先后，不按第二项里写的顺序：写成 (a2, a1) 取 [0] 还是 a1 那一项
        const Loaded use2 = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => hero.transformer.position.x into [group, a1]
animate(0ms, 1s, from:0, to:5) => hero.transformer.position.y into [group, a2]
animate(0ms, 1s, from:0, to:9) => [group, (a2, a1)][0]
)A", "selftest:pronoun-order", kernel);
        t.truth("the written order of accesses does not decide the position",
                errorCount(use2.diags) == 0 && use2.prog.tracks.size() == 3 &&
                use2.prog.tracks[2].pathText == "hero.transformer.position.x");

        // 一组的写法交给只要一个的地方：不许自动取一个
        const Loaded many2one = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => hero.transformer.position.x into [group, a1]
animate(0ms, 1s, from:0, to:5) => hero.transformer.position.y into [group, a2]
animate(0ms, 1s, from:0, to:9) => [group, (a1, a2)]
)A", "selftest:pronoun-many", kernel);
        t.truth("a group in a single-valued place is WM2074", hasCode(many2one.diags, 2074));

        // 号写对了但没有绑定：WM2076
        const Loaded unbound = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:9) => [group, a1]
)A", "selftest:pronoun-unbound", kernel);
        t.truth("an access number with no binding is WM2076", hasCode(unbound.diags, 2076));

        // 名字不在代词表里：WM2071
        const Loaded nopron = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:9) => [nope, a1]
)A", "selftest:pronoun-missing", kernel);
        t.truth("an unknown pronoun name is WM2071", hasCode(nopron.diags, 2071));

        // 索引：负的、越界的、单数代词上写序号
        const Loaded negIdx = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => hero.transformer.position.x into [group, a1]
animate(0ms, 1s, from:0, to:5) => hero.transformer.position.y into [group, a2]
animate(0ms, 1s, from:0, to:9) => [group, (a1, a2)][-1]
)A", "selftest:pronoun-neg", kernel);
        t.truth("a negative selection index is WM2079", hasCode(negIdx.diags, 2079));

        const Loaded overIdx = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => hero.transformer.position.x into [group, a1]
animate(0ms, 1s, from:0, to:5) => hero.transformer.position.y into [group, a2]
animate(0ms, 1s, from:0, to:9) => [group, (a1, a2)][5]
)A", "selftest:pronoun-over", kernel);
        t.truth("a selection index past the end is WM2078", hasCode(overIdx.diags, 2078));

        const Loaded oneIdx = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => hero.transformer.position.x into [solo, s1]
animate(0ms, 1s, from:0, to:9) => [solo, s1][0]
)A", "selftest:pronoun-one-index", kernel);
        t.truth("an index on a single-valued pronoun is WM2080", hasCode(oneIdx.diags, 2080));

        // 选取参数：`only:` 收下但不筛（WM3017），别的不认（WM2082）
        const Loaded onlyArg = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => hero.transformer.position.x into [group, a1]
animate(0ms, 1s, from:0, to:5) => hero.transformer.position.y into [group, a2]
animate(0ms, 1s, from:0, to:9) => [group, (a1, a2)][0, only:hero.transformer]
)A", "selftest:pronoun-only", kernel);
        t.truth("'only:' is taken but does not filter (WM3017)",
                errorCount(onlyArg.diags) == 0 && hasCode(onlyArg.diags, 3017));

        const Loaded weightArg = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => hero.transformer.position.x into [group, a1]
animate(0ms, 1s, from:0, to:5) => hero.transformer.position.y into [group, a2]
animate(0ms, 1s, from:0, to:9) => [group, (a1, a2)][0, weight:2]
)A", "selftest:pronoun-weight", kernel);
        t.truth("an unknown selection property is WM2082", hasCode(weightArg.diags, 2082));

        // `into` 挂在没有宾语的语句上：WM2084
        const Loaded intoNoObject = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:1) into [group, a1]
)A", "selftest:pronoun-into-empty", kernel);
        t.truth("'into' with nothing to bind is WM2084", hasCode(intoNoObject.diags, 2084));

        // 一个号绑第二次，而表项不许重复：WM2085
        const Loaded repeatBind = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:1) => hero.transformer.position.x into [group, a1]
animate(0ms, 1s, from:0, to:1) => hero.transformer.position.y into [group, a1]
)A", "selftest:pronoun-repeat", kernel);
        t.truth("binding one access number twice is WM2085", hasCode(repeatBind.diags, 2085));

        // 解绑：退一个之后再用就是 WM2076；全退也是；宾语既不是代词也不是路径是 WM2081
        const Loaded unboundOne = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => hero.transformer.position.x into [group, a1]
unbindPronoun => [group, a1]
animate(0ms, 1s, from:0, to:9) => [group, a1]
)A", "selftest:pronoun-unbind-one", kernel);
        t.truth("unbinding one access number makes the next use WM2076",
                hasCode(unboundOne.diags, 2076));

        const Loaded unboundAll = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => hero.transformer.position.x into [group, a1]
unbindPronoun => [group]
animate(0ms, 1s, from:0, to:9) => [group, a1]
)A", "selftest:pronoun-unbind-all", kernel);
        t.truth("unbinding the whole pronoun makes the next use WM2076",
                hasCode(unboundAll.diags, 2076));

        const Loaded unbindBad = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
unbindPronoun
)A", "selftest:pronoun-unbind-bad", kernel);
        t.truth("'unbindPronoun' without a pronoun or a path is WM2081",
                hasCode(unbindBad.diags, 2081));

        // compare = random：编译期只留候选组，装载期才挑一项（渲染器不参与）
        const Loaded randomChart = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
generateObject(spare){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:1) => hero.transformer.position.x into [pool, p1]
animate(0ms, 1s, from:0, to:1) => spare.transformer.position.x into [pool, p2]
animate(0ms, 1s, from:0, to:9) => [pool, (p1, p2)][0]
)A", "selftest:pronoun-random", kernel);
        t.truth("a random group is left to the loader",
                errorCount(randomChart.diags) == 0 && randomChart.prog.picks.size() == 1 &&
                randomChart.prog.picks[0].objects.size() == 2 &&
                randomChart.prog.tracks.size() == 3 &&
                randomChart.prog.tracks[2].pick == 0 &&
                randomChart.prog.tracks[2].object.empty());

        if (randomChart.prog.picks.size() == 1 && randomChart.prog.tracks.size() == 3) {
            Program picked = randomChart.prog;
            std::vector<Diag> pd;
            const bool okPick = resolvePicks(picked, 1, pd);
            t.truth("the loader picks one candidate",
                    okPick && (picked.tracks[2].object == "hero" ||
                               picked.tracks[2].object == "spare") &&
                    picked.tracks[2].pathText ==
                        picked.tracks[2].object + ".transformer.position.x" &&
                    picked.tracks[2].objectId >= 0);

            Program again = randomChart.prog;
            std::vector<Diag> pd2;
            resolvePicks(again, 1, pd2);
            t.truth("the same seed picks the same candidate",
                    again.tracks[2].object == picked.tracks[2].object);

            bool sawA = false, sawB = false;
            for (std::uint64_t s = 1; s <= 16; ++s) {
                Program c = randomChart.prog;
                std::vector<Diag> pd3;
                resolvePicks(c, s, pd3);
                if (c.tracks[2].object == "hero")  sawA = true;
                if (c.tracks[2].object == "spare") sawB = true;
            }
            t.truth("a random group can pick either candidate", sawA && sawB);

            // 候选组跟着文件走：形状与序号都要能读回来
            std::vector<Diag> wd;
            const std::string p = tempPath();
            const bool wroteP = writeWmb(p, randomChart.prog, wd);
            Program backP;
            std::vector<Diag> rd;
            const bool readP = wroteP && readWmb(p, kernel, backP, rd);
            t.truth("candidate groups survive the file",
                    readP && backP.picks.size() == 1 && backP.picks[0].objects.size() == 2 &&
                    backP.tracks.size() == 3 && backP.tracks[2].pick == 0);
        }

        // 候选的组件与参数不一致：装载期挑完也拼不出正确路径，编译期就说（WM2083）
        const Loaded mixedShape = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:1) => hero.transformer.position.x into [pool, q1]
animate(0ms, 1s, from:0, to:1) => hero.transformer.position.y into [pool, q2]
animate(0ms, 1s, from:0, to:9) => [pool, (q1, q2)][0]
)A", "selftest:pronoun-shape", kernel);
        t.truth("candidates that disagree in shape are WM2083", hasCode(mixedShape.diags, 2083));

        // 作用域：账按块分层，外层绑定能不能进块由表项 `inherits` 定（docs/GRAMMAR.md §3「可继承」）
        PronounDef chain;
        chain.name     = "chain";
        chain.target   = PronounTarget::group;
        chain.card     = Card::many;
        chain.compare  = "default";
        chain.inherits = true;                    // 声明了才往下传
        t.truth("a pronoun that inherits can be registered", registerPronoun(chain));

        PronounDef wall;                          // 不声明 inherits：块外的绑定块里看不见
        wall.name     = "wall";
        wall.target   = PronounTarget::group;
        wall.card     = Card::many;
        wall.compare  = "none";
        t.truth("a pronoun that does not inherit can be registered", registerPronoun(wall));

        // 声明了 inherits：块外绑的，块里看得见
        const Loaded intoBlock = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => card.transformer.position.x into [chain, c1]
{
  animate(2s, 3s, from:0, to:9) => [chain, c1]
} => card.transformer
)A", "selftest:pronoun-inherit", kernel);
        t.truth("an inheriting binding is visible inside a block",
                errorCount(intoBlock.diags) == 0 && intoBlock.prog.tracks.size() == 2 &&
                intoBlock.prog.tracks[1].pathText == "card.transformer.position.x");

        // 没声明 inherits（`wall` 就是）：块外绑的，块里看不见——WM2086，改法在表项不在 `into`
        const Loaded notInheriting = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => card.transformer.position.x into [wall, a1]
{
  animate(2s, 3s, from:0, to:9) => [wall, a1]
} => card.transformer
)A", "selftest:pronoun-no-inherit", kernel);
        t.truth("a binding of a non-inheriting pronoun stops at the block (WM2086)",
                hasCode(notInheriting.diags, 2086) && notInheriting.prog.tracks.size() == 1);

        // 内核的 `group` 声明了 inherits（2027-01-01 定）：块外绑的组，块里照样能用。
        // 一次绑定跨作用域正是它的正常用法——"这一批先绑好，块里逐条用"
        const Loaded groupThrough = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => card.transformer.position.x into [group, g1]
{
  animate(2s, 3s, from:0, to:9) => [group, g1]
} => card.transformer
)A", "selftest:pronoun-group-through", kernel);
        t.truth("the kernel group pronoun crosses a block",
                errorCount(groupThrough.diags) == 0 && groupThrough.prog.tracks.size() == 2 &&
                groupThrough.prog.tracks[1].pathText == "card.transformer.position.x");

        // 反向：块里绑的出了块就看不见（往上不流），仍报"没绑"（WM2076）
        const Loaded outOfBlock = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
{
  animate(0ms, 1s, from:0, to:100) => card.transformer.position.x into [chain, d1]
} => card.transformer
animate(3s, 4s, from:0, to:9) => [chain, d1]
)A", "selftest:pronoun-out-of-block", kernel);
        t.truth("a binding made inside a block does not leak out (WM2076)",
                hasCode(outOfBlock.diags, 2076));

        // 块里解绑只退子账那一份：块外那份还在，出了块照样能用
        const Loaded unbindScope = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => card.transformer.position.x into [chain, e1]
{
  unbindPronoun => [chain, e1]
  animate(2s, 3s, from:0, to:9) => card.transformer.position.y
} => card.transformer
animate(4s, 5s, from:0, to:1) => [chain, e1]
)A", "selftest:pronoun-scope-unbind", kernel);
        t.truth("unbinding inside a block leaves the outer binding alone",
                errorCount(unbindScope.diags) == 0 && unbindScope.prog.tracks.size() == 3 &&
                unbindScope.prog.tracks[2].pathText == "card.transformer.position.x");

        // 块里解绑之后，同一层里再解一次就是"没绑"（子账已经退了）
        const Loaded unbindTwice = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:100) => card.transformer.position.x into [chain, f1]
{
  unbindPronoun => [chain, f1]
  unbindPronoun => [chain, f1]
} => card.transformer
)A", "selftest:pronoun-scope-unbind-twice", kernel);
        t.truth("the second unbind in the same scope is WM2076",
                hasCode(unbindTwice.diags, 2076));
    }

    // ---- 3d. 修饰词代理：两段式（读在解析期、产在编译期，中间只传捕获袋）----
    std::printf("[3d] modifier delegates\n");
    {
        // 表可补：宿主/插件 registerModifier 加一条，与内核的没有特权差别
        ModifierDef aside;
        aside.name   = "aside";
        aside.read   = &readAside;
        aside.before = &emitAsideBefore;
        aside.after  = &emitAsideAfter;
        t.truth("a proxy modifier can be registered", registerModifier(aside));

        ModifierDef aside2 = aside;          // 名字之外都一样：另一条参数，验嵌套次序
        aside2.name   = "aside2";
        aside2.read   = &readAside2;
        aside2.before = &emitAside2Before;
        aside2.after  = &emitAside2After;
        t.truth("a second proxy can be registered", registerModifier(aside2));

        ModifierDef sink;
        sink.name  = "sink";
        sink.read  = &readSink;
        sink.after = &emitSinkAfter;
        t.truth("a whole-statement proxy can be registered", registerModifier(sink));

        ModifierDef refuse;
        refuse.name = "refuse";
        refuse.read = &readRefuse;
        t.truth("a proxy that claims nothing can be registered", registerModifier(refuse));

        ModifierDef half;
        half.name = "half";
        half.read = &readHalf;
        t.truth("a proxy that would stop early can be registered", registerModifier(half));

        // 名字要能用，还得在符号表里（不认识的名字是 LNK2011，链接层的事）
        SymTable local = kernel;
        {
            std::vector<Diag> quiet;
            for (const char* name : {"aside", "aside2", "sink", "refuse", "half"}) {
                Sym s;
                s.name  = name;
                s.kind  = SymKind::modifier;
                s.owner = "selftest";
                local.add(s, quiet);
            }
        }

        // 让位型：这句照常规编（1 条轨道），前置与收尾各写一条 set
        const Loaded asideRun = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<aside:100ms> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:modifier-aside", local);
        bool asideOk = errorCount(asideRun.diags) == 0 && asideRun.prog.tracks.size() == 1;
        bool beforeOk = false;
        bool afterOk  = false;
        for (const Event& e : asideRun.prog.events) {
            if (e.kind != EventKind::set || e.path != "card.transformer.position.z") continue;
            if (e.time == 100.0 && e.value.num == 0.25) beforeOk = true;
            if (e.time == 300.0 && e.value.num == 0.75) afterOk  = true;
        }
        t.truth("a proxy that steps aside writes one action before and one after",
                asideOk && beforeOk && afterOk);

        // 一句挂两个代理：前置按书写次序（100、400），收尾逆序回卷（600、300）
        const Loaded nested = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<aside:100ms><aside2:400ms> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:modifier-nested", local);
        std::vector<double> setTimes;
        for (const Event& e : nested.prog.events) {
            if (e.kind == EventKind::set) setTimes.push_back(e.time);
        }
        t.truth("two proxies nest: befores in written order, afters unwound",
                errorCount(nested.diags) == 0 && setTimes.size() == 4 && setTimes[0] == 100.0 &&
                setTimes[1] == 300.0 && setTimes[2] == 400.0 && setTimes[3] == 600.0);

        // 全吃型：整句归代理——没有轨道，只有它自己写的那一条动作
        const Loaded sinkRun = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<sink> card.transformer.position.z 1.5
)A", "selftest:modifier-sink", local);
        bool sinkOk = errorCount(sinkRun.diags) == 0 && sinkRun.prog.tracks.empty() &&
                      sinkRun.prog.events.size() == 1;
        if (sinkOk) {
            const Event& ev = sinkRun.prog.events[0];
            sinkOk = ev.kind == EventKind::set && ev.path == "card.transformer.position.z" &&
                     ev.time == 0.0 && ev.value.num == 1.5;
        }
        t.truth("a proxy that takes the whole statement emits its own action", sinkOk);

        // 不认领：这句不是它要的形状。说出来（WM2069）；语法错误照老规矩挡住编译，
        // 所以这里连轨道也没有——与其它解析期错误一个待遇
        const Loaded refused = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<refuse:1> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:modifier-declined", local);

        t.truth("a proxy that claims nothing is WM2069",
                hasCode(refused.diags, 2069) && errorCount(refused.diags) == 1);

        // 吃一半：说"整句归我"却没收口——WM2069，整句丢掉，不半懂不懂地往下编
        const Loaded halved = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<half> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:modifier-half", local);
        t.truth("a proxy that stops early is WM2069 and its statement is dropped",
                hasCode(halved.diags, 2069) && halved.prog.tracks.empty());
    }

    // ---- 3e. 修饰词作用于块：下沉只按表、同层互斥、scope 按表判 ----
    std::printf("[3e] modifier layers\n");
    {
        ModifierDef narrow;                    // 不下沉：登记了 inherits 为假
        narrow.name  = "narrow";
        narrow.scope = "both";

        ModifierDef bpmFast;                   // 同一互斥组的两件
        bpmFast.name      = "bpmFast";
        bpmFast.scope     = "both";
        bpmFast.exclusive = "tempo";

        ModifierDef bpmSlow = bpmFast;
        bpmSlow.name      = "bpmSlow";

        ModifierDef stmtOnly;                  // 只管一句
        stmtOnly.name  = "stmtOnly";
        stmtOnly.scope = "statement";

        ModifierDef blockOnly;                 // 只管一段
        blockOnly.name  = "blockOnly";
        blockOnly.scope = "block";

        bool registered = registerModifier(narrow) && registerModifier(bpmFast) &&
                          registerModifier(bpmSlow) && registerModifier(stmtOnly) &&
                          registerModifier(blockOnly);
        t.truth("modifiers with inherits / exclusive / scope can be registered", registered);

        SymTable local = kernel;
        {
            std::vector<Diag> quiet;
            for (const char* name : {"narrow", "bpmFast", "bpmSlow", "stmtOnly", "blockOnly"}) {
                Sym s;
                s.name  = name;
                s.kind  = SymKind::modifier;
                s.owner = "selftest";
                local.add(s, quiet);
            }
        }

        // 三层栈：块层压的 clock 是 metro（60bpm），内层再压 slow（30bpm）——内层覆盖，不是错
        const Loaded layered = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
generateObject(metro){
  attachComponent(clock, bpm:60)
}
generateObject(slow){
  attachComponent(clock, bpm:30)
}
begin
<clock:metro> {
  <clock:slow> {
    animate(0b, 8b, from:0, to:1) => card.transformer.position.x
  }
}
)A", "selftest:modifier-layer", local);
        t.truth("an inner block header overrides the outer one",
                errorCount(layered.diags) == 0 && layered.prog.tracks.size() == 1 &&
                layered.prog.tracks[0].end - layered.prog.tracks[0].start > 15999.0);

        // 下沉只按表：narrow 没登记 inherits，块头写在块外就留在块外——块内按全局默认
        // （120bpm -> 4000ms）。它登记了却不改结果，编译器明说一句（WM3015）
        const Loaded noSink = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<narrow:1> {
  animate(0b, 8b, from:0, to:1) => card.transformer.position.x
}
)A", "selftest:modifier-nosink", local);
        t.truth("a modifier without inherits does not sink into the block",
                !noSink.prog.tracks.empty() && noSink.prog.tracks[0].end < 4001.0 &&
                hasCode(noSink.diags, 3015));

        // 同一个键在一层里写两遍：WM2087（跨层覆盖不算错，上面那条已经证明了）
        const Loaded twice = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
generateObject(metro){
  attachComponent(clock, bpm:60)
}
generateObject(slow){
  attachComponent(clock, bpm:30)
}
begin
<clock:metro, clock:slow> animate(0b, 4b, from:0, to:1) => card.transformer.position.x
)A", "selftest:modifier-twice", local);
        t.truth("the same key twice in one layer is WM2087",
                hasCode(twice.diags, 2087) && errorCount(twice.diags) == 1);

        // 两个修饰词登记在同一个 exclusive 组：也是一层里管了两遍同一件事，同一个码
        const Loaded exclusive = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<bpmFast:1><bpmSlow:2> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:modifier-exclusive", local);
        t.truth("two modifiers in one exclusive group are WM2087",
                hasCode(exclusive.diags, 2087) && errorCount(exclusive.diags) == 1);

        // scope 按表判：只管一句的写在块上、只管一段的写在没块的语句上，都是链接错（LNK2008）
        const Loaded wrongScope1 = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<stmtOnly> {
  animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
}
)A", "selftest:modifier-scope-block", local);
        t.truth("a statement-only modifier on a block is LNK2008",
                hasCode(wrongScope1.diags, 2008) &&
                errorCount(wrongScope1.diags) == 1 && wrongScope1.prog.tracks.empty());

        const Loaded wrongScope2 = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<blockOnly> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:modifier-scope-stmt", local);
        t.truth("a block-only modifier on a statement is LNK2008",
                hasCode(wrongScope2.diags, 2008) && errorCount(wrongScope2.diags) == 1);
    }

    // ---- 3f. 资源表与预制件：`#define` 登记，`createPrefab` 造内容，`usePrefab` 贴上去 ----
    std::printf("[3f] prefabs\n");
    {
        // 一份预制件，两个对象各贴一次；其中一个贴完再点一个值——改写只落在它自己身上
        const Loaded twice = loadSource(R"A(
#lang 1
#define prefab hero
createPrefab(hero){
  attachComponent(transformer, position:(0.1, 0.2, 0))
  attachComponent(window, size:(320, 200))
}
generateObject(alice){
  usePrefab(hero)
}
generateObject(bob){
  usePrefab(hero)
  attachComponent(transformer, position:(0.9, 0.2, 0))
}
begin
)A", "selftest:prefab-basic", kernel);

        const ObjectDef* alice = twice.world.find("alice");
        const ObjectDef* bob   = twice.world.find("bob");
        bool basicOk = errorCount(twice.diags) == 0 && twice.world.prefabs.size() == 1 &&
                       twice.world.prefabs[0].comps.size() == 2 &&
                       alice && bob && hasComponent(*alice, "transformer") &&
                       hasComponent(*alice, "window") && hasComponent(*bob, "transformer") &&
                       hasComponent(*bob, "window");
        if (basicOk) {
            const Value* a = alice->init("transformer", "position");
            const Value* b = bob->init("transformer", "position");
            // 复制，不是共享：bob 后来点的那个值只改自己的档案
            basicOk = a && b && a->kind == VKind::tuple && b->kind == VKind::tuple &&
                      a->items.size() == 3 && b->items.size() == 3 &&
                      a->items[0].num == 0.1 && b->items[0].num == 0.9;
        }
        t.truth("usePrefab copies components and later values win on the copy", basicOk);

        // 表里写了、内容里没造：说得出却拿不到
        const Loaded missing = loadSource(R"A(
#lang 1
#define prefab ghost
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
)A", "selftest:prefab-missing", kernel);
        t.truth("a declared prefab that nothing creates is PRE3013",
                hasCode(missing.diags, 3013) && errorCount(missing.diags) == 1 &&
                missing.prog.objects.empty());

        // 内容造了、表里没写：收下，但要说出来（等级是警告，不是错）
        const Loaded undeclared = loadSource(R"A(
#lang 1
createPrefab(lonely){
  attachComponent(transformer, position:(0, 0, 0))
}
generateObject(card){
  usePrefab(lonely)
}
begin
)A", "selftest:prefab-undeclared", kernel);
        t.truth("a prefab created without '#define' is a warning and still usable",
                errorCount(undeclared.diags) == 0 && hasCode(undeclared.diags, 3004) &&
                undeclared.world.find("card") != nullptr);

        // 内容一个组件都没有：缺表单项
        const Loaded empty = loadSource(R"A(
#lang 1
#define prefab hollow
createPrefab(hollow){
}
begin
)A", "selftest:prefab-empty", kernel);
        t.truth("a prefab with no components is LNK2012",
                hasCode(empty.diags, 2012) && errorCount(empty.diags) == 1);

        // 用了一个不存在的预制件
        const Loaded noSuch = loadSource(R"A(
#lang 1
generateObject(card){
  usePrefab(nobody)
}
begin
)A", "selftest:prefab-nosuch", kernel);
        t.truth("usePrefab with an unknown name is LNK2010",
                hasCode(noSuch.diags, 2010) && errorCount(noSuch.diags) == 1);

        // `#define` 的类型不在资源类型表里 / 缺名字
        const Loaded badKind = loadSource(R"A(
#lang 1
#define color theme
begin
)A", "selftest:prefab-badkind", kernel);
        t.truth("#define with a kind this build has no generator for is LNK2010",
                hasCode(badKind.diags, 2010) && errorCount(badKind.diags) == 1);

        const Loaded badForm = loadSource(R"A(
#lang 1
#define prefab
begin
)A", "selftest:prefab-badform", kernel);
        t.truth("#define without a name is LNK2009",
                hasCode(badForm.diags, 2009) && errorCount(badForm.diags) == 1);

        // 全名 `模::名`：短名归本单元，写了别的单元就查不到
        const Loaded scoped = loadSource(R"A(
#lang 1
#module dance
#define prefab dancer
createPrefab(dancer){
  attachComponent(transformer, position:(0, 0, 0))
}
generateObject(card){
  usePrefab(dance::dancer)
}
begin
)A", "selftest:prefab-scoped", kernel);
        t.truth("a prefab is reachable by its qualified name",
                errorCount(scoped.diags) == 0 &&
                scoped.world.find("card") != nullptr &&
                hasComponent(*scoped.world.find("card"), "transformer"));

        const Loaded wrongScope = loadSource(R"A(
#lang 1
#module dance
#define prefab dancer
createPrefab(dancer){
  attachComponent(transformer, position:(0, 0, 0))
}
generateObject(card){
  usePrefab(other::dancer)
}
begin
)A", "selftest:prefab-wrongscope", kernel);
        t.truth("a qualified name in another scope is LNK2010",
                hasCode(wrongScope.diags, 2010) && errorCount(wrongScope.diags) == 1);

        // v0.1 没有预制件声明参数白名单：带键就是错
        const Loaded withArgs = loadSource(R"A(
#lang 1
#define prefab hero
createPrefab(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
generateObject(card){
  usePrefab(hero, position:(1, 1, 0))
}
begin
)A", "selftest:prefab-args", kernel);
        t.truth("usePrefab takes no keys while no prefab declares a whitelist",
                hasCode(withArgs.diags, 2066) && errorCount(withArgs.diags) == 1);

        // 同一个组件挂第二次不再是错：块里取并集，同键后覆盖前
        const Loaded reattach = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0.3, 0.4, 0))
  attachComponent(transformer, position:(0.7, 0.8, 0))
}
begin
)A", "selftest:prefab-reattach", kernel);
        const ObjectDef* card = reattach.world.find("card");
        const Value* pos = card ? card->init("transformer", "position") : nullptr;
        t.truth("attaching the same component twice merges instead of failing",
                errorCount(reattach.diags) == 0 && pos && pos->kind == VKind::tuple &&
                pos->items.size() == 3 && pos->items[0].num == 0.7 &&
                card->components.size() == 1);
    }

    // ---- 3g. 代词的第二处挂点（生成词块后方）与值域判据 ----
    std::printf("[3g] pronoun targets\n");
    {
        // 表可补：object / resource / action 三族各登记一个（内核仍只有 group）
        PronounDef objp;
        objp.name   = "obj";
        objp.target = PronounTarget::object;
        objp.card   = Card::one;
        t.truth("an object pronoun can be registered", registerPronoun(objp));

        PronounDef resp;
        resp.name   = "res";
        resp.target = PronounTarget::resource;
        resp.card   = Card::one;
        t.truth("a resource pronoun can be registered", registerPronoun(resp));

        PronounDef actp;
        actp.name   = "act";
        actp.target = PronounTarget::action;
        actp.card   = Card::one;
        t.truth("an action pronoun can be registered", registerPronoun(actp));

        // 第一处挂点是动作之后，第二处是**生成动词的词块之后**：这里 `} into [obj, o1]` 绑的是
        // 这一次造出来的对象。绑上了看得见——同一句换成没绑的就报 WM2076，绑了的报别的事。
        const Loaded unbound = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:9) => [obj, o1]
)A", "selftest:target-unbound", kernel);
        t.truth("an object pronoun with no 'into' anywhere is WM2076",
                hasCode(unbound.diags, 2076) && !hasCode(unbound.diags, 2050));

        const Loaded boundAfterBlock = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
} into [obj, o1]
begin
animate(0ms, 1s, from:0, to:9) => [obj, o1]
)A", "selftest:target-bound", kernel);
        // 绑上了就不再是"没有绑定"；宾语只要一段对象不够，是形状的事（WM2050）
        t.truth("'into' after a generation block binds what this block made",
                !hasCode(boundAfterBlock.diags, 2076) && !hasCode(boundAfterBlock.diags, 2084) &&
                hasCode(boundAfterBlock.diags, 2050));

        // 值域判据：宾语位上要的是"对象"，resource 一族装了资源，站不进来（WM2072）
        const Loaded asResource = loadSource(R"A(
#lang 1
createPrefab(card){
  attachComponent(transformer, position:(0, 0, 0))
} into [res, r1]
generateObject(hero){
  usePrefab(card)
}
begin
animate(0ms, 1s, from:0, to:9) => [res, r1]
)A", "selftest:target-resource", kernel);
        t.truth("a resource pronoun cannot stand where an object is expected (WM2072)",
                hasCode(asResource.diags, 2072) && !hasCode(asResource.diags, 2076));

        // 同一句用 object 一族就不报值域：`into` 在造对象的那一句块后方写着
        const Loaded sameButObject = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
} into [obj, o1]
begin
animate(0ms, 1s, from:0, to:9) => [obj, o1]
)A", "selftest:target-object", kernel);
        t.truth("the same use in the object family passes the domain check",
                !hasCode(sameButObject.diags, 2072));

        // action 一族同样站不进宾语位：动作不是对象
        const Loaded asAction = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:1) => hero.transformer.position.x into [act, a1]
animate(0ms, 1s, from:0, to:9) => [act, a1]
)A", "selftest:target-action", kernel);
        t.truth("an action pronoun cannot stand where an object is expected (WM2072)",
                hasCode(asAction.diags, 2072) && errorCount(asAction.diags) == 1);

        // 代词后面接成员段（`[族, 号].组件.成员…`）：两截拼成一个宾语，这一族这才真的能用
        const Loaded withTail = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
} into [obj, o1]
begin
animate(0ms, 1s, from:0, to:9) => [obj, o1].transformer.position.x
)A", "selftest:target-tail", kernel);
        t.truth("a pronoun in the object slot can be followed by member segments",
                errorCount(withTail.diags) == 0 && withTail.prog.tracks.size() == 1 &&
                !hasCode(withTail.diags, 2050) && !hasCode(withTail.diags, 1040));

        // 同一件事对 group 一族也成立：展开出来的那截之后接着写段
        const Loaded groupTail = loadSource(R"A(
#lang 1
generateObject(hero){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
animate(0ms, 1s, from:0, to:1) => hero.transformer.position.x into [group, a1]
animate(0ms, 1s, from:0, to:9) => [group, a1]
animate(0ms, 2s, from:0, to:3) => [group, a1].transformer.position.x
)A", "selftest:group-tail", kernel);
        t.truth("member segments after a group pronoun also fold into the object",
                errorCount(groupTail.diags) == 0 && groupTail.prog.tracks.size() == 3);

        // 值域判据不看后面接了什么：resource 一族接了段也还是站不进宾语位
        const Loaded resTail = loadSource(R"A(
#lang 1
createPrefab(card){
  attachComponent(transformer, position:(0, 0, 0))
} into [res, r1]
generateObject(hero){
  usePrefab(card)
}
begin
animate(0ms, 1s, from:0, to:9) => [res, r1].transformer.position.x
)A", "selftest:target-resource-tail", kernel);
        t.truth("the domain check still applies when segments follow the pronoun",
                hasCode(resTail.diags, 2072));
    }

    // ---- 3h. 修饰词的值域：按表判形状（`value` 一栏），越界留给预处理 ----
    std::printf("[3h] modifier values\n");
    {
        ModifierDef speed;                     // 认字，而且必须是清单里的一个字
        speed.name  = "speed";
        speed.scope = "both";
        speed.value = ModValue::enumName;
        speed.enumItems = {"fast", "slow"};

        ModifierDef tidy;                      // 不许写值
        tidy.name  = "tidy";
        tidy.scope = "both";
        tidy.value = ModValue::none;

        bool registered = registerModifier(speed) && registerModifier(tidy);
        t.truth("modifiers with a value kind can be registered", registered);

        SymTable local = kernel;
        {
            std::vector<Diag> quiet;
            for (const char* name : {"speed", "tidy"}) {
                Sym s;
                s.name  = name;
                s.kind  = SymKind::modifier;
                s.owner = "selftest";
                local.add(s, quiet);
            }
        }

        // `<clock:…>` 只收一个对象名：写个 800ms 就是形状不对（链接期 LNK2015，不再拖到编译期报 WM2061）
        const Loaded clockNumber = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
generateObject(metro){
  attachComponent(clock, bpm:60)
}
begin
<clock:800ms> animate(0b, 4b, from:0, to:1) => card.transformer.position.x
)A", "selftest:value-clock-number", local);
        t.truth("a number where a name is wanted is LNK2015",
                hasCode(clockNumber.diags, 2015) && !hasCode(clockNumber.diags, 2061) &&
                errorCount(clockNumber.diags) == 1);

        // 同样的句子换成对象名就过：值域只判形状，"这个名字有没有"是预处理的事
        const Loaded clockName = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
generateObject(metro){
  attachComponent(clock, bpm:60)
}
begin
<clock:metro> animate(0b, 4b, from:0, to:1) => card.transformer.position.x
)A", "selftest:value-clock-name", local);
        t.truth("a name where a name is wanted passes the value check",
                !hasCode(clockName.diags, 2015) && errorCount(clockName.diags) == 0);

        // 该有值却没有
        const Loaded noValue = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<clock> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:value-missing", local);
        t.truth("a modifier that wants a value and gets none is LNK2015",
                hasCode(noValue.diags, 2015) && errorCount(noValue.diags) == 1);

        // 一对的修饰词只给一个名字：形状不对
        const Loaded halfPair = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<transform:card> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:value-halfpair", local);
        t.truth("one name where a pair is wanted is LNK2015",
                hasCode(halfPair.diags, 2015) && errorCount(halfPair.diags) == 1);

        // 给对了就是"登记了但不生效"那一句（WM3015），值域本身不报
        const Loaded pairOk = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<transform:(card, world)> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:value-pair", local);
        t.truth("a pair passes the value check and only draws WM3015",
                !hasCode(pairOk.diags, 2015) && hasCode(pairOk.diags, 3015) &&
                errorCount(pairOk.diags) == 0);

        // enum：清单里的字过，清单外的报
        const Loaded enumOk = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<speed:slow> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:value-enum-ok", local);
        t.truth("a word from the modifier's own list passes",
                !hasCode(enumOk.diags, 2015) && hasCode(enumOk.diags, 3015));

        const Loaded enumBad = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<speed:medium> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:value-enum-bad", local);
        t.truth("a word outside the modifier's list is LNK2015",
                hasCode(enumBad.diags, 2015) && errorCount(enumBad.diags) == 1);

        // 不许写值的修饰词：写什么都报
        const Loaded noneBad = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<tidy:1> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:value-none-bad", local);
        t.truth("a modifier that takes no value rejects one",
                hasCode(noneBad.diags, 2015) && errorCount(noneBad.diags) == 1);

        const Loaded noneOk = loadSource(R"A(
#lang 1
generateObject(card){
  attachComponent(transformer, position:(0, 0, 0))
}
begin
<tidy> animate(0ms, 1s, from:0, to:1) => card.transformer.position.x
)A", "selftest:value-none-ok", local);
        t.truth("a modifier that takes no value passes when written bare",
                !hasCode(noneOk.diags, 2015));
    }

    // ---- 4. .wmb 写出去再读回来，字段不许变 ----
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
card.window.ifBind =()= 600ms true
card.window.targetTitle =()= 650ms "wm01test"
bindWindow(700ms, "wm01test", fuzzy:true) => card.window
selfGenerate(900ms) => card.window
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
                // 选取方式名走头部一格：名字进文件，种子值不进
                t.truth("seed source survives the file", back.seedSource == L.prog.seedSource);
                t.truth("seed value is not in the static area", L.prog.seedSource == "default");

                bool initsSame = back.inits.size() == L.prog.inits.size();
                if (initsSame) {
                    for (size_t i = 0; i < back.inits.size(); ++i) {
                        const InitEntry& a = L.prog.inits[i];
                        const InitEntry& b = back.inits[i];
                        if (a.path != b.path || a.fromChart != b.fromChart ||
                            !sameVal(a.value, b.value)) {
                            initsSame = false;
                            break;
                        }
                    }
                }
                // --compile 与 --dump 要一字不差，靠的就是 fromChart 与值类型都进了文件
                t.truth("init entries match field by field", initsSame);

                bool eventsSame = back.events.size() == L.prog.events.size();
                if (eventsSame) {
                    for (size_t i = 0; i < back.events.size(); ++i) {
                        if (!sameEvent(L.prog.events[i], back.events[i])) {
                            eventsSame = false;
                            break;
                        }
                    }
                }
                t.truth("event fields match field by field", eventsSame);

                const double times[5] = {0.0, 400.0, 600.0, 700.0, 1000.0};
                for (double at : times) {
                    const auto a = sampleAt(L.prog, at);
                    const auto b = sampleAt(back, at);
                    bool same = (a.size() == b.size());
                    if (same) {
                        for (size_t i = 0; i < a.size(); ++i) {
                            if (a[i].first != b[i].first || !sameVal(a[i].second, b[i].second)) {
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

    // ---- 5. 同一份谱面编译两次，结果必须一样；事件按时刻有序 ----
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
        bool same = one.prog.tracks.size() == two.prog.tracks.size() &&
                    one.prog.events.size() == two.prog.events.size();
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
        if (same) {
            for (size_t i = 0; i < one.prog.events.size(); ++i) {
                if (!sameEvent(one.prog.events[i], two.prog.events[i])) {
                    same = false;
                    break;
                }
            }
        }
        t.truth("two compiles agree", same);
        t.near("two tracks, one parameter", static_cast<double>(one.prog.tracks.size()), 2.0);
        t.near("the second track wins at 600ms",
               sample(one.prog, 600.0, "a.transformer.position.x"), 0.8);

        bool sorted = true;
        for (size_t i = 1; i < one.prog.events.size(); ++i) {
            if (one.prog.events[i].time < one.prog.events[i - 1].time) sorted = false;
        }
        t.truth("events come out sorted by time", sorted);
    }

    // ---- 6. 采样表：烘出来的表必须和现算的值一致，存下去再读回来也一样 ----
    std::printf("[6] sampled table\n");
    {
        const char* src = R"A(
#lang 1
generateObject(p){
  attachComponent(transformer, position:(0.1, 0.2, 0))
  attachComponent(window, size:(200, 300), displayOffset:(-100, -150, 0))
}
begin
animate(0ms, 400ms, from:0, to:1) => p.transformer.position.x
animate(200ms, 600ms, from:300, to:500) => p.window.size.width
)A";
        const Loaded L = loadSource(src, "selftest:wma", kernel);
        t.truth("chart compiles for baking", errorCount(L.diags) == 0);

        const Sampled sm = bake(L.prog, 10.0);
        const double duration = programDuration(L.prog);
        t.near("table duration", sm.duration, duration);
        t.near("table step", sm.step, 10.0);
        t.near("table keeps the moving parameter",
               numAt(sampleAt(sm, 200.0), "p.transformer.position.x", std::nan("")), 0.5);
        t.near("table keeps the still parameter",
               numAt(sampleAt(sm, 550.0), "p.window.size.width", std::nan("")), 475.0);

        bool agree = true;
        const double times[6] = {0.0, 100.0, 200.0, 250.0, 400.0, 600.0};
        for (double at : times) {
            const Frame a = sampleAt(L.prog, at);
            const Frame b = sampleAt(sm, at);
            for (const auto& kv : a) {
                if (kv.second.kind != ValKind::num) continue;
                if (std::fabs(numAt(b, kv.first, std::nan("")) - kv.second.num) > 1e-9) {
                    agree = false;
                    break;
                }
            }
            if (!agree) break;
        }
        t.truth("baked numbers follow the chart", agree);

        const Frame f300 = sampleAt(sm, 300.0);
        const Val*  flag = valAt(f300, "p.window.ifBind");
        t.truth("flags stay flags in a table", flag != nullptr && flag->kind == ValKind::boo);

        const std::string path = tempPathOf("wm01-selftest.wma");
        std::string err;
        t.truth("table writes", writeWma(sm, path, err));
        Sampled back;
        const bool read = readWma(path, back, err);
        t.truth("table reads back", read);
        std::remove(path.c_str());

        t.near("round trip keeps the step", back.step, sm.step);
        t.near("round trip keeps the channel count",
               static_cast<double>(back.channels.size()),
               static_cast<double>(sm.channels.size()));
        bool sameVals = true;
        const double at2[4] = {0.0, 130.0, 380.0, 520.0};
        for (double at : at2) {
            const Frame a = sampleAt(sm, at);
            const Frame b = sampleAt(back, at);
            if (a.size() != b.size()) {
                sameVals = false;
                break;
            }
            for (size_t i = 0; i < a.size(); ++i) {
                if (a[i].first != b[i].first || !sameVal(a[i].second, b[i].second)) {
                    sameVals = false;
                    break;
                }
            }
            if (!sameVals) break;
        }
        t.truth("round trip keeps every value", sameVals);

        // 自建窗口在表里只剩"谁、什么时候"——渲染器不需要知道别的
        const Loaded W2 = loadSource(R"A(
#lang 1
generateObject(own){
  attachComponent(transformer, position:(0.5, 0.5, 0))
  attachComponent(window, size:(100, 100))
}
begin
selfGenerate(150ms) => own.window
)A", "selftest:wma2", kernel);
        const Sampled s2 = bake(W2.prog, 10.0);
        t.near("own window counted", static_cast<double>(s2.ownWindows.size()), 1.0);
        t.near("own window time",
               s2.ownWindows.empty() ? -1.0 : s2.ownWindows[0].start, 150.0);
        bool arranged = false;
        for (const SampledObject& o : s2.objects) {
            if (o.name == "own" && o.arranged) arranged = true;
        }
        t.truth("a chart that arranges its own window says so", arranged);
    }

    std::printf("\n%d passed, %d failed\n", t.pass, t.fail);
    return t.fail;
}

} // namespace wm
