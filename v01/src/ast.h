#pragma once

// 结构树：语句 = 修饰词* 主体? 块? 宾语?
// 宾语一律在全句最后（docs/GRAMMAR.md §2），块算主体。

#include <memory>
#include <string>
#include <vector>

namespace wm {

enum class VKind { number, ident, path, tuple, params, expr, str };

struct Value {
    VKind                    kind = VKind::number;
    double                   num  = 0.0;
    std::string              unit;      // ms / s / m / b；空 = 没写
    std::string              text;      // ident / path / expr / str 的原文
    std::vector<std::string> keys;      // params 的键（与 items 平行）
    std::vector<Value>       items;     // tuple / params 的元素
    int                      line = 0;
    int                      col  = 0;
};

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

struct Stmt {
    std::vector<Modifier>      mods;

    // 主体
    bool                       hasHead = false;
    std::string                head;     // 动词名 / begin
    std::vector<Arg>           args;

    // 块（算主体的一部分）
    std::unique_ptr<Block>     block;

    // 宾语：`=> obj.comp.member`
    bool                       hasObject = false;
    std::vector<std::string>   objectPath;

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