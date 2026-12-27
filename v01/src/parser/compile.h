#pragma once

// 解析器的最后一段（docs/PLAYER.md §2「解析器」）：把语句按时间摊平成轨道与事件，
// 写进缓冲区。这边只管"怎么填"，填出来长什么样由 buffer.h 定。
//
// 数据契约与取值查询（sampleAt / trackValue / numAt / valAt）全在 buffer.h，
// 这里不再定义任何表——缓冲区是解析器与渲染器之间唯一的交接面。

#include <vector>

#include "ast.h"
#include "buffer.h"
#include "diag.h"
#include "sema.h"
#include "sym.h"

namespace wm {

void compileChart(const std::vector<Stmt>& stmts, const World& world, const SymTable& sym,
                  Program& prog, std::vector<Diag>& diags);

} // namespace wm
