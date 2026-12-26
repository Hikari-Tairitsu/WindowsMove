#pragma once

// 一份谱面的前半程走一条路：词法 → 解析 → 预处理 → 名字 → 编译。
// 放在这里是为了让 --check / --compile / --selftest 用的是同一段代码，
// 而不是各自抄一份、抄着抄着就不一样了。

#include <string>
#include <vector>

#include "ast.h"
#include "compile.h"
#include "diag.h"
#include "lex.h"
#include "sema.h"
#include "sym.h"

namespace wm {

struct Loaded {
    std::vector<Token> toks;
    std::vector<Stmt>  stmts;
    World              world;
    Program            prog;
    std::vector<Diag>  diags;
    bool               readOk = false;
};

// UTF-8 读文件，顺手吃掉 BOM
bool readFileUtf8(const std::string& path, std::string& out, std::string& err);

// 从内存里的一段源码走完整条路（谱面没有 begin 时补 WM2001）
Loaded loadSource(const std::string& src, const std::string& name, const SymTable& kernel);

// 从文件走同一条路
Loaded loadChart(const std::string& path, const SymTable& kernel);

} // namespace wm