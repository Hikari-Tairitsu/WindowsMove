#include "compile.h"

#include <algorithm>
#include <cmath>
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

    prog.tracks.push_back(std::move(tr));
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

    Track tr;
    tr.object   = s.objectPath[0];
    tr.param.assign(s.objectPath.begin() + 1, s.objectPath.end());
    tr.pathText = joinPath(s.objectPath, 0);
    tr.line     = s.line;
    tr.col      = s.col;
    if (const ObjectDef* obj = world.find(tr.object)) tr.objectId = obj->id;

    const ClockCtx ctx = clockOf(s, world, diags);
    double at = 0.0;
    if (!toAbsoluteMs(s.assignTime, ctx, at, diags)) return;

    const Value& v = s.assignValues[0];
    if (v.kind != VKind::number) {
        push(diags, Layer::wm, Level::error, 2058, v.line, v.col,
             "'=()=' can only set a number in v0.1");
        return;
    }
    if (s.assignValues.size() > 1) {
        push(diags, Layer::wm, Level::error, 2058, s.assignValues[1].line, s.assignValues[1].col,
             "a member holds one number: too many values after '=()='");
        return;
    }

    tr.kind  = TrackKind::set;
    tr.start = at;
    tr.end   = at;
    tr.to    = v.num;
    prog.tracks.push_back(std::move(tr));
}

// 窗口那三件活（COMPONENTS.md §2）。它们写的不是"某个参数怎么变"，而是"窗口怎么活"，
// 所以进 wops 表，不进轨道表：绑定与解绑是到点就生效的状态翻转，自建是真造出一个窗口。
void compileWindowOp(const Stmt& s, const World& world, Program& prog, std::vector<Diag>& diags) {
    WindowOp op;
    op.line = s.line;
    op.col  = s.col;

    if (!s.hasObject || s.objectPath.size() != 2 || s.objectPath[1] != "window") {
        push(diags, Layer::wm, Level::error, 2063, s.line, s.col,
             "'" + s.head + "' targets a window component: '=> obj.window'");
        return;
    }
    op.object = s.objectPath[0];
    const ObjectDef* obj = world.find(op.object);
    if (!obj) {
        push(diags, Layer::pre, Level::error, 2011, s.line, s.col,
             "no such object '" + op.object + "'");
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
            if (!timeV)      timeV  = &a.value;
            else if (!titleV) titleV = &a.value;
            else {
                push(diags, Layer::wm, Level::error, 2066, a.value.line, a.value.col,
                     "'" + s.head + "' takes a time and a title, nothing more");
                return;
            }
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
    if (!toAbsoluteMs(*timeV, ctx, op.time, diags)) return;

    if (s.head == "bindWindow") {
        op.kind = WinOpKind::bind;
        if (!titleV || titleV->kind != VKind::str) {
            push(diags, Layer::wm, Level::error, 2066, s.line, s.col,
                 "bindWindow needs a title: bindWindow(500ms, \"窗口标题\")");
            return;
        }
        op.title = titleV->text;
        if (fuzzyV) {
            if (fuzzyV->kind == VKind::ident)       op.fuzzy = (fuzzyV->text == "true");
            else if (fuzzyV->kind == VKind::number) op.fuzzy = (fuzzyV->num != 0.0);
            else {
                push(diags, Layer::wm, Level::error, 2068, fuzzyV->line, fuzzyV->col,
                     "'fuzzy' is true or false");
                return;
            }
        }
    } else if (s.head == "unbindWindow") {
        op.kind = WinOpKind::unbind;
        if (titleV || fuzzyV) {
            push(diags, Layer::wm, Level::warn, 3014, s.line, s.col,
                 "unbindWindow takes only a time; the extra arguments do nothing");
        }
    } else {
        op.kind = WinOpKind::spawn;
        if (titleV || fuzzyV) {
            push(diags, Layer::wm, Level::warn, 3014, s.line, s.col,
                 "selfGenerate takes only a time; the window has no title to match");
        }
    }
    prog.wops.push_back(std::move(op));
}

// 初值表：v0.1 会被自己动到的叶子就这几个，先把默认值铺好（transformer 三个轴、window 的尺寸与偏移）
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
            e.value = l.def;
            // position 是元组给的：按 x/y/z 拆开取值
            if (const Value* v = o.init(l.comp, "position")) {
                if ((v->kind == VKind::tuple || v->kind == VKind::params) && v->items.size() >= 1) {
                    const char   axis = l.member[9];   // "position." 之后那个字母
                    const size_t idx  = (axis == 'x') ? 0 : (axis == 'y' ? 1 : 2);
                    if (idx < v->items.size() && v->items[idx].kind == VKind::number) {
                        e.value = v->items[idx].num;
                        e.fromChart = true;
                    }
                }
            }
            prog.inits.push_back(e);
        }
        if (World::hasComponent(o, "window")) {
            const char* names[] = {"height", "width"};
            const double defs[] = {480.0, 640.0};   // 谱面没给时的兜底
            for (int i = 0; i < 2; ++i) {
                InitEntry e;
                e.path  = o.name + ".window.size." + names[i];
                e.value = defs[i];
                if (const Value* v = o.init("window", "size")) {
                    if ((v->kind == VKind::tuple || v->kind == VKind::params) &&
                        static_cast<size_t>(i) < v->items.size() &&
                        v->items[static_cast<size_t>(i)].kind == VKind::number) {
                        e.value = v->items[static_cast<size_t>(i)].num;
                        e.fromChart = true;
                    }
                }
                prog.inits.push_back(e);
            }

            // displayOffset：窗口左上角相对 transformer.position 的像素偏移，默认 (0,0,0)
            const char* offAxes[] = {"x", "y", "z"};
            for (int i = 0; i < 3; ++i) {
                InitEntry e;
                e.path  = o.name + ".window.displayOffset." + offAxes[i];
                e.value = 0.0;
                if (const Value* v = o.init("window", "displayOffset")) {
                    if ((v->kind == VKind::tuple || v->kind == VKind::params) &&
                        static_cast<size_t>(i) < v->items.size() &&
                        v->items[static_cast<size_t>(i)].kind == VKind::number) {
                        e.value = v->items[static_cast<size_t>(i)].num;
                        e.fromChart = true;
                    }
                }
                prog.inits.push_back(e);
            }
        }
    }
}

} // namespace

double trackValue(const Track& tr, double t) {
    if (tr.kind == TrackKind::set) return tr.to;

    const double span = tr.end - tr.start;
    double u = (span <= 0.0) ? 1.0 : (t - tr.start) / span;
    u = u < 0.0 ? 0.0 : (u > 1.0 ? 1.0 : u);

    if (tr.kind == TrackKind::fromTo) return tr.from + (tr.to - tr.from) * u;
    return evalExpr(tr.expr, t, u);
}

std::vector<std::pair<std::string, double>> sampleAt(const Program& prog, double t) {
    std::vector<std::pair<std::string, double>> out;
    for (const InitEntry& e : prog.inits) out.emplace_back(e.path, e.value);

    for (const Track& tr : prog.tracks) {
        if (t < tr.start) continue;      // 还没开始：不动它
        const double v = trackValue(tr, t);
        bool hit = false;
        for (auto& kv : out) {
            if (kv.first == tr.pathText) {
                kv.second = v;
                hit = true;
                break;
            }
        }
        if (!hit) out.emplace_back(tr.pathText, v);
    }
    return out;
}

void compileChart(const std::vector<Stmt>& stmts, const World& world, const SymTable& sym,
                  Program& prog, std::vector<Diag>& diags) {
    prog.objects = world.objects;
    buildInits(world, prog);

    // attach 时给了 targetTitle，就等于在 0 时刻 bindWindow(标题, 精确匹配)：
    // 谱面说"我要驱动这个窗口"，不必再写一条动词；后头想换人，用动词改。
    // ifBind 是状态量，写 false 又给标题是自相矛盾，直接说清楚。
    for (const ObjectDef& o : world.objects) {
        if (!World::hasComponent(o, "window")) continue;
        const Value* bindV = o.init("window", "ifBind");
        bool wantsBind = false;
        if (bindV) {
            if (bindV->kind == VKind::ident)       wantsBind = (bindV->text == "true");
            else if (bindV->kind == VKind::number) wantsBind = (bindV->num != 0.0);
        }
        const Value* titleV = o.init("window", "targetTitle");
        const bool hasTitle = titleV && titleV->kind == VKind::str && !titleV->text.empty();
        if (!hasTitle) {
            if (wantsBind) {
                push(diags, Layer::wm, Level::error, 2064, bindV->line, bindV->col,
                     "object '" + o.name + "' says ifBind but gives no targetTitle");
            }
            continue;
        }
        if (bindV && !wantsBind) {
            push(diags, Layer::wm, Level::error, 2065, titleV->line, titleV->col,
                 "object '" + o.name + "' gives targetTitle but ifBind is false");
            continue;
        }
        WindowOp op;
        op.kind  = WinOpKind::bind;
        op.time  = 0.0;
        op.object = o.name;
        op.title = titleV->text;
        op.fuzzy = false;
        op.line  = titleV->line;
        op.col   = titleV->col;
        prog.wops.push_back(std::move(op));
    }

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

    prog.events.clear();
    for (size_t i = 0; i < prog.tracks.size(); ++i) {
        Event ev;
        ev.time  = prog.tracks[i].start;
        ev.track = static_cast<int>(i);
        prog.events.push_back(ev);
    }
    std::stable_sort(prog.events.begin(), prog.events.end(),
                     [](const Event& a, const Event& b) { return a.time < b.time; });
}

} // namespace wm