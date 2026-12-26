#pragma once

// 播放：把 wmb 里的轨道按时间取出来，然后交给"谁来画"。
// v0.1 的"谁来画"只有两种：往控制台打（headless，能自测）、
// 改造一个真实窗口的位置与大小（docs/COMPILER.md §10.1 那一句）。

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "compile.h"

namespace wm {

using Frame = std::vector<std::pair<std::string, double>>;

double programDuration(const Program& prog);

// 按 stepMs 一帧一帧走，从 0 到 duration；cb 收到（时刻, 全体参数值）
void playHeadless(const Program& prog, double stepMs, double durationMs,
                  const std::function<void(double, const Frame&)>& cb);

#if defined(_WIN32)
// 句柄直接用 void* 传，免得把 <windows.h> 拖进头文件
bool findWindowByTitle(const std::string& needle, void** hwnd, std::string& title);

// 某个窗口现在的屏幕矩形（像素）。给人看的诊断：播放前后各量一次就知道动没动
bool windowRect(void* hwnd, int& left, int& top, int& width, int& height);

bool playToWindow(const Program& prog, void* hwnd, double durationMs, std::string& err);
#endif

} // namespace wm