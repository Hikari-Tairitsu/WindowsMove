#pragma once

// 链接层（docs/LINKER.md §1、§2）：只回答"有什么可以用"，不造对象、不排时间。
//
// v0.1 只落了一小块——约定区（`#…` 那几行）的登记。名字表本身还在
// `common/sym.cpp` 的内核基础集里，插件登记要等插件 ABI；这一层先把自己那点活收拢过来，
// 让预处理器只剩"数 `begin`"这一件事（`docs/PREPROCESSOR.md` §2）。
//
// 约定区的活归这里是有原因的：`#module` / `#plugin` / `#include` / `#define` 说的都是
// "这个单元认为自己是谁、要用谁"，那是链接器的判断，不是造对象。

#include <string>
#include <string_view>
#include <vector>

#include "ast.h"
#include "diag.h"
#include "pre.h"     // World：登记出来的东西（单元名、选取方式名）落在它身上

namespace wm {

// 资源类型表（docs/COMPONENTS.md §5、LINKER.md §5.10）。
// `#define` 只登记"有什么"，能登记哪些类型由这一栏说了算：
// 一个类型只有提供了生成函数（`create` 动词）才造得出内容，没有的话登记了也没人管。
struct ResourceKindDef {
    const char* name;
    const char* generator;   // 造它内容的动词名；空 = 这一版没有生成函数
};

const std::vector<ResourceKindDef>& resourceKindTable();
const ResourceKindDef*              findResourceKind(std::string_view name);

// 约定区：指令区的右边界、词头认不认、版本对不对、`#randseed` 的选取方式名查不查得到
void scanDirectives(const std::vector<Stmt>& stmts, World& world, std::vector<Diag>& diags);

} // namespace wm
