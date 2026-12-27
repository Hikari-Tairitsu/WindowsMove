#pragma once

// 一个对象在缓冲区里的档案：名字、编号、挂了哪些组件、挂载那一刻给的初值。
// 它比"预处理"低一层：预处理负责把它造出来（pre/），解析器负责读它（parser/），
// 缓冲区只负责在播放时把它当作事实（docs/PLAYER.md §4）。

#include <string>
#include <string_view>
#include <vector>

#include "value.h"

namespace wm {

// 挂载那一刻用 `键:值` 点**成员**给的初值（docs/GRAMMAR.md §6.2）。
// 初始化段没有时间、`=()=` 要时刻，所以"挂上就定"的值只能在这里给。
struct InitVal {
    std::string key;      // "position" / "clock.unit" 这种：组件.成员，或光秃秃的参数名
    Value       value;
};

struct ObjectDef {
    std::string              name;
    int                      id = -1;
    std::vector<std::string> components;   // 已挂的组件；basicInfo 不在表里，视为总有
    std::vector<InitVal>     inits;
    int                      line = 0;
    int                      col  = 0;

    // 找一个初值：先按 "组件.成员" 全名，再按光名字（参数表里的键）
    const Value* init(std::string_view comp, std::string_view member) const;
};

// basicInfo 视为总有；其余看名单
bool hasComponent(const ObjectDef& obj, std::string_view comp);

} // namespace wm
