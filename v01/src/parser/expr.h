#pragma once

// 数学表达式：`$…$` 里的那一套（docs/GRAMMAR.md §8）。
// 这里只管"把字符串解析成树"，并且只有两个变量：t（时刻，ms）与 u（区间进度，0–1）。
// 树怎么算、怎么打印在 buffer/exprval.h——那是值的事，不是语法的事。
// 尾随数值是**自变量平移**：$f$n ≡ f(x+n)，不是结果加 n。

#include <string>
#include <vector>

#include "ast.h"
#include "diag.h"
#include "exprval.h"
#include "sym.h"

namespace wm {

// 名字对不对由符号表说（SymKind::func），怎么算由 exprval 说
Expr parseExpr(const Value& v, const SymTable& sym, std::vector<Diag>& diags);

} // namespace wm
