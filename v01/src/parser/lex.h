#pragma once

// 词法：把源码切成记号。这一层只管"字怎么写"，不管"话怎么讲"——
// 结构、名字、语义都在后面的层（docs/GRAMMAR.md §0）。
//
// 记号里有一类特殊：`$…$` 整段被原样收成一个 Expr 记号，内部不再切。
// 表达式有自己的子语言（docs/GRAMMAR.md §8），由表达式的实现单独吃这段文本；
// 词法层不替它分词，免得两套规则打架。

#include <string>
#include <vector>

#include "diag.h"

namespace wm {

enum class Tok {
    end,      // 文件结束
    eol,      // 行结束（语句在这里断开）
    ident,    // 名字：对象、组件、参数、动词……
    number,   // 42 / 1.5s / 38ms / 75b
    expr,     // `$…$` 里的原文
    dir,      // `#module` 这种指令名
    str,      // "…"
    lbrace, rbrace,
    lparen, rparen,
    lbrack, rbrack,
    langle, rangle,
    colon, comma, dot,
    coloncolon,   // `::` 限定名里隔开作用域与短名（docs/LINKER.md §4）
    assign,   // =
    arrow,    // =>
    op        // + - * / ^  （目前只在怪地方出现，先认下来）
};

struct Token {
    Tok         kind = Tok::end;
    std::string text;    // 原样文本
    double      value = 0.0;   // number 的数值
    std::string unit;          // number 的后缀：ms / s / m / b；空 = 没写
    int         line = 0;
    int         col  = 0;
};

const char* tokText(Tok k);

std::vector<Token> lex(const std::string& src, std::vector<Diag>& diags);

} // namespace wm