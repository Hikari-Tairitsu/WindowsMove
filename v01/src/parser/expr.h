#pragma once

// 数学表达式：`$…$` 里的那一套（docs/GRAMMAR.md §8）。
// 只有两个变量：t（时刻，ms）与 u（区间进度，0–1）。读法永不改。
// 尾随数值是**自变量平移**：$f$n ≡ f(x+n)，不是结果加 n。

#include <string>
#include <vector>

#include "ast.h"
#include "diag.h"
#include "sym.h"

namespace wm {

enum class ExprOp { num, var, call, add, sub, mul, div, mod, pow, neg };

struct ExprNode {
    ExprOp                 op = ExprOp::num;
    double                 num = 0.0;
    std::string            name;      // var / call
    std::vector<ExprNode>  args;
};

struct Expr {
    ExprNode    root;
    std::string text;      // 原样（不含两个 $）
    double      offset = 0.0;   // 自变量平移量
    bool        ok = false;
};

// 名字对不对由符号表说（SymKind::func），怎么算由这里的实现说
Expr parseExpr(const Value& v, const SymTable& sym, std::vector<Diag>& diags);

// t：绝对时刻（ms）；u：区间进度。offset 在这里生效
double evalExpr(const Expr& e, double t, double u);

// 规范化重打印，给 --compile 看
std::string exprText(const ExprNode& n);

} // namespace wm