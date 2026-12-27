#pragma once

// 生成器（docs/PLAYER.md §6）：站在缓冲区的下游。
//
// 缓冲区之后，一切只剩值——对象名、每帧的每个参数、什么时候造窗口。
// 值是可以"打包"的，于是生成器只做两件事：
//   1) 把值烘成纯采样表，后缀 .wma（谁都能读，也不需要编译器）；
//   2) 把 .wma 塞进一份 exe 的尾巴里，双击就和此刻运行结果一致。
//
// 它不参与播放链路：渲染器不认识它，它只读缓冲区的静态区。

#include <cstddef>
#include <string>

#include "buffer.h"
#include "wma.h"

namespace wm {

// 从谱面直接烘一份采样表：等价于"编译 → 逐帧取样 → 写表"
bool bakeToWma(const Program& prog, double stepMs, const std::string& outPath,
               std::string& err);

// 打包：把自己复制到 outExe，尾部追加 wma 字节 + 24 字节 trailer
bool packExe(const std::string& wmaPath, const std::string& outExe, std::string& err);

// 从一份 exe 映像（内存）里认出内嵌的采样表。没内嵌就返回 false
bool loadEmbedded(const void* image, std::size_t size, Sampled& sm, std::string& err);

// 读自己这份 exe，看尾巴上有没有内嵌表。打包体无参启动时走这条路
bool embeddedSample(Sampled& sm, std::string& err);

} // namespace wm
