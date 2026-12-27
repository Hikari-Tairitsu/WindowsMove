#pragma once

// 表达式在运行期的样子：`$…$` 解析完之后剩下的那棵树，加上"给 t / u 算出值"。
//
// 解析（把字符串变成树）在 parser/expr.h；这里只有值与算法。
// 分开放的理由很实际：缓冲区要按时刻求值，但它不该认识语法、也不该认识符号表。

#include <string>
#include <vector>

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

// t：绝对时刻（ms）；u：区间进度。offset 在这里生效
double evalExpr(const Expr& e, double t, double u);

// 规范化重打印，给 --compile 看
std::string exprText(const ExprNode& n);

} // namespace wm
