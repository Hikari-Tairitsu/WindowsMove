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

struct ObjectDef {
    std::string              name;
    int                      id = -1;
    std::vector<std::string> components;   // 已挂的组件；basicInfo 不在表里，视为总有
    int                      line = 0;
    int                      col  = 0;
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