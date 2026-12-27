#pragma once

// 语法里的一个值：数（带单位后缀）、名字、路径、元组、键值表、表达式、字符串。
// 它比语法树低一层——对象上记的初值也是它，所以放在公共设施里，
// 让 buffer/ 不必为了 `attachComponent(window, size:(300,400))` 去认识语法树。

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

} // namespace wm
