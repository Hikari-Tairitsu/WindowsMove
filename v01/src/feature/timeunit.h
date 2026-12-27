#pragma once

// 时间读法：一个 clock 的三个值，加上"一个单位有多长"。
//
// 这是功能，不是解析器的一部分（docs/FEATURES.md）。解析器只会问
// "这个单位多长"、"这个对象的时间基准是什么"，它不知道 beat 要除以 bpm、
// 也不知道 bpm 的默认值是 120。

#include <string>

#include "object.h"

namespace wm {

// 一个 clock 能给解析器的全部东西（docs/COMPONENTS.md §3）
struct ClockSpec {
    double      origin = 0.0;
    double      bpm    = 120.0;
    std::string unit   = "ms";    // 数字不写后缀时按这个解释
};

// 读对象上的 clock；没挂也读得出来（就是默认值）
ClockSpec clockSpecOf(const ObjectDef& obj);

// 单位长度（ms）。认不出就返回 false，报不报诊断由调用方定
bool unitLength(const std::string& unit, double bpm, double& ms);

// 某个组件能不能当时间基准（`<组件:对象>` 那种写法）。
bool isTimeBasisComponent(const std::string& component);

// 认了就把值填进 out；返回 false 表示"这个组件不是时间基准"。
bool timeBasisOf(const std::string& component, const ObjectDef& obj, ClockSpec& out);

} // namespace wm
