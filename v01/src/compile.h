#pragma once

// 编译：把语句按时间摊平成"轨道 + 事件"。
// 一条轨道 = 某对象的某个叶子参数在一段时间里怎么变；
// 一个事件 = "到这一刻，这条轨道开始"。
//
// 三条取值路子（docs/COMPILER.md §10.1）：
//   from→to  线性插值
//   expr     $…$，每帧现算
//   set      `=()=` 到点就改，不插值（也当成一段零长的轨道）

#include <string>
#include <utility>
#include <vector>

#include "ast.h"
#include "expr.h"
#include "sema.h"
#include "sym.h"

namespace wm {

enum class TrackKind { fromTo, expr, set };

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

struct Event {
    double time  = 0.0;
    int    track = -1;
};

struct InitEntry {
    std::string path;            // 到叶子：hero.window.size.height
    double      value = 0.0;
    bool        fromChart = false;  // true = 谱面写下的，false = 取默认
};

// 窗口怎么活：由谱面动词安排（bindWindow / unbindWindow / selfGenerate，COMPONENTS.md §2）。
// 它不是动画，产不出轨道，所以在事件表之外单列一张表——"这一刻，这个窗口换一种活法"。
enum class WinOpKind { bind, unbind, spawn };

struct WindowOp {
    double      time = 0.0;
    WinOpKind   kind = WinOpKind::bind;
    std::string object;        // 挂 window 的那个对象
    std::string title;         // bind 的目标标题；unbind / spawn 为空
    bool        fuzzy = false; // bind：true = 标题含即可，false = 全等
    int         line = 0;
    int         col  = 0;
};

struct Program {
    std::vector<ObjectDef> objects;
    std::vector<InitEntry> inits;
    std::vector<Track>     tracks;
    std::vector<Event>     events;
    std::vector<WindowOp>  wops;
};

void compileChart(const std::vector<Stmt>& stmts, const World& world, const SymTable& sym,
                  Program& prog, std::vector<Diag>& diags);

// 一条轨道在 t 时刻的值（ms）。u 在内部算，调用方只管给时刻
double trackValue(const Track& tr, double t);

// t 时刻整张谱面各参数的值：初值打底，轨道按书写顺序覆盖
std::vector<std::pair<std::string, double>> sampleAt(const Program& prog, double t);

} // namespace wm