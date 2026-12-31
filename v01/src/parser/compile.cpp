#include "compile.h"
#include "emit.h"
#include "expr.h"

#include "defaults.h"
#include "timeunit.h"
#include "verbs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace wm {

namespace {

// 时间基准：`<组件:对象>`——修饰词名是个组件名、参数是个对象名，意思是
// "这一段按这个对象上那个组件的值来解释"。哪个组件能当时间基准、它的值怎么读，
// 全在 feature/timeunit.cpp（docs/FEATURES.md），解析器不问。
// 不写就取全局基准。
ClockSpec clockOf(const Stmt& s, const World& world, std::vector<Diag>& diags) {
    for (const Modifier& m : s.mods) {
        if (!isTimeBasisComponent(m.name)) continue;
        if (!m.hasValue || m.value.kind != VKind::ident) {
            push(diags, Layer::wm, Level::error, 2061, m.line, m.col,
                 "'<" + m.name + ":…>' needs an object name");
            return ClockSpec{};
        }
        const ObjectDef* obj = world.find(m.value.text);
        if (!obj) {
            push(diags, Layer::pre, Level::error, 2011, m.line, m.col,
                 "no such object '" + m.value.text + "'");
            return ClockSpec{};
        }
        if (!hasComponent(*obj, m.name)) {
            push(diags, Layer::pre, Level::error, 2013, m.line, m.col,
                 "object '" + obj->name + "' has no '" + m.name + "' component");
            return ClockSpec{};
        }
        ClockSpec spec;
        timeBasisOf(m.name, *obj, spec);
        return spec;
    }
    return ClockSpec{};
}

// 一个值读成绝对时刻（ms）：绝对 = origin + 读数 × 单位长度（唯一换算式）
bool toAbsoluteMs(const Value& v, const ClockSpec& ctx, double& out, std::vector<Diag>& diags) {
    if (v.kind != VKind::number) {
        push(diags, Layer::wm, Level::error, 2062, v.line, v.col,
             "a time must be a number with a unit");
        return false;
    }
    const std::string unit = v.unit.empty() ? ctx.unit : v.unit;
    double len = 1.0;
    if (!unitLength(unit, ctx.bpm, len)) {
        push(diags, Layer::wm, Level::error, 2060, v.line, v.col,
             "unknown time unit '" + unit + "'");
        return false;
    }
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

    const ClockSpec ctx = clockOf(s, world, diags);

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

    const ClockSpec ctx = clockOf(s, world, diags);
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

// 动作动词的通用前置：解析器只做与具体功能无关的四件事——宾语是"对象.组件"两段、
// 对象存在、组件挂着、第一个位置参数换算成绝对时刻。剩下的全交给 feature 的方案。
void runVerbPlan(const Stmt& s, const World& world, Program& prog, std::vector<Diag>& diags,
                 const VerbPlanDef& plan) {
    // 宾语该指哪个组件由方案自己说（plan.component），解析器不认识组件名
    if (!s.hasObject || s.objectPath.size() != 2 || s.objectPath[1] != plan.component) {
        push(diags, Layer::wm, Level::error, 2063, s.line, s.col,
             "'" + s.head + "' targets the '" + plan.component + "' component: '=> obj." +
                 plan.component + "'");
        return;
    }
    const std::string object = s.objectPath[0];
    const std::string comp   = s.objectPath[1];

    const ObjectDef* obj = world.find(object);
    if (!obj) {
        push(diags, Layer::pre, Level::error, 2011, s.line, s.col,
             "no such object '" + object + "'");
        return;
    }
    if (!hasComponent(*obj, comp)) {
        push(diags, Layer::wm, Level::error, 2067, s.line, s.col,
             "object '" + obj->name + "' has no '" + comp + "' component");
        return;
    }

    VerbCall call{s, world, object, comp, 0.0, {}, {}, prog, diags};
    for (const Arg& a : s.args) {
        if (a.key.empty()) call.positional.push_back(&a);
        else               call.named.push_back(&a);
    }
    if (call.positional.empty()) {
        push(diags, Layer::wm, Level::error, 2066, s.line, s.col,
             "'" + s.head + "' needs a time as its first argument: " + s.head + "(500ms, …)");
        return;
    }
    const ClockSpec spec = clockOf(s, world, diags);
    if (!toAbsoluteMs(call.positional[0]->value, spec, call.at, diags)) return;
    plan.plan(call);
}

// 初值表：每个对象此刻的样子。组件参数长什么样、默认值多少、元组怎么拆，
// 全在 feature/defaults.cpp 的叶子表里——解析器只照顺序抄进缓冲区。
void buildInits(const World& world, Program& prog) {
    for (const ObjectDef& o : world.objects) {
        std::vector<InitEntry> vals = initialValues(o);
        for (InitEntry& e : vals) prog.inits.push_back(std::move(e));
    }
}
} // namespace

// 功能实现方写缓冲区只用这两个（parser/emit.h）。
// 这里造出来的是**动作**，不是动词：动词名到此为止，`emitSet` / `emitSpawn` 只管
// "哪一刻、哪个参数、变成什么"（docs/WMB.md §0.1）。所以一个动词可以产好几条，
// 也可以一条都不产（编译期的事落在初值表里）。
void emitSet(Program& prog, double time, std::string path, Val value, const Stmt& where) {
    Event ev;
    ev.time  = time;
    ev.kind  = EventKind::set;
    ev.path  = std::move(path);
    ev.value = std::move(value);
    ev.line  = where.line;
    ev.col   = where.col;
    prog.events.push_back(std::move(ev));
}

void emitSpawn(Program& prog, double time, std::string object, const Stmt& where) {
    Event ev;
    ev.time   = time;
    ev.kind   = EventKind::spawn;
    ev.object = std::move(object);
    ev.line   = where.line;
    ev.col    = where.col;
    prog.events.push_back(std::move(ev));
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
        // 自带方案的动词一律交出去：解析器只做前置检查与时刻换算，
        // 一个动词归约成几条动作由方案自己定（docs/FEATURES.md、WMB.md §0.1）
        if (s.hasHead) {
            if (const VerbPlanDef* plan = findVerbPlan(s.head)) {
                runVerbPlan(s, world, prog, diags, *plan);
                continue;
            }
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
