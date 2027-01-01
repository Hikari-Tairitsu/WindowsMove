#include "compile.h"
#include "emit.h"
#include "expr.h"

#include "defaults.h"
#include "modifier.h"
#include "timeunit.h"
#include "verbs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <string>

namespace wm {

namespace {

// 三层栈的"块层"（docs/COMPILER.md §2.4）：块头 `<clock:…>` 定下的时间基准，
// 往下传给块内语句；语句自己写了一个就盖掉它（跨层覆盖，不拼接）。
struct Ctx {
    bool      hasClock = false;
    ClockSpec clock;
};

// 本句自己写的 `<clock:…>`：有就填 out 并返回 true。
// 写坏了也算"有"——这一层就此定死，不再往下看成继承来的那个（错已经说过了）。
bool ownClock(const Stmt& s, const World& world, ClockSpec& out, std::vector<Diag>& diags) {
    for (const Modifier& m : s.mods) {
        if (!isTimeBasisComponent(m.name)) continue;
        if (!m.hasValue || m.value.kind != VKind::ident) {
            push(diags, Layer::wm, Level::error, 2061, m.line, m.col,
                 "'<" + m.name + ":…>' needs an object name");
            return true;
        }
        const ObjectDef* obj = world.find(m.value.text);
        if (!obj) {
            push(diags, Layer::pre, Level::error, 2011, m.line, m.col,
                 "no such object '" + m.value.text + "'");
            return true;
        }
        if (!hasComponent(*obj, m.name)) {
            push(diags, Layer::pre, Level::error, 2013, m.line, m.col,
                 "object '" + obj->name + "' has no '" + m.name + "' component");
            return true;
        }
        timeBasisOf(m.name, *obj, out);
        return true;
    }
    return false;
}

// 这一句该按哪个时间基准解释：本句写了就用自己的，否则用块层的，再否则用全局默认
ClockSpec clockOf(const Stmt& s, const World& world, const Ctx& inherited,
                  std::vector<Diag>& diags) {
    ClockSpec own;
    if (ownClock(s, world, own, diags)) return own;
    if (inherited.hasClock) return inherited.clock;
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

// 这条语句上的修饰词里，登记了却在 v0.1 不改变结果的，明说一句（WM3015）。
// 不认识的修饰词已经由预处理报了 LNK2011，这里不重报。
void warnUnappliedModifiers(const Stmt& s, const SymTable& sym, std::vector<Diag>& diags) {
    for (const Modifier& m : s.mods) {
        if (!sym.find(m.name, SymKind::modifier)) continue;
        if (modifierAffectsCompile(m.name)) continue;
        push(diags, Layer::wm, Level::warn, 3015, m.line, m.col,
             "'<" + m.name + ">' is registered but changes nothing in v0.1");
    }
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

std::string joinPath(const std::vector<std::string>& parts, size_t from) {
    std::string out;
    for (size_t i = from; i < parts.size(); ++i) {
        if (i > from) out.push_back('.');
        out += parts[i];
    }
    return out;
}

void compileAssign(const Stmt& s, const World& world, Program& prog, std::vector<Diag>& diags,
                   const Ctx& ctx) {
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

    const ClockSpec spec = clockOf(s, world, ctx, diags);
    double at = 0.0;
    if (!toAbsoluteMs(s.assignTime, spec, at, diags)) return;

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

// 动作动词的通用前置：解析器只做与具体功能无关的四件事——宾语分段（第一段对象、
// 第二段组件、后面是成员）、对象存在、组件挂着、（按方案声明的个数）把位置参数
// 换算成绝对时刻，外加把值是 `$…$` 的参数解析成表达式。剩下的全交给 feature 的方案。
void runVerbPlan(const Stmt& s, const World& world, const SymTable& sym, Program& prog,
                 std::vector<Diag>& diags, const VerbPlanDef& plan, const Ctx& ctx) {
    VerbCall call{s, world, {}, {}, {}, 0.0, {}, {}, {}, {}, prog, diags};

    if (s.objectPath.size() >= 2) {
        call.object    = s.objectPath[0];
        call.component = s.objectPath[1];
        call.rest.assign(s.objectPath.begin() + 2, s.objectPath.end());
    }

    if (plan.target == VerbTarget::component) {
        // 宾语必须正好「对象.组件」，且组件就是方案登记的那个（解析器不认识组件名）
        if (s.objectPath.size() != 2 || call.component != plan.component) {
            push(diags, Layer::wm, Level::error, 2063, s.line, s.col,
                 "'" + s.head + "' targets the '" + plan.component + "' component: '=> obj." +
                     plan.component + "'");
            return;
        }
        const ObjectDef* obj = world.find(call.object);
        if (!obj) {
            push(diags, Layer::pre, Level::error, 2011, s.line, s.col,
                 "no such object '" + call.object + "'");
            return;
        }
        if (!hasComponent(*obj, call.component)) {
            push(diags, Layer::wm, Level::error, 2067, s.line, s.col,
                 "object '" + obj->name + "' has no '" + call.component + "' component");
            return;
        }
    } else {
        // member：宾语够长时先把前两段查掉；不够长的由方案自己报它的码（WM2050 / WM2053）
        if (s.objectPath.size() >= 2) {
            const ObjectDef* obj = world.find(call.object);
            if (!obj) {
                push(diags, Layer::pre, Level::error, 2011, s.line, s.col,
                     "no such object '" + call.object + "'");
                return;
            }
            if (!hasComponent(*obj, call.component)) {
                push(diags, Layer::wm, Level::error, 2067, s.line, s.col,
                     "object '" + obj->name + "' has no '" + call.component + "' component");
                return;
            }
        }
    }

    for (const Arg& a : s.args) {
        if (a.key.empty()) call.positional.push_back(&a);
        else               call.named.push_back(&a);
    }

    // 值是表达式的参数先解析好，按 stmt.args 的下标对齐（方案自己知道哪个键要表达式）
    call.exprs.reserve(s.args.size());
    for (const Arg& a : s.args) {
        if (a.value.kind == VKind::expr) call.exprs.push_back(parseExpr(a.value, sym, diags));
        else                             call.exprs.push_back(Expr{});
    }

    if (plan.timeCount > 0) {
        if (call.positional.empty()) {
            push(diags, Layer::wm, Level::error, 2066, s.line, s.col,
                 "'" + s.head + "' needs a time as its first argument: " + s.head + "(500ms, …)");
            return;
        }
        const ClockSpec spec = clockOf(s, world, ctx, diags);
        for (int i = 0; i < plan.timeCount && i < static_cast<int>(call.positional.size()); ++i) {
            double ms = 0.0;
            if (!toAbsoluteMs(call.positional[i]->value, spec, ms, diags)) return;
            call.times.push_back(ms);
        }
        call.at = call.times[0];
    }

    plan.plan(call);
}

void compileBody(const std::vector<Stmt>& stmts, const World& world, const SymTable& sym,
                 Program& prog, std::vector<Diag>& diags, bool afterBegin, const Ctx& ctx);

// 初值表：每个对象此刻的样子。组件参数长什么样、默认值多少、元组怎么拆，
// 全在 feature/defaults.cpp 的叶子表里——解析器只照顺序抄进缓冲区。
void buildInits(const World& world, Program& prog) {
    for (const ObjectDef& o : world.objects) {
        std::vector<InitEntry> vals = initialValues(o);
        for (InitEntry& e : vals) prog.inits.push_back(std::move(e));
    }
}

// 一段语句（文件层，或某个块体）。`afterBegin` 说谱面段开始了没有；
// `ctx` 是外面几层块头定下的默认值。
void compileBody(const std::vector<Stmt>& stmts, const World& world, const SymTable& sym,
                 Program& prog, std::vector<Diag>& diags, bool afterBegin, const Ctx& ctx) {
    for (const Stmt& s : stmts) {
        if (s.hasHead && s.head.rfind('#', 0) == 0) continue;   // 指令归预处理

        // 界标：名字是符号表里的 landmark（解析器不认识 "begin" 这个字）
        if (s.hasHead) {
            if (sym.find(s.head, SymKind::landmark)) {
                afterBegin = true;
                continue;
            }
        }

        if (!afterBegin) {
            // 谱面段从界标之后开始：之前出现"要时间的东西"，说出来（WM2003）。
            // 生成动词归预处理造对象，这里不管。
            if (s.isAssign) {
                push(diags, Layer::wm, Level::error, 2003, s.line, s.col,
                     "'=()=' before 'begin': the timeline starts at 'begin'");
            } else if (s.hasHead) {
                const Sym* v = sym.find(s.head, SymKind::verb);
                if (v && v->vclass == VerbClass::action) {
                    push(diags, Layer::wm, Level::error, 2003, s.line, s.col,
                         "'" + s.head + "' before 'begin': the timeline starts at 'begin'");
                }
            }
            continue;
        }

        warnUnappliedModifiers(s, sym, diags);

        if (s.block) {
            if (s.block->body.empty()) {
                push(diags, Layer::wm, Level::warn, 3010, s.line, s.col,
                     "an empty block does nothing in v0.1");
                if (s.hasHead) continue;
            }
            if (!s.hasHead && !s.isAssign) {
                // 块语句本身：裸块不编（v0.1）；带修饰词的块把块头当块内默认值，块体照编
                if (s.mods.empty()) {
                    push(diags, Layer::wm, Level::warn, 3010, s.line, s.col,
                         "bare blocks are not compiled in v0.1");
                    continue;
                }
                Ctx inner = ctx;
                ClockSpec own;
                if (ownClock(s, world, own, diags)) {
                    inner.hasClock = true;
                    inner.clock     = own;
                }
                compileBody(s.block->body, world, sym, prog, diags, true, inner);
                continue;
            }
            // 带块头的语句：块体是"残缺宾语"那一套，v0.1 不编（WM3016），块头照常归约
            const Stmt& at = s.block->body.empty() ? s : s.block->body.front();
            push(diags, Layer::wm, Level::warn, 3016, at.line, at.col,
                 "the block body of '" + (s.hasHead ? s.head : std::string("=()=")) +
                     "' is not compiled in v0.1");
        }

        if (s.isAssign) {
            compileAssign(s, world, prog, diags, ctx);
            continue;
        }
        if (s.hasHead) {
            // 自带方案的动词一律交出去：解析器只做前置检查与时刻换算，
            // 一个动词归约成几条动作由方案自己定（docs/FEATURES.md、WMB.md §0.1）
            if (const VerbPlanDef* plan = findVerbPlan(s.head)) {
                runVerbPlan(s, world, sym, prog, diags, *plan, ctx);
                continue;
            }
            const Sym* v = sym.find(s.head, SymKind::verb);
            if (v && v->vclass == VerbClass::spawn) {
                push(diags, Layer::wm, Level::warn, 3011, s.line, s.col,
                     "'" + s.head + "' after 'begin' is not scheduled in v0.1");
                continue;
            }
            // 名字在符号表里（否则链接层已经报过），但这一版不排它——说出来，别当没看见
            push(diags, Layer::wm, Level::warn, 3013, s.line, s.col,
                 "'" + s.head + "' is not scheduled in v0.1");
        }
    }
}

} // namespace

void compileChart(const std::vector<Stmt>& stmts, const World& world, const SymTable& sym,
                  Program& prog, std::vector<Diag>& diags) {
    prog.objects = world.objects;
    buildInits(world, prog);

    compileBody(stmts, world, sym, prog, diags, false, Ctx{});

    // 事件按时刻排；同一刻保持书写顺序（顺序就是语义，不去猜依赖）
    std::stable_sort(prog.events.begin(), prog.events.end(),
                     [](const Event& a, const Event& b) { return a.time < b.time; });
}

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

} // namespace wm
