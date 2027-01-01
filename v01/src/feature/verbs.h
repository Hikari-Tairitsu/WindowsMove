#pragma once

// 动词的"编译方案"：解析器不知道 bindWindow 是什么，只负责把语法摊平
// （宾语分段、前几个位置参数当时刻、表达式值先解析好），然后把这一次调用
// 交给在下面登记的实现（docs/FEATURES.md）。
//
// 解析器提供的接口就这些：
//   parser/emit.h 的 emitSet / emitSpawn —— 往缓冲区写事件
//   VerbCall 里的 object / component / rest / at / times / positional / named / exprs —— 摊平后的实参
//   buffer.h 的值构造器（numVal / boolVal / textVal）
//
// 所以加一个动作动词 = 在这里写一个函数 + 一张表，解析器一个字都不用改。
// 表里的字段都是"宾语有几段、前几个位置参数是时刻"，没有一个具体功能名。

#include <string>
#include <string_view>
#include <vector>

#include "ast.h"
#include "buffer.h"
#include "diag.h"
#include "exprval.h"
#include "object.h"
#include "pre.h"
#include "pronouns.h"

namespace wm {

// 宾语指向什么：
//   component —— 「对象.组件」两段；component 字段说的就是这个组件
//   member    —— 「对象.组件.成员…」三段以上；要哪个成员，方案自己看着办
//   none      —— 不要宾语：这一条是编译器自己的机件（`unbindPronoun`），不产动作
enum class VerbTarget { component, member, none };

struct VerbCall {
    const Stmt&              stmt;
    const World&             world;
    // 宾语（**已经补全的**）：块里写残缺宾语时，缺的那一截由外层块的宾语补上，方案这边只看完整宾语。
    // 与 stmt.objectPath 的差别只有这一处，方案用这条就够，谁也不用知道补全这回事
    std::vector<std::string> objectPath;
    // 宾语位上是个 `compare = random` 的代词（docs/GRAMMAR.md §3.3）：对象那一段留给装载期挑，
    // 下面 object 是空的、pathText 只有后半段；pick 是候选组的号，pickIndex 是这一处取第几项。
    // 别的方案不用管它——只要在建轨道时把这两个字段照抄进 Track 就行。
    int                      pick = -1;
    int                      pickIndex = 0;
    std::string              object;       // 宾语第一段：对象名
    std::string              component;    // 宾语第二段：组件名
    std::vector<std::string> rest;         // target == member 时，成员那几段
    double                   at = 0.0;     // 第一个位置参数换算成的绝对时刻（ms）
    std::vector<double>      times;        // 前 timeCount 个位置参数换算出的绝对时刻
    std::vector<const Arg*>  positional;   // 位置参数，positional[0] 就是 at 那一个
    std::vector<const Arg*>  named;        // 具名参数，键在 Arg::key 里
    std::vector<Expr>        exprs;        // 与 stmt.args 一一对应：值不是表达式的那一格是空 Expr
    // 代词绑定账：编译器持着，`unbindPronoun` 这类编译期动词从这里退绑定
    PronounAccounts*         pronouns = nullptr;
    Program&                 prog;
    std::vector<Diag>&       diags;
};

using VerbPlan = void (*)(VerbCall&);

// 一条登记：动词名、宾语种类、它要求的组件（member 时不管）、
// 前几个位置参数是时刻（解析器只按这个数换算，不猜）、实现
struct VerbPlanDef {
    const char* name;
    VerbTarget  target;
    const char* component;   // target == component 时要的组件名；member 时写 nullptr
    int         timeCount;   // 前几个位置参数是时刻
    VerbPlan    plan;
};

// 这个动词有没有自带方案。没有就是解析器不认识（v0.1 报 WM3013）
const VerbPlanDef* findVerbPlan(std::string_view head);

} // namespace wm
