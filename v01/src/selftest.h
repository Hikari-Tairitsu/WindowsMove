#pragma once

// --selftest：不读外部文件的一次性回归。谱面写成内存里的字符串，
// 断言落在"数值对不对"上，而不是打印出来给人眼看。
//
// 这一版只测纯函数那一侧：时间换算、表达式、到点就改、.wmb 读写一致。
// 真实窗口播放测不了——它要动别人的窗口。

#include "sym.h"

namespace wm {

// 返回失败的断言条数（0 = 全过）
int runSelfTest(const SymTable& kernel);

} // namespace wm