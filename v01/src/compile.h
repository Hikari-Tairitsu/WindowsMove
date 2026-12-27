#pragma once

// 编译：把语句按时间摊平成"轨道 + 事件"。
// 一条轨道 = 某对象的某个参数在一段时间里怎么变；动画要插值，所以轨道里只能是数。
// 一个事件 = "到这一刻，有件事发生"。事件是给 C++ 看的那种自然事，只有三种（docs/WMB.md §1.6）：
//     track  某参数从这一刻起交给一条轨道
//     set    某参数到这一刻就是某个值——`=()=`，值可以是数 / 布尔 / 字符串
//     spawn  真造出一个窗口（selfGenerate）
// 绑定窗口不是第四种事：让窗口换一种活法，只是对 window.ifBind / targetTitle 的赋值。

#include <string>
#include <utility>
#include <vector>

#include "ast.h"
#include "expr.h"
#include "sema.h"
#include "sym.h"

namespace wm {

enum class TrackKind { fromTo, expr };

// 一个参数的值。值域是 C++ 层面的事：连续变化只能是数，赋值可以给数 / 布尔 / 字符串。
enum class ValKind { num, boo, text };

struct Val {
    ValKind     kind = ValKind::num;
    double      num  = 0.0;
    bool        boo  = false;
    std::string text;
};

Val         numVal(double v);
Val         boolVal(bool v);
Val         textVal(std::string s);
bool        sameVal(const Val& a, const Val& b);
std::string valText(const Val& v);       // 给人看的一行：3 / true / "标题"

struct Track {
    std::string              object;
    int                      objectId = -1;
    std::vector<std::string> param;      // {"transformer", "position", "x"}
    std::string              pathText;   // "hero.transformer.position.x"
    double                   start = 0.0;   // 绝对 ms
    double                   end   = 0.0;
    TrackKind                kind  = TrackKind::fromTo;
    double                   from  = 0.0;
    double                   to    = 0.0;
    Expr                     expr;
    int                      line = 0;
    int                      col  = 0;
};

enum class EventKind { track, set, spawn };

struct Event {
    double      time  = 0.0;
    EventKind   kind  = EventKind::track;
    int         track = -1;      // kind == track：交给哪条轨道
    std::string path;            // kind == set：改哪一支
    Val         value;           // kind == set：改成什么
    std::string object;          // kind == spawn：谁造自己的窗口
    int         line = 0;
    int         col  = 0;
};

struct InitEntry {
    std::string path;            // 到叶子：hero.window.size.height
    Val         value;
    bool        fromChart = false;  // true = 谱面写下的，false = 取默认
};

struct Program {
    std::vector<ObjectDef> objects;
    std::vector<InitEntry> inits;
    std::vector<Track>     tracks;
    std::vector<Event>     events;
};

// 某一刻整张谱面的样子：路径 -> 值。初值打底，事件按时刻、同刻按书写顺序覆盖
using Frame = std::vector<std::pair<std::string, Val>>;

void compileChart(const std::vector<Stmt>& stmts, const World& world, const SymTable& sym,
                  Program& prog, std::vector<Diag>& diags);

// 一条轨道在 t 时刻的值（ms）。u 在内部算，调用方只管给时刻
double trackValue(const Track& tr, double t);

Frame  sampleAt(const Program& prog, double t);

// 取样表里某个参数现在是多少；不是数就是 def
double numAt(const Frame& frame, const std::string& path, double def);

// 取样表里某个参数现在是什么；没有就是空的
const Val* valAt(const Frame& frame, const std::string& path);

} // namespace wm
