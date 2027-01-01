#include "seeds.h"

#include <chrono>
#include <random>
#include <string>

namespace wm {

std::uint64_t seedFromClock() {
    // 当前时钟的读数，不混熵、不加工：同一个时刻两次启动会拿到相近的数，
    // 这是刻意的——要复现就记下种子本身（docs/LINKER.md §5.11）。
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    return static_cast<std::uint64_t>(
        std::chrono::duration_cast<std::chrono::nanoseconds>(now).count());
}

std::uint64_t seedFromEntropy() {
    // 系统熵源：两次调用拼成一个 64 位（random_device 只保证 32 位）
    std::random_device rd;
    const std::uint64_t hi = static_cast<std::uint64_t>(rd()) << 32;
    const std::uint64_t lo = static_cast<std::uint64_t>(rd());
    return hi | lo;
}

namespace {

// 两档都是保留名，谁也不覆盖谁；插件后面接着加
const SeedSourceDef kSeedSources[] = {
    {"default", seedFromClock},
    {"entropy", seedFromEntropy},
};

} // namespace

const SeedSourceDef* findSeedSource(const std::string& name) {
    for (const SeedSourceDef& e : kSeedSources) {
        if (name == e.name) return &e;
    }
    return nullptr;
}

std::uint64_t takeSessionSeed(const std::string& source, std::string& usedName) {
    const SeedSourceDef* def = findSeedSource(source);
    if (!def) {
        def = findSeedSource("default");
        usedName = "default";
    } else {
        usedName = def->name;
    }
    return def->get();
}

} // namespace wm
