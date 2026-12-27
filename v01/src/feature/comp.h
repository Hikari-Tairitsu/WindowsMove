#pragma once

// 组件的参数表：链接器的"结构级信息"，预处理照它装、编译照它查。
// 只写当前确实需要的参数，不为将来预留（docs/COMPONENTS.md §0）。
//
// **这是功能，不是解析器的一部分**（docs/FEATURES.md）。解析器只知道"有组件、有参数名、
// 参数下面还有叶子"这套形状，它不知道 position 是三个分量、size 是高度在前——
// 那些知识在这里，或者在 feature/defaults.cpp 的默认值表里。

#include <string>
#include <string_view>
#include <vector>

namespace wm {

struct Field {
    std::string          name;
    std::vector<Field>   fields;     // 结构才有：position 的 x / y / z、size 的 height / width
    bool                 isConst = false;
};

struct ComponentSchema {
    std::string       name;
    std::vector<Field> params;   // 挂载时给的配置
    std::vector<Field> members;  // 宾语路径的终点，可动
    bool              mandatory = false;
    bool              attachable = true;  // basicInfo 有、但不能挂
};

const std::vector<ComponentSchema>& allComponents();

const ComponentSchema* findComponent(std::string_view name);

// 在 params / members 里找一段名字；返回 nullptr 表示这一段不存在
const Field* findField(const std::vector<Field>& list, std::string_view name);

} // namespace wm