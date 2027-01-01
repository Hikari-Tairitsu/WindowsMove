#pragma once

// 修饰词表（docs/LINKER.md §5.6：每个修饰词是一行登记）。
//
// 这张表在功能这一侧，是"这个修饰词管什么"的唯一答案：解析器只按表问两件事——
// 这个名字改不改编译结果、它挂没挂代理；它自己不认识任何一个修饰词名。
//
// 一行登记长这样：
//   name      名字（一名一主，重名是 LNK2001）
//   inherits  可选性质：能不能从块外下沉到块内（不写就是不能）
//   scope     statement / block / both：管一句还是管一段（`both` 两处都接受）。
//             写错位置的错在链接层报（LNK2008）：名字有了，但它管不到这个位置
//   exclusive 可选性质：互斥组名。同一层里出现两个同组的修饰词就是管了两遍同一件事（WM2087）
//   read      代理的读段（解析期，只读）；空 = 这个修饰词不是代理，只是个标签
//   before    代理的产段（编译期）：本句自己的动作**之前**
//   after     代理的产段（编译期）：本句自己的动作**之后**
//
// 一遍式的代理（读与产在同一趟）在 v0.1 不做：分层是"解析器 → 缓冲区"两遍，
// 代理跟着分成两段，中间只传捕获袋（docs/COMPILER.md §2.3）。
// v0.1 内核里四个修饰词都还是标签：`clock` 真的改结果（时间基准），
// reference / transform / indeVar 登记了、语义没落地，编译期一律不动结果——
// 所以编译器要明说"它不起作用"（WM3015），不许当没看见。

#include <string>
#include <vector>

#include "delegate.h"

namespace wm {

struct ModifierDef {
    std::string name;
    bool        inherits = false;      // 可选性质：写了才有
    std::string scope = "statement";   // statement / block / both
    std::string exclusive;             // 可选性质：互斥组名，空 = 不跟谁互斥
    ReadFn      read   = nullptr;      // 读段：解析期问这一句（空 = 不是代理）
    EmitFn      before = nullptr;      // 产段：本句动作之前
    EmitFn      after  = nullptr;      // 产段：本句动作之后
};

// 查一个修饰词；没登记就是 nullptr（不认识的名字由预处理报 LNK2011）
const ModifierDef* findModifier(const std::string& name);

// 登记一个；重名返回 false（表不改，交给符号表去报 LNK2001）
bool registerModifier(const ModifierDef& def);

const std::vector<ModifierDef>& modifierTable();

// true = 这个修饰词会改变编译结果（挂了代理，或改时间基准）；false = 登记了但 v0.1 不生效
bool modifierAffectsCompile(const std::string& name);

} // namespace wm
