#include "compile.h"
#include "emit.h"
#include "expr.h"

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
// `outer` 是外层各块的宾语（从外到内，末尾是最内层），只管残缺宾语的补全（GRAMMAR §2）。
struct Ctx {
    bool      hasClock = false;
    ClockSpec clock;
    std::vector<std::vector<std::string>> outer;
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

// 「完整」只有一个判据：第一段落地在一件东西上（对象名），后面每段在上一段的成员表里查
// （GRAMMAR §2）。段数不参与判断——`arm.hand.fill` 完整，`transformer.angle` 残缺。
bool isCompleteObject(const std::vector<std::string>& path, const World& world) {
    return !path.empty() && world.find(path[0]) != nullptr;
}

// 块内补全：从最内层往外试，把所在块的宾语拼在残缺宾语**内侧**，拼出完整宾语就收，
// 不再往外看（近者优先，遮蔽而非歧义）。一直试到最外层都拼不出来才是错（WM2070）。
// 拼出来完整但那里没这个成员，是后面查成员的事——这里不继续往外试（不替作者猜）。
bool resolveObjectPath(const std::vector<std::string>& path, const Ctx& ctx, const World& world,
                       std::vector<std::string>& out, std::vector<Diag>& diags, const Stmt& s) {
    out.clear();
    if (path.empty()) return true;                       // 没写宾语
    if (isCompleteObject(path, world)) { out = path; return true; }
    for (auto it = ctx.outer.rbegin(); it != ctx.outer.rend(); ++it) {
        if (it->empty()) continue;
        std::vector<std::string> cand = *it;
        cand.insert(cand.end(), path.begin(), path.end());
        if (isCompleteObject(cand, world)) { out = std::move(cand); return true; }
    }
    push(diags, Layer::wm, Level::error, 2070, s.line, s.col,
         "the object '" + joinPath(path, 0) + "' in this block cannot be completed: no enclosing "
         "block names an object");
    return false;
}

void compileAssign(const Stmt& s, const std::vector<std::string>& path, const World& world,
                   Program& prog, std::vector<Diag>& diags, const Ctx& ctx) {
    if (path.size() < 3) {
        push(diags, Layer::wm, Level::error, 2057, s.line, s.col,
             "'=()=' targets one member: '" + joinPath(path, 0) + "'");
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

    emitSet(prog, at, joinPath(path, 0), std::move(v), s);
}

// 动作动词的通用前置：解析器只做与具体功能无关的四件事——宾语分段（第一段对象、
// 第二段组件、后面是成员）、对象存在、组件挂着、（按方案声明的个数）把位置参数
// 换算成绝对时刻，外加把值是 `$…$` 的参数解析成表达式。剩下的全交给 feature 的方案。
void runVerbPlan(const Stmt& s, const std::vector<std::string>& path, const World& world,
                 const SymTable& sym, Program& prog, std::vector<Diag>& diags,
                 const VerbPlanDef& plan, const Ctx& ctx) {
    VerbCall call{s, world, path, {}, {}, {}, 0.0, {}, {}, {}, {}, prog, diags};

    if (path.size() >= 2) {
        call.object    = path[0];
        call.component = path[1];
        call.rest.assign(path.begin() + 2, path.end());
    }

    if (plan.target == VerbTarget::component) {
        // 宾语必须正好「对象.组件」，且组件就是方案登记的那个（解析器不认识组件名）
        if (path.size() != 2 || call.component != plan.component) {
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
        if (path.size() >= 2) {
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

        // 宾语先解一遍：完整的原样用；残缺的由外层各块的宾语补全（GRAMMAR §2 块内补全）。
        // 补不出来就是 WM2070，这一句不再往下走。
        std::vector<std::string> path;
        if (!resolveObjectPath(s.objectPath, ctx, world, path, diags, s)) continue;

        if (s.block) {
            // 块分三种：
            //   什么都没有的块（无修饰词、无块头、无宾语）——没东西可做，PRE3010
            //   带修饰词 / 带宾语的块——只是个作用域：块头的默认值下沉，宾语给块内当补全的前缀
            //   带块头语句的块——块体先编（用它的宾语当前缀），块头那一句最后归约
            //      （宾语写在 `}` 之后，所以外层动作提交得晚；顺序按时刻、同刻按书写序，不重排）
            const bool bare = s.mods.empty() && !s.hasHead && !s.isAssign && path.empty();
            if (s.block->body.empty()) {
                push(diags, Layer::wm, Level::warn, 3010, s.line, s.col,
                     "an empty block does nothing in v0.1");
            } else if (bare) {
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
            if (!path.empty()) inner.outer.push_back(path);
            compileBody(s.block->body, world, sym, prog, diags, true, inner);
        }

        if (s.isAssign) {
            compileAssign(s, path, world, prog, diags, ctx);
            continue;
        }
        if (s.hasHead) {
            // 自带方案的动词一律交出去：解析器只做前置检查与时刻换算，
            // 一个动词归约成几条动作由方案自己定（docs/FEATURES.md、WMB.md §0.1）
            if (const VerbPlanDef* plan = findVerbPlan(s.head)) {
                runVerbPlan(s, path, world, sym, prog, diags, *plan, ctx);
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
    // 静态区（对象表与初值表）由预处理器出口交过来（`pre::buildInitialValues`）；
    // 编译段只往里添事件，不动对象与初值——它算的是"什么时候变成什么"。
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
