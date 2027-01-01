#pragma once

// 种子怎么来（docs/LINKER.md §5.11）：`randseed` 的值谁都写不了，
// 谱面只选**选取方式**（约定区一行 `#randseed 选取方式名`，不写就是 `default`），
// 值在开播那一刻按这个方式生成，一次播放只生成一次。
//
// 这张表是"从哪儿取"的唯一答案，两档是内核保留名：
//   default  当前时钟（开播那一刻的读数，不混熵、不加工）
//   entropy  系统熵源
// 插件可以补名字（同一个 uint64_t() 形状：纯计算、无参、不读谱面与播放状态）。
// 打乱不归这里管：内核把用它播种的引擎递下去，谁洗牌谁用标准库的 shuffle。

#include <cstdint>
#include <string>

namespace wm {

struct SeedSourceDef {
    const char* name;
    std::uint64_t (*get)();
};

// 名字不在表里就是 nullptr（报 LNK2010）
const SeedSourceDef* findSeedSource(const std::string& name);

// 内核两档
std::uint64_t seedFromClock();
std::uint64_t seedFromEntropy();

// 开播那一刻调一次。名字查不到时退回 `default`（加载期已经报过 BIN4007，
// 这里不再报第二遍），并把真正用到的名字写回 usedName，好让人照着复现。
std::uint64_t takeSessionSeed(const std::string& source, std::string& usedName);

} // namespace wm
