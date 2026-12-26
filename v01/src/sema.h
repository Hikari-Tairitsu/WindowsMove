#pragma once

// 预处理这一段该干的三件事：造对象、挂组件、发编号。
// 另外顺手把"名字对不对"查掉——那是链接与编译的活，但这一版还没有它们，
// 先在同一个出口报出来，报在正确的层（LNK / PRE / WM）。

#include <string>
#include <string_view>
#include <vector>

#include "ast.h"
#include "diag.h"
#include "sym.h"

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

struct World {
    std::vector<ObjectDef> objects;
    int                    nextId = 0;      // 编号顺序发放、不复用
    std::string            unit;            // #module 的单元名
    int                    beginCount = 0;
    bool                   prefabsDeclared = false;

    const ObjectDef* find(std::string_view name) const;
    ObjectDef*       find(std::string_view name);
    static bool      hasComponent(const ObjectDef& obj, std::string_view comp);
};

// 第一遍：指令与界标（#lang / #module / begin 的位置）
void scanDirectives(const std::vector<Stmt>& stmts, World& world, std::vector<Diag>& diags);

// 第二遍：初始化段建对象、挂组件、发编号
void buildObjects(const std::vector<Stmt>& stmts, World& world, const SymTable& sym,
                  std::vector<Diag>& diags);

// 第三遍：所有语句的名字检查（动词、修饰词、宾语路径）
void checkNames(const std::vector<Stmt>& stmts, World& world, const SymTable& sym,
                std::vector<Diag>& diags);

} // namespace wm