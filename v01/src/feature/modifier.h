#pragma once

// 修饰词在编译期管什么（docs/LINKER.md §5.6：每个修饰词是一行登记，`inherits` 说它传不传）。
//
// 这张表在功能这一侧，是"哪个修饰词会改变编译结果"的唯一答案：
// 解析器只问一句"这个名字改不改结果"，自己不认识任何一个修饰词名。
// v0.1 里会改结果的只有时间基准那一个；reference / transform / indeVar 登记了、语义还没落地，
// 编译期一律不动结果——所以编译器要明说"它不起作用"（WM3015），不许当没看见。

#include <string>

namespace wm {

// true = 这个修饰词会改变编译结果；false = 登记了但 v0.1 不生效
bool modifierAffectsCompile(const std::string& name);

} // namespace wm
