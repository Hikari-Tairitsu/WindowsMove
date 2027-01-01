// `animate` 的编译方案（docs/COMPILER.md §2.6）：一条轨道 + 一条 track 动作。
//
// 这个文件的存在本身就是分层的样子：动词名、键名（from / to / expr）、
// "要几个时刻"都在功能这一侧；解析器只把宾语切成段、把前两个位置参数
// 换算成绝对时刻、把值是 `$…$` 的那些参数解析成表达式交过来。

#include "verbs.h"

#include <string>

#include "emit.h"

namespace wm {

namespace {

std::string joinPath(const std::vector<std::string>& parts, size_t from) {
    std::string out;
    for (size_t i = from; i < parts.size(); ++i) {
        if (i > from) out.push_back('.');
        out += parts[i];
    }
    return out;
}

} // namespace

void planAnimate(VerbCall& c) {
    // 宾语已经补全过（块里的残缺宾语到这里是完整的）：只认这一条，不看 stmt.objectPath
    const std::vector<std::string>& path = c.objectPath;

    if (path.size() < 2) {
        push(c.diags, Layer::wm, Level::error, 2050, c.stmt.line, c.stmt.col,
             "animate needs '=> object.component.member'");
        return;
    }
    if (path.size() < 3) {
        push(c.diags, Layer::wm, Level::error, 2053, c.stmt.line, c.stmt.col,
             "animate targets one member, not a whole component or structure: '" +
                 joinPath(path, 0) + "'");
        return;
    }
    if (c.times.size() < 2) {
        push(c.diags, Layer::wm, Level::error, 2051, c.stmt.line, c.stmt.col,
             "animate needs two times: animate(start, end, …)");
        return;
    }

    const double start = c.times[0];
    const double end   = c.times[1];
    if (end < start) {
        push(c.diags, Layer::wm, Level::error, 2054, c.stmt.line, c.stmt.col,
             "animate ends before it starts");
        return;
    }

    const Value* fromV = nullptr;
    const Value* toV   = nullptr;
    const Value* exprV = nullptr;
    size_t       exprAt = 0;
    for (size_t i = 0; i < c.stmt.args.size(); ++i) {
        const Arg& a = c.stmt.args[i];
        if (a.key.empty()) continue;          // 位置参数就是时刻，已经摊平在 times 里
        if (a.key == "from")       fromV = &a.value;
        else if (a.key == "to")    toV   = &a.value;
        else if (a.key == "expr") { exprV = &a.value; exprAt = i; }
        else {
            push(c.diags, Layer::wm, Level::error, 2055, a.value.line, a.value.col,
                 "animate does not take '" + a.key + "': it takes from / to / expr");
            return;
        }
    }
    if (exprV && (fromV || toV)) {
        push(c.diags, Layer::wm, Level::error, 2059, c.stmt.line, c.stmt.col,
             "animate takes either expr or from/to, not both");
        return;
    }

    Track tr;
    tr.object   = path[0];
    tr.param.assign(path.begin() + 1, path.end());
    tr.pathText = joinPath(path, 0);
    tr.line     = c.stmt.line;
    tr.col      = c.stmt.col;
    tr.start    = start;
    tr.end      = end;
    if (const ObjectDef* obj = c.world.find(tr.object)) tr.objectId = obj->id;

    if (c.pick >= 0) {
        // 宾语位上是个 `compare = random` 的代词：对象那一段等装载期挑（docs/PLAYER.md §4.2）。
        // 形状（组件与成员）编译段已经查过一致，这里只把后半段留下来
        tr.object.clear();
        tr.objectId = -1;
        tr.pick     = c.pick;
        tr.pickIndex = c.pickIndex;
        tr.pathText = "." + joinPath(path, 1);
    }

    if (exprV) {
        tr.kind = TrackKind::expr;
        tr.expr = exprAt < c.exprs.size() ? c.exprs[exprAt] : Expr{};
        if (!tr.expr.ok) return;
    } else if (fromV && toV) {
        tr.kind = TrackKind::fromTo;
        if (fromV->kind != VKind::number || toV->kind != VKind::number) {
            push(c.diags, Layer::wm, Level::error, 2056, c.stmt.line, c.stmt.col,
                 "from and to must be numbers");
            return;
        }
        tr.from = fromV->num;
        tr.to   = toV->num;
    } else {
        push(c.diags, Layer::wm, Level::error, 2052, c.stmt.line, c.stmt.col,
             "animate needs from and to, or an expr");
        return;
    }

    // 轨道一造出来就报一个事件："从这一刻起，这个参数交给第 i 条轨道"
    Event ev;
    ev.time  = tr.start;
    ev.kind  = EventKind::track;
    ev.track = static_cast<int>(c.prog.tracks.size());
    ev.line  = c.stmt.line;
    ev.col   = c.stmt.col;
    c.prog.tracks.push_back(std::move(tr));
    c.prog.events.push_back(std::move(ev));
}

} // namespace wm
