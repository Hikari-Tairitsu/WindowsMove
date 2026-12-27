#pragma once

// 窗口语义（window 组件）：一个窗口对象此刻该在哪、多大、怎么活。
//
// 这是功能，不是解析器也不是渲染器的一部分（docs/FEATURES.md）。渲染器只问
// "这一刻的活法和矩形是什么"，然后照着动手；它不知道 position 是比例、
// displayOffset 是像素、ifBind 管的是绑别人的窗口。

#include <string>

#include "buffer.h"

namespace wm {

// 谱面此刻给这个窗口写下的活法
struct WindowWant {
    bool        bind  = false;
    std::string title;
    bool        fuzzy = false;
    bool        show  = true;
};

// 屏幕矩形（像素）
struct WindowBox {
    int left   = 0;
    int top    = 0;
    int width  = 0;
    int height = 0;
};

// 读这一刻的活法；frame 里没有 window 的值时按默认（不绑、露）
WindowWant windowWantOf(const Frame& frame, const std::string& object);

// 左上角 = position(比例 × 屏幕) + displayOffset(像素)，尺寸 = size
WindowBox windowBoxOf(const Frame& frame, const std::string& object);

// `<对象>.window.<…>` 这种路径：拆出对象名。是窗口参数就返回 true
bool windowPathOf(const std::string& path, std::string& object);

} // namespace wm
