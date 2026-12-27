#pragma once

// 播放：把 wmb 里的轨道按时间取出来，然后交给"谁来画"。
// v0.1 的"谁来画"只有三种：往控制台打（headless，能自测）、驱动一个已有的真实窗口、
// 自己造一个纯黑的窗口（docs/COMPONENTS.md §2）。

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
// exact = true 时标题要全等，false 时含这段文字即可
bool findWindow(const std::string& needle, bool exact, void** hwnd, std::string& title);
bool findWindowByTitle(const std::string& needle, void** hwnd, std::string& title);

// 某个窗口现在的屏幕矩形（像素）。给人看的诊断：播放前后各量一次就知道动没动
bool windowRect(void* hwnd, int& left, int& top, int& width, int& height);

// 按谱面的窗口动作表驱动窗口：bindWindow 绑别人、selfGenerate 自建、unbindWindow 解绑并放回。
// fallbackTitle 非空时，给"谱面没安排过"的 window 对象补一条 0 时刻的模糊绑定
// ——命令行那个标题参数就是这么用的，省得为了一次试放去改谱面。
bool playProgram(const Program& prog, const std::string& fallbackTitle, double durationMs,
                 std::string& err);
#endif

} // namespace wm
