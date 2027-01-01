#pragma once

// 预处理器（docs/PLAYER.md §2）：回答"有什么、长什么样"。
//
// 它把初始化段变成一张对象表（谁、挂了哪些组件、初值是什么），顺手把所有名字查一遍。
// 它只造"对象与组件"：不碰时间、不产轨道、不知道缓冲区长什么样，也不知道谁会来播。

#include <string>
#include <string_view>
#include <vector>

#include "ast.h"
#include "diag.h"
#include "object.h"
#include "sym.h"

namespace wm {

struct World {
    std::vector<ObjectDef> objects;
    int                    nextId = 0;      // 编号顺序发放、不复用
    std::string            unit;            // #module 的单元名
    std::string            seedSource = "default";   // #randseed 的选取方式名（值不在这里）
    int                    beginCount = 0;
    bool                   prefabsDeclared = false;

    const ObjectDef* find(std::string_view name) const;
    ObjectDef*       find(std::string_view name);
};

// 第一遍：指令与界标（#lang / #module / #randseed / begin 的位置）
void scanDirectives(const std::vector<Stmt>& stmts, World& world, std::vector<Diag>& diags);

// 第二遍：初始化段建对象、挂组件、发编号
void buildObjects(const std::vector<Stmt>& stmts, World& world, const SymTable& sym,
                  std::vector<Diag>& diags);

// 第三遍：所有语句的名字检查（动词、修饰词、宾语路径）
void checkNames(const std::vector<Stmt>& stmts, World& world, const SymTable& sym,
                std::vector<Diag>& diags);

} // namespace wm
