#pragma once

// 结构树：语句 = 修饰词* 主体? 块? 宾语?
// 宾语一律在全句最后（docs/GRAMMAR.md §2），块算主体。

#include <memory>
#include <string>
#include <vector>

#include "value.h"

namespace wm {

struct Arg {
    std::string key;    // 空 = 位置参数
    Value       value;
};

struct Modifier {
    std::string        name;
    std::vector<Arg>   params;   // <indeVar:(y:…) > 这种
    Value              value;    // <clock:hero> 这种（kind 默认 number，看 hasValue）
    bool               hasValue = false;
    int                line = 0;
    int                col  = 0;
};

struct Stmt;

struct Block {
    std::vector<Stmt> body;
};

// 修饰词代理的"捕获袋"：两段式的中间物（docs/COMPILER.md §2.3）。
// 读段（解析期）只往里放东西，产段（编译期）从里面取东西——两段之间**没有别的**通路，
// 所以代理在编译期看不到游标，解析期也拿不到写入口。
struct DelegateCapture {
    std::vector<Arg>          args;      // takeParams 吃到的参数表
    std::vector<std::string>  path;      // takePath 吃到的路径
    std::vector<Value>        times;     // takeInstant 吃到的时刻（原样，换算是功能侧的事）
    Value                     value;     // takeValue / takeExpression 吃到的值
    bool                      hasValue = false;
    std::unique_ptr<Block>    block;     // takeBlock 吃到的块（块体已按常规读好）
};

// 一次代理调用：修饰词名 + 它捕获到的东西（parse 段填，compile 段用）
struct DelegateCall {
    std::string       name;
    DelegateCapture   cap;
    int               line = 0;
    int               col  = 0;
};

// 代词引用：`[代词名, 访问号, 属性:值…][下标, 属性:值…]`（docs/GRAMMAR.md §3.1）
//
// 三件东西分开存：代词名、访问号（可能一括号里列举几项）、选取（第二对方括号）。
// 解析器只把它们读下来，一个名字也不认识；认名字、认取值、判断合法，全在编译段
// （docs/LINKER.md §5.7：代词表在 feature/，解析器只搬结构）。
struct PronounRef {
    std::string              name;       // 代词名，空 = 写残了
    std::vector<std::string> accesses;   // 访问号：写一项就是一项，括号里列举就是几项
    bool                     many = false;   // 访问号是不是括号里的多项
    std::vector<Arg>         params;     // 属性:值
    bool                     hasSelect = false;   // 有没有第二对方括号（选取）
    std::vector<long long>   indices;        // 选取的下标（只许非负）
    std::vector<Arg>         selectParams;   // 选取的属性:值（v0.1 只认 only:）
    int                      line = 0;
    int                      col  = 0;
};

struct Stmt {
    std::vector<Modifier>      mods;

    // 主体
    bool                       hasHead = false;
    std::string                head;     // 动词名 / begin
    std::vector<Arg>           args;

    // 块（算主体的一部分）
    std::unique_ptr<Block>     block;

    // 宾语：`=> obj.comp.member`，或者一个代词 `=> [group, (a,b)][0]`
    bool                       hasObject = false;
    std::vector<std::string>   objectPath;
    bool                       objectIsPronoun = false;
    PronounRef                 objectPronoun;

    // 绑定：`… into [代词名, 访问号]`（写完宾语之后，全句最末）
    bool                       hasInto = false;
    PronounRef                 into;

    // 赋值：`path =()= 时刻 [值]`
    bool                       isAssign = false;
    bool                       hasAssignTime = false;
    Value                      assignTime;
    std::vector<Value>         assignValues;

    // 修饰词代理：解析期问过的那些（按书写次序），以及"整句归了代理"这个事实。
    // 代理拿不出来东西的时候，编译器不许当没看见（WM2069，docs/COMPILER.md §2.3.5）。
    std::vector<DelegateCall>  delegates;
    bool                       delegateClaimed = false;

    int                        line = 0;
    int                        col  = 0;
};

const char* valueKindText(VKind k);

} // namespace wm