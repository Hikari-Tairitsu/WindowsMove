#pragma once

// 渲染器（docs/PLAYER.md §4）：把缓冲区里的值搬到"一个目标"上。
// 它不看动词、不解释语法，只做两件事——按时刻把事件游标往前推，把不一致的状态施加出去。
//
// v0.1 的目标只有三种，都是同一个渲染器的不同后端：
//   往控制台打（headless，能自测）、驱动一个已有的真实窗口、自己造一个纯黑的窗口。

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "buffer.h"

namespace wm {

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

// 按事件表驱动窗口。窗口怎么活由 window.ifBind / targetTitle / ifFuzzy 这三个值说了算：
// 初值给的是开场的活法，set 事件改的是中途的活法，spawn 事件造一个自己的窗口。
// fallbackTitle 非空时，给"谱面没写过活法"的 window 对象补一条模糊绑定
// ——命令行那个标题参数就是这么用的，省得为了一次试放去改谱面。
bool playProgram(const Program& prog, const std::string& fallbackTitle, double durationMs,
                 std::string& err);
#endif

} // namespace wm
