#pragma once

// 符号表：链接器唯一要认真做的事——"有什么可以用"（docs/LINKER.md §1）。
// 六类成分（动词 / 不可归约动词 / 组件 / 预制对象 / 修饰词 / 代词）以及
// 数学函数名，全部在这张表里，一名一主，内核与插件没有特权差别。
//
// 第一批只装内核基础集：够解析刚才那三张谱面，够把"这个名字不存在"报在链接层。

#include <string>
#include <string_view>
#include <vector>

#include "diag.h"

namespace wm {

enum class SymKind {
    verb,       // 动词：生成 / 动作 / 附着
    handler,    // 不可归约动词
    component,  // 组件
    prefab,     // 预制对象（模块 #define 给的）
    modifier,   // 修饰词 <…>
    pronoun,    // 代词 […]
    func,       // $…$ 里的函数名
    landmark    // begin：不是动词，是界标
};

enum class VerbClass { spawn, action, attach }; // 生成 / 动作 / 附着（docs/GRAMMAR.md §5）

struct Sym {
    std::string name;
    SymKind     kind  = SymKind::verb;
    VerbClass   vclass = VerbClass::action;
    int         arity  = -1;    // 函数名要几个参数；-1 = 不管（不是函数 / 任意个）
    std::string owner;          // 内核还是插件
};

const char* symKindText(SymKind k);
const char* verbClassText(VerbClass c);

class SymTable {
public:
    // 加入；重名是链接错误（一名一主），但不想中断，所以记录后继续装
    void add(const Sym& s, std::vector<Diag>& diags);
    const Sym* find(std::string_view name, SymKind kind) const;
    const Sym* findAny(std::string_view name) const;
    // 函数名的参数个数；不是函数或没登记就是 -1（不检查）
    int arityOf(std::string_view name) const;
    const std::vector<Sym>& items() const { return items_; }

private:
    std::vector<Sym> items_;
};

// 内核基础集（v0.1 范围，docs/COMPILER.md §10.1）
SymTable kernelSymbols(std::vector<Diag>& diags);

} // namespace wm