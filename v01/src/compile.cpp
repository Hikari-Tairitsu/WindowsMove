#include "compile.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace wm {

namespace {

constexpr double kDefaultBpm    = 120.0;
constexpr double kDefaultOrigin = 0.0;    // v0.1 里对象的生成时刻都在 0

// 时间读法的上下文：一个 clock 能给的就这两样（详情 docs/COMPONENTS.md §3）
struct ClockCtx {
    double      origin = kDefaultOrigin;
    double      bpm    = kDefaultBpm;
    std::string unit   = "ms";          // 数字不写后缀时按这个解释
};

bool unitLen(const std::string& unit, double bpm, double& len, std::vector<Diag>& diags,
             const Value& where) {
    if (unit.empty() || unit == "ms") { len = 1.0; return true; }
    if (unit == "s")   { len = 1000.0;   return true; }
    if (unit == "m")   { len = 60000.0;  return true; }
    if (unit == "b")   { len = 60000.0 / bpm; return true; }
    push(diags, Layer::wm, Level::error, 2060, where.line, where.col,
         "unknown time unit '" + unit + "'");
    return false;
}

// `<clock:对象>` 说这一段按哪个计时器读；不写就取全局基准
ClockCtx clockOf(const Stmt& s, const World& world, std::vector<Diag>& diags) {
    ClockCtx ctx;
    for (const Modifier& m : s.mods) {
        if (m.name != "clock") continue;
        if (!m.hasValue || m.value.kind != VKind::ident) {
            push(diags, Layer::wm, Level::error, 2061, m.line, m.col,
                 "'<clock:…>' needs an object name that carries a clock");
            return ctx;
        }
        const ObjectDef* obj = world.find(m.value.text);
        if (!obj) {
            push(diags, Layer::pre, Level::error, 2011, m.line, m.col,
                 "no such object '" + m.value.text + "'");
            return ctx;
        }
        if (!World::hasComponent(*obj, "clock")) {
            push(diags, Layer::pre, Level::error, 2013, m.line, m.col,
                 "object '" + obj->name + "' has no clock");
            return ctx;
        }
        if (const Value* v = obj->init("clock", "origin")) {
            if (v->kind == VKind::number) ctx.origin = v->num;
        }
        if (const Value* v = obj->init("clock", "bpm")) {
            if (v->kind == VKind::number && v->num > 0.0) ctx.bpm = v->num;
        }
        if (const Value* v = obj->init("clock", "unit")) {
            if (v->kind == VKind::ident) ctx.unit = v->text;
            else if (v->kind == VKind::str) ctx.unit = v->text;
        }
        return ctx;
    }
    return ctx;
}

// 一个值读成绝对时刻（ms）：绝对 = origin + 读数 × 单位长度
bool toAbsoluteMs(const Value& v, const ClockCtx& ctx, double& out, std::vector<Diag>& diags) {
    if (v.kind != VKind::number) {
        push(diags, Layer::wm, Level::error, 2062, v.line, v.col,
             "a time must be a number with a unit");
        return false;
    }
    const std::string unit = v.unit.empty() ? ctx.unit : v.unit;
    double len = 1.0;
    if (!unitLen(unit, ctx.bpm, len, diags, v)) return false;
    out = ctx.origin + v.num * len;
    return true;
}

std::string joinPath(const std::vector<std::string>& parts, size_t from) {
    std::string out;
    for (size_t i = from; i < parts.size(); ++i) {
        if (i > from) out.push_back('.');
        out += parts[i];
    }
    return out;
}

// true / false 两种写法都认，数字非零也算真
bool asBool(const Value& v, bool& out) {
    if (v.kind == VKind::ident) {
        if (v.text == "true")  { out = true;  return true; }
        if (v.text == "false") { out = false; return true; }
        return false;
    }
    if (v.kind == VKind::number) { out = (v.num != 0.0); return true; }
    return false;
}

// 右边能直接写下的东西：数、true/false、字符串、裸名字
bool asVal(const Value& v, Val& out) {
    if (v.kind == VKind::number) { out = numVal(v.num); return true; }
    if (v.kind == VKind::str)    { out = textVal(v.text); return true; }
    if (v.kind == VKind::ident) {
        bool b = false;
        if (asBool(v, b)) { out = boolVal(b); return true; }
        out = textVal(v.text);
        return true;
    }
    return false;
}

void emitSet(Program& prog, double time, std::string path, Val value, const Stmt& s) {
    Event ev;
    ev.time  = time;
    ev.kind  = EventKind::set;
    ev.path  = std::move(path);
    ev.value = std::move(value);
    ev.line  = s.line;
    ev.col   = s.col;
    prog.events.push_back(std::move(ev));
}

void compileAnimate(const Stmt& s, const World& world, const SymTable& sym, Program& prog,
                    std::vector<Diag>& diags) {
    if (!s.hasObject || s.objectPath.size() < 2) {
        push(diags, Layer::wm, Level::error, 2050, s.line, s.col,
             "animate needs '=> object.component.member'");
        return;
    }
    if (s.objectPath.size() < 3) {
        push(diags, Layer::wm, Level::error, 2053, s.line, s.col,
             "animate targets one member, not a whole component or structure: '" +
                 joinPath(s.objectPath, 0) + "'");
        return;
    }

    Track tr;
    tr.object   = s.objectPath[0];
    tr.param.assign(s.objectPath.begin() + 1, s.objectPath.end());
    tr.pathText = joinPath(s.objectPath, 0);
    tr.line     = s.line;
    tr.col      = s.col;
    if (const ObjectDef* obj = world.find(tr.object)) tr.objectId = obj->id;

    const ClockCtx ctx = clockOf(s, world, diags);

    std::vector<const Value*> times;
    const Value* fromV = nullptr;
    const Value* toV   = nullptr;
    const Value* exprV = nullptr;
    for (const Arg& a : s.args) {
        if (a.key.empty()) times.push_back(&a.value);
        else if (a.key == "from") fromV = &a.value;
        else if (a.key == "to")   toV   = &a.value;
        else if (a.key == "expr") exprV = &a.value;
        else {
            push(diags, Layer::wm, Level::error, 2055, a.value.line, a.value.col,
                 "animate does not take '" + a.key + "': it takes from / to / expr");
        }
    }
    if (times.size() < 2) {
        push(diags, Layer::wm, Level::error, 2051, s.line, s.col,
             "animate needs two times: animate(start, end, …)");
        return;
    }
    if (!toAbsoluteMs(*times[0], ctx, tr.start, diags)) return;
    if (!toAbsoluteMs(*times[1], ctx, tr.end, diags)) return;
    if (tr.end < tr.start) {
        push(diags, Layer::wm, Level::error, 2054, s.line, s.col,
             "animate ends before it starts");
        return;
    }

    if (exprV && (fromV || toV)) {
        push(diags, Layer::wm, Level::error, 2059, s.line, s.col,
             "animate takes either expr or from/to, not both");
        return;
    }
    if (exprV) {
        tr.kind = TrackKind::expr;
        tr.expr = parseExpr(*exprV, sym, diags);
        if (!tr.expr.ok) return;
    } else if (fromV && toV) {
        tr.kind = TrackKind::fromTo;
        if (fromV->kind != VKind::number || toV->kind != VKind::number) {
            push(diags, Layer::wm, Level::error, 2056, s.line, s.col,
                 "from and to must be numbers");
            return;
        }
        tr.from = fromV->num;
        tr.to   = toV->num;
    } else {
        push(diags, Layer::wm, Level::error, 2052, s.line, s.col,
             "animate needs from and to, or an expr");
        return;
    }

    // 轨道一造出来就报一个事件："从这一刻起，这个参数交给第 i 条轨道"
    Event ev;
    ev.time  = tr.start;
    ev.kind  = EventKind::track;
    ev.track = static_cast<int>(prog.tracks.size());
    ev.line  = s.line;
    ev.col   = s.col;
    prog.tracks.push_back(std::move(tr));
    prog.events.push_back(std::move(ev));
}

void compileAssign(const Stmt& s, const World& world, Program& prog, std::vector<Diag>& diags) {
    if (s.objectPath.size() < 3) {
        push(diags, Layer::wm, Level::error, 2057, s.line, s.col,
             "'=()=' targets one member: '" + joinPath(s.objectPath, 0) + "'");
        return;
    }
    if (!s.hasAssignTime) {
        push(diags, Layer::wm, Level::warn, 3005, s.line, s.col,
             "'=()=' without a time does nothing in v0.1");
        return;
    }
    if (s.assignValues.empty()) {
        push(diags, Layer::wm, Level::warn, 3006, s.line, s.col,
             "'=()=' that only moves the clock is not implemented in v0.1");
        return;
    }

    const ClockCtx ctx = clockOf(s, world, diags);
    double at = 0.0;
    if (!toAbsoluteMs(s.assignTime, ctx, at, diags)) return;

    Val v;
    if (!asVal(s.assignValues[0], v)) {
        push(diags, Layer::wm, Level::error, 2058, s.assignValues[0].line,
             s.assignValues[0].col,
             "'=()=' sets a number, true/false, or a string");
        return;
    }
    if (s.assignValues.size() > 1) {
        push(diags, Layer::wm, Level::error, 2058, s.assignValues[1].line,
             s.assignValues[1].col, "a member holds one value: too many after '=()='");
        return;
    }

    emitSet(prog, at, joinPath(s.objectPath, 0), std::move(v), s);
}

// 窗口那三件活（COMPONENTS.md §2）。前两件是把窗口的状态改掉——赋值，不是新动作：
//   bindWindow   先写标题与匹配方式，最后把 ifBind 置真（顺序定了，播放器翻转时读到的是齐的）
//   unbindWindow 把 ifBind 置假
// selfGenerate 是真造一个窗口，那就发一个 spawn 事件。
void compileWindowOp(const Stmt& s, const World& world, Program& prog, std::vector<Diag>& diags) {
    if (!s.hasObject || s.objectPath.size() != 2 || s.objectPath[1] != "window") {
        push(diags, Layer::wm, Level::error, 2063, s.line, s.col,
             "'" + s.head + "' targets a window component: '=> obj.window'");
        return;
    }
    const std::string object = s.objectPath[0];
    const ObjectDef*  obj    = world.find(object);
    if (!obj) {
        push(diags, Layer::pre, Level::error, 2011, s.line, s.col,
             "no such object '" + object + "'");
        return;
    }
    if (!World::hasComponent(*obj, "window")) {
        push(diags, Layer::wm, Level::error, 2067, s.line, s.col,
             "object '" + obj->name + "' has no window");
        return;
    }

    const ClockCtx ctx = clockOf(s, world, diags);

    const Value* timeV  = nullptr;
    const Value* titleV = nullptr;
    const Value* fuzzyV = nullptr;
    for (const Arg& a : s.args) {
        if (a.key.empty()) {
            // 第一个位置参数是时刻，第二个是标题；再多就是写了不用，不报错
            if (!timeV)      timeV  = &a.value;
            else if (!titleV) titleV = &a.value;
        } else if (a.key == "fuzzy") {
            fuzzyV = &a.value;
        } else {
            push(diags, Layer::wm, Level::error, 2066, a.value.line, a.value.col,
                 "'" + s.head + "' does not take '" + a.key + "'");
        }
    }
    if (!timeV) {
        push(diags, Layer::wm, Level::error, 2066, s.line, s.col,
             "'" + s.head + "' needs a time: " + s.head + "(500ms, …)");
        return;
    }
    double at = 0.0;
    if (!toAbsoluteMs(*timeV, ctx, at, diags)) return;

    const std::string base = object + ".window.";

    if (s.head == "bindWindow") {
        if (!titleV || titleV->kind != VKind::str) {
            push(diags, Layer::wm, Level::error, 2066, s.line, s.col,
                 "bindWindow needs a title: bindWindow(500ms, \"窗口标题\")");
            return;
        }
        bool fuzzy = false;
        if (fuzzyV && !asBool(*fuzzyV, fuzzy)) {
            push(diags, Layer::wm, Level::error, 2068, fuzzyV->line, fuzzyV->col,
                 "'fuzzy' is true or false");
            return;
        }
        emitSet(prog, at, base + "targetTitle", textVal(titleV->text), s);
        emitSet(prog, at, base + "ifFuzzy", boolVal(fuzzy), s);
        emitSet(prog, at, base + "ifBind", boolVal(true), s);
        return;
    }
    if (s.head == "unbindWindow") {
        emitSet(prog, at, base + "ifBind", boolVal(false), s);
        return;
    }
    Event ev;
    ev.time   = at;
    ev.kind   = EventKind::spawn;
    ev.object = object;
    ev.line   = s.line;
    ev.col    = s.col;
    prog.events.push_back(std::move(ev));
}

// 初值表：每个对象此刻的样子。数按元组拆、布尔与字符串照写。
void buildInits(const World& world, Program& prog) {
    for (const ObjectDef& o : world.objects) {
        const struct { const char* comp; const char* member; double def; } kLeaves[] = {
            {"transformer", "position.x", 0.0},
            {"transformer", "position.y", 0.0},
            {"transformer", "position.z", 0.0},
        };
        for (const auto& l : kLeaves) {
            if (!World::hasComponent(o, l.comp)) continue;
            InitEntry e;
            e.path  = o.name + "." + l.comp + "." + l.member;
            e.value = numVal(l.def);
            // position 是元组给的：按 x/y/z 拆开取值
            if (const Value* v = o.init(l.comp, "position")) {
                if ((v->kind == VKind::tuple || v->kind == VKind::params) && v->items.size() >= 1) {
                    const char   axis = l.member[9];   // "position." 之后那个字母
                    const size_t idx  = (axis == 'x') ? 0 : (axis == 'y' ? 1 : 2);
                    if (idx < v->items.size() && v->items[idx].kind == VKind::number) {
                        e.value = numVal(v->items[idx].num);
                        e.fromChart = true;
                    }
                }
            }
            prog.inits.push_back(std::move(e));
        }

        if (!World::hasComponent(o, "window")) continue;

        {
            const char* names[] = {"height", "width"};
            const double defs[] = {480.0, 640.0};   // 谱面没给时的兜底
            for (int i = 0; i < 2; ++i) {
                InitEntry e;
                e.path  = o.name + ".window.size." + names[i];
                e.value = numVal(defs[i]);
                if (const Value* v = o.init("window", "size")) {
                    if ((v->kind == VKind::tuple || v->kind == VKind::params) &&
                        static_cast<size_t>(i) < v->items.size() &&
                        v->items[static_cast<size_t>(i)].kind == VKind::number) {
                        e.value = numVal(v->items[static_cast<size_t>(i)].num);
                        e.fromChart = true;
                    }
                }
                prog.inits.push_back(std::move(e));
            }

            // displayOffset：窗口左上角相对 transformer.position 的像素偏移，默认 (0,0,0)
            const char* offAxes[] = {"x", "y", "z"};
            for (int i = 0; i < 3; ++i) {
                InitEntry e;
                e.path  = o.name + ".window.displayOffset." + offAxes[i];
                e.value = numVal(0.0);
                if (const Value* v = o.init("window", "displayOffset")) {
                    if ((v->kind == VKind::tuple || v->kind == VKind::params) &&
                        static_cast<size_t>(i) < v->items.size() &&
                        v->items[static_cast<size_t>(i)].kind == VKind::number) {
                        e.value = numVal(v->items[static_cast<size_t>(i)].num);
                        e.fromChart = true;
                    }
                }
                prog.inits.push_back(std::move(e));
            }
        }

        // 窗口怎么活：一开始就写在对象上的状态。给了标题而 ifBind 是假，就只是"记着"、
        // 不用它——不报错：参量是写不写、用不用的问题。
        {
            InitEntry e;
            e.path  = o.name + ".window.ifBind";
            e.value = boolVal(false);
            if (const Value* v = o.init("window", "ifBind")) {
                bool b = false;
                if (asBool(*v, b)) { e.value = boolVal(b); e.fromChart = true; }
            }
            prog.inits.push_back(std::move(e));

            InitEntry t;
            t.path  = o.name + ".window.targetTitle";
            t.value = textVal("");
            if (const Value* v = o.init("window", "targetTitle")) {
                if (v->kind == VKind::str) { t.value = textVal(v->text); t.fromChart = true; }
            }
            prog.inits.push_back(std::move(t));

            InitEntry f;
            f.path  = o.name + ".window.ifFuzzy";
            f.value = boolVal(false);
            if (const Value* v = o.init("window", "ifFuzzy")) {
                bool b = false;
                if (asBool(*v, b)) { f.value = boolVal(b); f.fromChart = true; }
            }
            prog.inits.push_back(std::move(f));
        }
    }
}

void setIn(Frame& frame, const std::string& path, const Val& value) {
    for (auto& kv : frame) {
        if (kv.first == path) {
            kv.second = value;
            return;
        }
    }
    frame.emplace_back(path, value);
}

} // namespace

Val numVal(double v) {
    Val x;
    x.kind = ValKind::num;
    x.num  = v;
    return x;
}

Val boolVal(bool v) {
    Val x;
    x.kind = ValKind::boo;
    x.boo  = v;
    return x;
}

Val textVal(std::string s) {
    Val x;
    x.kind = ValKind::text;
    x.text = std::move(s);
    return x;
}

bool sameVal(const Val& a, const Val& b) {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
    case ValKind::num:  return a.num == b.num;
    case ValKind::boo:  return a.boo == b.boo;
    case ValKind::text: return a.text == b.text;
    }
    return false;
}

std::string valText(const Val& v) {
    switch (v.kind) {
    case ValKind::num: {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%g", v.num);
        return buf;
    }
    case ValKind::boo:
        return v.boo ? "true" : "false";
    case ValKind::text:
        return "\"" + v.text + "\"";
    }
    return "?";
}

double trackValue(const Track& tr, double t) {
    const double span = tr.end - tr.start;
    double u = (span <= 0.0) ? 1.0 : (t - tr.start) / span;
    u = u < 0.0 ? 0.0 : (u > 1.0 ? 1.0 : u);

    if (tr.kind == TrackKind::fromTo) return tr.from + (tr.to - tr.from) * u;
    return evalExpr(tr.expr, t, u);
}

Frame sampleAt(const Program& prog, double t) {
    Frame out;
    out.reserve(prog.inits.size() + prog.tracks.size());
    for (const InitEntry& e : prog.inits) out.emplace_back(e.path, e.value);

    for (const Event& ev : prog.events) {
        if (ev.time > t) break;                 // 事件表按时刻排好，后面的都不用看
        if (ev.kind == EventKind::track) {
            if (ev.track < 0 || static_cast<size_t>(ev.track) >= prog.tracks.size()) continue;
            const Track& tr = prog.tracks[static_cast<size_t>(ev.track)];
            setIn(out, tr.pathText, numVal(trackValue(tr, t)));
        } else if (ev.kind == EventKind::set) {
            setIn(out, ev.path, ev.value);
        }
    }
    return out;
}

double numAt(const Frame& frame, const std::string& path, double def) {
    for (const auto& kv : frame) {
        if (kv.first != path) continue;
        return kv.second.kind == ValKind::num ? kv.second.num : def;
    }
    return def;
}

const Val* valAt(const Frame& frame, const std::string& path) {
    for (const auto& kv : frame) {
        if (kv.first == path) return &kv.second;
    }
    return nullptr;
}

void compileChart(const std::vector<Stmt>& stmts, const World& world, const SymTable& sym,
                  Program& prog, std::vector<Diag>& diags) {
    prog.objects = world.objects;
    buildInits(world, prog);

    bool afterBegin = false;
    for (const Stmt& s : stmts) {
        if (s.hasHead && s.head == "begin") {
            afterBegin = true;
            continue;
        }
        if (s.hasHead && s.head.rfind('#', 0) == 0) continue;
        if (!afterBegin) continue;      // 初始化段归预处理，这里只管谱面段

        if (s.block) {
            push(diags, Layer::pre, Level::warn, 3010, s.line, s.col,
                 "blocks are not compiled in v0.1");
        }

        if (s.hasHead && s.head == "animate") {
            compileAnimate(s, world, sym, prog, diags);
            continue;
        }
        if (s.isAssign) {
            compileAssign(s, world, prog, diags);
            continue;
        }
        if (s.hasHead && (s.head == "bindWindow" || s.head == "unbindWindow" ||
                          s.head == "selfGenerate")) {
            compileWindowOp(s, world, prog, diags);
            continue;
        }
        if (s.hasHead && (s.head == "generateObject" || s.head == "attachComponent")) {
            push(diags, Layer::pre, Level::warn, 3011, s.line, s.col,
                 "'" + s.head + "' after 'begin' is not scheduled in v0.1");
            continue;
        }
        if (s.hasHead && s.head == "removeObject") {
            push(diags, Layer::pre, Level::warn, 3012, s.line, s.col,
                 "'removeObject' is not implemented in v0.1");
            continue;
        }
        if (s.hasHead) {
            // 名字在符号表里（否则链接层已经报过），但这一版不排它——说出来，别当没看见
            push(diags, Layer::wm, Level::warn, 3013, s.line, s.col,
                 "'" + s.head + "' is not scheduled in v0.1");
        }
    }

    // 事件按时刻排；同一刻保持书写顺序（顺序就是语义，不去猜依赖）
    std::stable_sort(prog.events.begin(), prog.events.end(),
                     [](const Event& a, const Event& b) { return a.time < b.time; });
}

} // namespace wm
