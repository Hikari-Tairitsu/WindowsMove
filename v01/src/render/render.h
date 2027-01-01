#pragma once

// 渲染器（docs/PLAYER.md §5）：把缓冲区里的值搬到"一个目标"上。
//
// 它不认识语法、不认识动词、不认识事件——只认识**值**。
// 输入是 RenderInput：一张对象表 + 一个「给我 t 时刻的值」的取值函数 + 自建窗口的时刻表。
// 于是同一份渲染器既能播缓冲区（Program），也能播纯采样表（.wma）：
// 后者只是把"算值"换成了"查表"，对渲染器没有任何区别。
//
// v0.1 的目标只有三种，都是同一个渲染器的不同后端：
//   往控制台打（headless，能自测）、驱动一个已有的真实窗口、自己造一个纯黑的窗口。

#include <functional>
#include <string>
#include <utility>
#include <vector>

#include "buffer.h"
#include "wma.h"

namespace wm {

// 渲染器要的东西全在这里，多一样也不要
struct RenderInput {
    std::vector<SampledObject>   objects;      // 只要名字 + 有没有 window + 谱面写没写过活法
    std::function<Frame(double)> at;           // t 时刻的整帧
    double                       duration = 0.0;
    std::vector<OwnWindow>       ownWindows;   // 自建窗口的时刻表
    // 谱面声明的种子**选取方式名**（不是种子值）。开播那一刻按它取一次，
    // 取到的值不落在任何地方，只挂在这一次播放上（docs/PLAYER.md §5）
    std::string                  seedSource = "default";
};

// 两个来源：缓冲区、采样表。at 里的引用在 play() 期间有效
RenderInput inputFromProgram(const Program& prog);
RenderInput inputFromSampled(const Sampled& sm);

// 按 stepMs 一帧一帧走，从 0 到 duration；cb 收到（时刻, 全体参数值）
void playHeadless(const Program& prog, double stepMs, double durationMs,
                  const std::function<void(double, const Frame&)>& cb);
void playHeadless(const Sampled& sm, double stepMs, double durationMs,
                  const std::function<void(double, const Frame&)>& cb);

#if defined(_WIN32)
// 句柄直接用 void* 传，免得把 <windows.h> 拖进头文件
// exact = true 时标题要全等，false 时含这段文字即可
bool findWindow(const std::string& needle, bool exact, void** hwnd, std::string& title);
bool findWindowByTitle(const std::string& needle, void** hwnd, std::string& title);

// 某个窗口现在的屏幕矩形（像素）。给人看的诊断：播放前后各量一次就知道动没动
bool windowRect(void* hwnd, int& left, int& top, int& width, int& height);

// 驱动窗口。窗口怎么活由 window.ifBind / targetTitle / ifFuzzy 这三个值说了算：
// 每帧读一遍值、和眼下真的状态比一比，不一致才动手。所以状态可以来自初值、
// 来自事件、来自一句 `=()=`，也可以来自采样表里的一个阶梯通道——对它都是值。
// fallbackTitle 非空时，给"谱面没写过活法"的 window 对象补一条模糊绑定
// ——命令行那个标题参数就是这么用的，省得为了一次试放去改谱面。
bool play(const RenderInput& in, const std::string& fallbackTitle, double durationMs,
          std::string& err);

bool playProgram(const Program& prog, const std::string& fallbackTitle, double durationMs,
                 std::string& err);
bool playSampled(const Sampled& sm, const std::string& fallbackTitle, double durationMs,
                 std::string& err);
#endif

} // namespace wm
