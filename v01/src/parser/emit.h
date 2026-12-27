#pragma once

// 解析器给功能实现方的写入口（docs/FEATURES.md）：
// 只造事件（set / spawn），不造轨道，不碰初值表——
// 于是"窗口那三件活"能自己在 feature/ 里写，不用解析器认识它们。

#include <string>

#include "ast.h"
#include "buffer.h"

namespace wm {

// 一刻的赋值：从这一刻起 <path> 是 value
void emitSet(Program& prog, double time, std::string path, Val value, const Stmt& where);

// 一刻的生成：从这一刻起 <object> 有了自己的窗口
void emitSpawn(Program& prog, double time, std::string object, const Stmt& where);

} // namespace wm
