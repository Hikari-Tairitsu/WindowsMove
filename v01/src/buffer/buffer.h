#pragma once

// 缓冲区：解析器的产物，渲染器唯一的输入（docs/PLAYER.md §3）。
//
// 它只回答一件事：**某一刻，各个参数是多少**。不做事、不碰窗口、不认识谁在读它。
// 静态区就是下面这几张表——对象、初值、轨道、事件；编译结束时冻结，之后只读。
// 动态区（每帧的当前值、每个渲染目标槽的 want/live）属于渲染器，不在这里。
//
//   一条轨道 = 某对象的某个参数在一段时间里怎么变。动画要插值，所以轨道里只能是数。
//   一个事件 = 一个**动作**（动作是它的正名，docs/WMB.md §0.1）：
//   "到这一刻，程序要做一件事"。程序要做的只有三件事（docs/WMB.md §1.5）：
//       track  某参数从这一刻起交给一条轨道
//       set    某参数到这一刻就是某个值——`=()=`，值可以是数 / 布尔 / 字符串
//       spawn  真造出一个窗口（selfGenerate）
//   动作不是动词：动词是 `.wmc` 里给人写的名字（`bindWindow`、`=()=`、`animate`），
//   两者不是一一对应——`bindWindow` 一个动词产三条 set，`generateObject` 一条都不产。
//   对应关系与四条规矩见 docs/WMB.md §0.1；这张表里**不许出现动词名**。
//   绑定窗口不是第四种动作：让窗口换一种活法，只是对 window.ifBind / targetTitle 的赋值。

#include <cstdint>
#include <string>
#include <utility>
#include <vector>

#include "diag.h"
#include "exprval.h"
#include "object.h"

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
    // 宾语位上是一个 `compare = random` 的代词：对象那一段交给装载期挑
    // （`picks` 里那一组的第 pickIndex 项）。`object` / `objectId` / `pathText`
    // 此刻是空的，装载期挑完才填（docs/PLAYER.md §4.2）。
    int                      pick = -1;
    int                      pickIndex = 0;
    int                      line = 0;
    int                      col  = 0;
};

enum class EventKind { track, set, spawn };

struct Event {
    double      time  = 0.0;
    EventKind   kind  = EventKind::track;
    int         track = -1;      // kind == track：交给哪条轨道
    std::string path;            // kind == set：改哪一支（pick >= 0 时只存后半段）
    Val         value;           // kind == set：改成什么
    std::string object;          // kind == spawn：谁造自己的窗口
    int         pick = -1;       // 同 Track：路径的对象那一段留给装载期挑
    int         pickIndex = 0;
    int         line = 0;
    int         col  = 0;
};

// 候选组：一个 `compare = random` 的代词在用处展开出的那一组，留给装载期挑一项。
// 这里只存**对象名**——同一组里几项的组件与参数必须一致（差别只在对象那一段），
// 所以后半段留在轨道/事件的 `param` / `path` 里，挑完原样拼上去就行
// （这条同形要求在编译段查，不一致报 WM2083）。
struct PickGroup {
    std::vector<std::string> objects;
};

struct InitEntry {
    std::string path;            // 到叶子：hero.window.size.height
    Val         value;
    bool        fromChart = false;  // true = 谱面写下的，false = 取默认
};

// 静态区：一次编译的结果，之后只读
struct Program {
    std::vector<ObjectDef> objects;
    std::vector<InitEntry> inits;
    std::vector<Track>     tracks;
    std::vector<Event>     events;
    // 候选组（`compare = random` 的代词）：装载期按种子洗一遍，再按各用处的序号取一项
    std::vector<PickGroup> picks;
    // 约定区 `#randseed` 定下的**选取方式名**（静态、随谱面走）。
    // 注意这里没有种子值：值是播放器装载那一刻按这个名字生出来的，谱面写不了、也不进文件
    // （docs/LINKER.md §5.11、docs/PLAYER.md §4.2）。它唯一的用处就是洗上面的候选组。
    std::string            seedSource = "default";
};

// 装载期挑选（docs/PLAYER.md §4.2）：把每个候选组按 `seed` 洗一遍，各用处按自己的
// 序号取一项，填进轨道的 `object` / `objectId` / `pathText` 与 set 事件的 `path`。
// 走完这一步，`Program` 里就再没有"待定"了——渲染器只拿算好的纯数据。
// 挑不动的（组是空的、序号越界、对象不在对象表里）报 BIN4008，返回 false。
bool resolvePicks(Program& prog, std::uint64_t seed, std::vector<Diag>& diags);

// 某一刻整张谱面的样子：路径 -> 值。初值打底，事件按时刻、同刻按书写顺序覆盖
using Frame = std::vector<std::pair<std::string, Val>>;

// 一条轨道在 t 时刻的值（ms）。u 在内部算，调用方只管给时刻
double trackValue(const Track& tr, double t);

Frame  sampleAt(const Program& prog, double t);

// 取样表里某个参数现在是多少；不是数就是 def
double numAt(const Frame& frame, const std::string& path, double def);

// 取样表里某个参数现在是什么；没有就是空的
const Val* valAt(const Frame& frame, const std::string& path);

// 这份谱面有多长：最后一条轨道结束、最后一个事件发生，取大的那个
double programDuration(const Program& prog);

} // namespace wm
