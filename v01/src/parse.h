#pragma once

#include <vector>

#include "ast.h"
#include "diag.h"
#include "lex.h"

namespace wm {

// 只是把记号摆成树，不判名字、不建对象——那些是链接与预处理的事。
std::vector<Stmt> parse(const std::vector<Token>& toks, std::vector<Diag>& diags);

} // namespace wm