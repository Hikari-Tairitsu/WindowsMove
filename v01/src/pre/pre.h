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

struct Program;

// 资源声明：`#define 类型 名`（docs/LINKER.md §5.10）。
// 链接层登记的只是"这个单元声称要有什么"——不写内容、不写参数。
// 内容由该类型的生成函数另写一句造出来（`createPrefab(名) { … }`，v0.1 只有 prefab 一种）。
struct ResourceDecl {
    std::string name;      // 短名
    std::string kind;      // 资源类型名
    std::string scope;     // 作用域名（`#module` 定的，可能空）
    int         line = 0;
    int         col  = 0;
    bool        created = false;   // 校对用：内容里真的造出来了没有
};

// 预制件里挂着的一个组件，连同挂载那一刻给它的值。
// 键已经是 `组件.成员` 全名，贴到别的对象上原样用，不用再拼一遍。
struct PrefabComp {
    std::string          component;
    std::vector<InitVal> inits;
};

// 一份预制件的内容：组件 + 参数。是"模板内容"，不是对象、不是实例
// （docs/PREPROCESSOR.md §3.0）；用的时候整份抄到目标对象上。
struct PrefabDef {
    std::string             name;      // 短名
    std::string             scope;
    std::vector<PrefabComp> comps;
    int                     line = 0;
    int                     col  = 0;
};

// `模::名` 拆成两段；没有 `::` 时 scope 原样留空（由调用方补成当前单元）
void splitQualified(std::string_view full, std::string& scope, std::string& shortName);

struct World {
    std::vector<ObjectDef>    objects;
    std::vector<ResourceDecl> declared;     // 资源表（约定）
    std::vector<PrefabDef>    prefabs;      // 内容（真的造出来的）
    int                    nextId = 0;      // 编号顺序发放、不复用
    std::string            unit;            // #module 的单元名
    std::string            seedSource = "default";   // #randseed 的选取方式名（值不在这里）
    int                    beginCount = 0;

    const ObjectDef* find(std::string_view name) const;
    ObjectDef*       find(std::string_view name);

    // 资源表里查一条声明（短名按本单元算）
    ResourceDecl*       findDecl(std::string_view kind, std::string_view fullName);
    const ResourceDecl* findDecl(std::string_view kind, std::string_view fullName) const;
    // 内容里查一份预制件
    const PrefabDef*    findPrefab(std::string_view fullName) const;
};

// 第一遍：界标（`begin` 的位置）
void scanLandmarks(const std::vector<Stmt>& stmts, World& world, std::vector<Diag>& diags);

// 第二遍：初始化段建对象、挂组件、发编号
void buildObjects(const std::vector<Stmt>& stmts, World& world, const SymTable& sym,
                  std::vector<Diag>& diags);

// 第二遍之后：资源表与内容两向校对（docs/LINKER.md §5.10）。
// 表里有、内容没有是错（PRE3013）；内容有、表里没有只算说得不够（LNK3004 警告）；
// 一份内容一个组件都没有也算缺项（LNK2012）。
void auditResources(World& world, std::vector<Diag>& diags);

// 第三遍：所有语句的名字检查（动词、修饰词、宾语路径）
void checkNames(const std::vector<Stmt>& stmts, World& world, const SymTable& sym,
                std::vector<Diag>& diags);

// 出口：把对象表的初值抄成缓冲区的静态区（docs/PLAYER.md §2、§4.1）。
// 组件参数长什么样、默认值多少、元组怎么拆，全在 feature/defaults.cpp 的叶子表里；
// 这一步只照顺序抄，不算时间、不排事件——那是编译段的事。
void buildInitialValues(const World& world, Program& prog);

} // namespace wm
