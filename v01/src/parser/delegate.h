#pragma once

// 修饰词代理：两段式（docs/COMPILER.md §2.3）。
//
// 一个修饰词可以在表项里挂上"我要自己处理这句剩下的部分"的代理。代理分两段跑：
//
//   读段（解析期）  `ReadFn`：只能**读**——吃成分、决定读到哪，吃到的塞进捕获袋
//                   （`DelegateCapture`）。它拿不到任何写入口，也看不见缓冲区。
//   产段（编译期）  `EmitFn`：只能**产**——从捕获袋里取值，往缓冲区写动作
//                   （`parser/emit.h` 的两个出口）。它看不见游标，也没有 proceed。
//
// 两段之间唯一的通路是那只捕获袋，所以"解析器不认识任何具体功能"这条不破：
// 解析器只按表问一句"这个修饰词认不认这后半段"，吃与产都由功能侧自己写。
//
// 读段自带三种结局（`Claim`），对应一次性的代理里"认不认、让不让位、吃多少"：
//   不认领  → 这句不是它要的形状，报 WM2069（不在现场凭空补，也不静默跳过）
//   让位    → 常规分派接着读句子的主体（等于一遍式里的 "调了 proceed()"）
//   全吃    → 整句归它，收口必须已经到（等于一遍式里的 "没调 proceed()"）

#include <string>
#include <vector>

#include "ast.h"
#include "buffer.h"
#include "diag.h"
#include "pre.h"

namespace wm {

// 读段能用的手段：全是"这一格还有东西可吃吗 / 吃下来"，没有一处写入口。
// 单位不换算、值域不检查、名字不认识——那些都是功能侧的事（docs/FEATURES.md）。
class ReadSurface {
public:
    virtual ~ReadSurface() = default;

    virtual bool atEnd() const = 0;   // 到本句收口了吗（换行 / '}' / 文件尾）
    virtual bool atBlock() const = 0; // 前面就是个块 `{`

    virtual bool takeParams(std::vector<Arg>& out) = 0;       // 吃一个 `(…)` 参数表
    virtual bool takePath(std::vector<std::string>& out) = 0; // 吃一条路径
    virtual bool takeInstant(Value& out) = 0;                 // 吃一个时刻（数 + 单位，原样）
    virtual bool takeValue(Value& out) = 0;                   // 吃任意一个值
    virtual bool takeExpression(Value& out) = 0;              // 吃一个 `$…$`
    virtual bool takeBlock(Block& out) = 0;                   // 吃一个块（块体已按常规读好）
};

// 读段的三种结局（docs/COMPILER.md §2.3.5）
enum class Claim {
    declined,   // 不认领：这句不归我 → WM2069
    body,       // 让位：常规分派接着读句子的主体
    whole,      // 全吃：整句归我，游标必须已到收口
};

// 读段：吃成分填捕获袋。第二个参数是它自己那条修饰词（`<aside:250ms>` 的 `250ms` 就在里面）
using ReadFn = Claim (*)(ReadSurface&, const Modifier&, DelegateCapture&);

// 产段看到的全部东西：这句、捕获袋、世界、缓冲区、诊断。
// 没有游标、没有 proceed、没有读写入口以外的通道——它只能造动作。
struct EmitSurface {
    const Stmt&            stmt;
    const DelegateCapture& cap;
    const World&           world;
    Program&               prog;
    std::vector<Diag>&     diags;
};

using EmitFn = void (*)(EmitSurface&);

} // namespace wm
