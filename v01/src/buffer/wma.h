#pragma once

// .wma：纯采样表（docs/WMA.md）。
//
// 缓冲区之后一切「只剩值」，于是可以把轨道与事件整个摊平：
//   数字通道 → 等间隔网格，取值靠线性插值；
//   布尔 / 字符串通道 → 只在变化的那一刻记一笔，取值靠"往前找最后一条"。
// 播放器拿到它就不需要表达式、不需要事件游标——只剩查表 + 施加。
//
// 它属于缓冲区这一层：纯数据 + 纯查询，谁读都行。生成器只是往这里写了一笔（gen/）。

#include <string>
#include <utility>
#include <vector>

#include "buffer.h"

namespace wm {

struct SampledObject {
    std::string name;
    bool        hasWindow = false;
    bool        arranged  = false;   // 谱面自己写过 window.* 的值（命令行标题不必再补）
};

struct SampleChannel {
    std::string path;
    ValKind     kind = ValKind::num;

    // kind == num：grid[i] 是 t = i * step 处的值，末尾多一格收住 duration
    std::vector<double> grid;

    // kind != num：变化点，第一个一定是 t = 0 的初值
    std::vector<std::pair<double, Val>> marks;
};

// 自建窗口：某对象在某一刻给自己造一个窗口（v0.1 每个对象一次）
struct OwnWindow {
    std::string object;
    double      start = 0.0;
};

struct Sampled {
    double                     duration = 0.0;
    double                     step     = 10.0;
    std::vector<SampledObject> objects;
    std::vector<SampleChannel> channels;
    std::vector<OwnWindow>     ownWindows;
};

// 烘焙：把缓冲区摊成"只有值"的表。stepMs <= 0 时取 10ms
Sampled bake(const Program& prog, double stepMs);

// t 时刻的整帧（数值插值、阶梯取前值）
Frame sampleAt(const Sampled& sm, double t);

// 文件读写
bool writeWma(const Sampled& sm, const std::string& path, std::string& err);
bool readWma(const std::string& path, Sampled& sm, std::string& err);
bool readWmaFromMemory(const void* data, size_t size, Sampled& sm, std::string& err);

} // namespace wm
