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

    int                        line = 0;
    int                        col  = 0;
};

const char* valueKindText(VKind k);

} // namespace wm