# 功能层规范（feature/）

状态：2026-12-27 定稿并落地（批次 12）。适用于 v0.1 的 `v01/src/feature/`。

一句话：**解析器不许认识任何具体功能。** 它只负责词法、语法、表达式、摊平与调度，
其余一切——某个组件有哪些参数、默认值是多少、`beat` 怎么换、`bindWindow` 写哪几条值、
一个窗口此刻该在哪——都归 `feature/`，由功能提供方经解析器给的接口接进去。

---

## 0 · 为什么要有这一层

解析器一旦写了 `"window"`、`"ifBind"`、`"bpm"` 这些字，它就替功能做了决定：

- 加一个组件要改解析器，加一个动词要改解析器，改一个默认值也要改解析器；
- 每个改动都可能碰坏调度逻辑，而调度逻辑与这些名字毫无关系；
- 插件化没有落点——插件要提供"从编译到播放的完整方案"，可它连编译那一段都插不进去。

所以划一条线：解析器提供**形状**（语句、宾语、参数、时刻），功能提供**内容**（名字、值、做法）。

---

## 1 · 接口：解析器给功能方的四样东西

| 接口 | 在哪 | 用途 |
| --- | --- | --- |
| `emitSet(prog, t, path, value, where)` | `parser/emit.h` | 写一条"此刻赋值"事件 |
| `emitSpawn(prog, t, object, where)` | `parser/emit.h` | 写一条"此刻生成窗口"事件 |
| `VerbCall` / `runVerbPlan` | `feature/verbs.h` + `parser/compile.cpp` | 解析器把一次动词调用摊平后交过来 |
| `ReadSurface` / `EmitSurface` | `parser/delegate.h` | 修饰词代理的两段手段：读段借游标，产段拿捕获袋（`COMPILER.md` §2.3） |

**这两个 `emit*` 造的是"动作"，不是"动词"。** 动词（`bindWindow`、`=()=`、`animate`）是 `.wmc` 里
给人写的名字；动作（`track` / `set` / `spawn`）是 `.wmb` 里给程序做的事，只有三种。
一个动词可以产好几条动作，也可以一条都不产（`generateObject` 那条路落在初值表里），
所以功能方写方案时不必迁就"一句动词一条动作"。规矩见 `docs/WMB.md` §0.1。

`VerbCall` 只放摊平后的实参，不放语法树细节以外的东西：

```cpp
struct VerbCall {
    const Stmt& stmt;                  // 原语句（要行号列号、要原文时用）
    const World& world;                // 对象表（要查别的对象时用）
    std::string object;                // 宾语第一段
    std::string component;             // 宾语第二段
    double at;                         // 第一个位置参数换算成绝对时刻（ms）
    std::vector<const Arg*> positional;// 位置参数，[0] 就是 at 那一个
    std::vector<const Arg*> named;     // 具名参数
    Program& prog;                     // 缓冲区：只能经 emitSet / emitSpawn 写
    std::vector<Diag>& diags;          // 报错：码自己选，层用 wm / pre
};
```

解析器在交给功能方之前，只做**与具体功能无关**的四件事：

1. 宾语必须是「对象.组件」两段；
2. 对象必须存在；
3. 宾语指着的那一组件必须真的挂着；
4. 把第一个位置参数按时间基准换算成绝对时刻。

第 3 条要的组件名不是解析器猜的，是方案自己登记的（见 §2 的第三列）。

---

## 2 · 功能方提供什么

| 文件 | 提供 | 谁用 |
| --- | --- | --- |
| `feature/comp.*` | 组件模式：每个组件有哪些 `params` / `members`、哪些 `const`、是否 `mandatory` | 预处理器（查参数名）、`--objects` / `--symbols` |
| `feature/defaults.*` | 叶子表：每个参数的默认值、元组的拆包顺序、`fromChart` 判定 | 解析器（造初值表） |
| `feature/timeunit.*` | `ClockSpec`（`origin` / `bpm` / `unit`）、`unitLength`、`timeBasisOf` | 解析器（时间换算） |
| `feature/verbs.*` | 动词方案登记表：名字、要求哪个组件、实现 | 解析器（调度） |
| `feature/modifier.*` | 修饰词表：名字、`inherits`、代理三段（`read` / `before` / `after`） | 符号表（名字从表里长出来）、解析器（按表问"改不改结果 / 有没有读段"）、编译器（按表叫产段） |
| `feature/window.*` | `windowWantOf`（该绑谁、露不露）、`windowBoxOf`（该在哪、多大）、`windowPathOf` | 渲染器（动手） |

`feature/window.*` 不进解析器：窗口的**值**由 `defaults` + `verbs` 写进缓冲区，
渲染器只按 `windowWantOf` / `windowBoxOf` 的结果动手——它同样不认识 `ifBind`、`displayOffset`。

---

## 3 · 加一个东西要改哪

### 3.1 加一个组件参数

1. `feature/comp.cpp`：把参数写进组件的 `params`（或 `members`）表；
2. `feature/defaults.cpp`：给它一行叶子（默认值 + 若是元组，写第几格）；
3. 要参与窗口行为，才再动 `feature/window.cpp`。

解析器、缓冲区、渲染器都不改。

### 3.2 加一个动作动词

1. `feature/verbs.cpp` 写一个 `void planXxx(VerbCall&)`，用 `emitSet` / `emitSpawn` 把要做的事
   表达成一条条"值在此刻变成什么"；
2. 在 `kVerbPlans[]` 加一行：`{"动词名", "要求的组件名", planXxx}`。

`findVerbPlan` 找不到就说明解析器不认识这个动词，v0.1 报 `WM3013`（"这一版不排它"）。

**第三种方案：`VerbTarget::none`——编译期动词。** 不要宾语、一个动作也不产，只动编译器自己的机件。
v0.1 只有 `unbindPronoun` 一个（退代词账，`feature/pronouns.cpp` 的 `planUnbindPronoun`）。
它不是"例外"，是同一张表里的第三种宾语种类：方案照样由 `feature/` 提供，解析器照样一个字都不认识。

### 3.3 改时间单位

只改 `feature/timeunit.cpp` 的 `unitLength`。必须是**纯函数**：认不出返回 `false`，
报不报诊断、报哪条码由调用方定——这样同一个换算能被 `animate`、`=()=`、动词共用。

### 3.4 加一个修饰词（含代理）

1. 在 `feature/modifier.cpp` 的表里加一行 `ModifierDef`：名字必填，`inherits` / `scope` / `exclusive` 按需，
   代理三段按需；
2. 写代理函数：
   - 读段 `Claim (*)(ReadSurface&, const Modifier&, DelegateCapture&)`——只读，交回 `declined` / `body` / `whole`；
   - 产段 `void (*)(EmitSurface&)`——只产，用 `emitSet` / `emitSpawn`；
3. 符号表不用管：`kernelSymbols` 遍历 `modifierTable()`，名字自动长出来
   （插件用自己的 `registerModifier`，与内核没有特权差别——重名照样 `LNK2001`）。

解析器、编译器、缓冲区都不用改：两段式只让表多几个函数指针，`ReadSurface` / `EmitSurface` 的
形状是解析器定的，功能方只管填。四条规矩：

- **读段不产、产段不读**：产段拿不到游标，想留的东西必须塞进捕获袋（`DelegateCapture`）；
- **不许"管一半"**：交 `whole` 就必须吃到收口，否则 `WM2069`；接管不了就交 `declined`；
- **产段只追加**：已经交出去的动不许改，次序归编译器（前置按书写次序、收尾按逆序）；
- **值怎么用不归代理**：块内继承、`exclusive` 互斥、时刻基准都是解析器/功能层读集合时的事
  （批六起这两条都有码：`WM2087` / `LNK2008`，见 `COMPILER.md` §2.4）。

样板见 `app/selftest.cpp` 的 `[3d]` 段（`aside` / `aside2` / `sink` / `refuse` / `half`），
写法说明见 `AUTHORING.md` §3。

---

## 4 · 边界（写代码时自查）

1. **解析器里不许出现组件名、参数名、动词名、单位名。** 例外只有内核自己的东西：
   `begin`（界标）、`animate`（内核唯一动画函数）、`=()=`、以及三个生成/附着/删除动词的调度占位。
2. **功能方不许直接 `prog.events.push_back`。** 想造事件就 `emitSet` / `emitSpawn`——
   事件的形状（三个字段、行号）是解析器的事，换了形状不该改功能方。
3. **功能方不许读回自己刚写的表。** 值要查就查 `World`（IR-0），不要读 `prog`。
4. **`feature/` 不许被 `buffer/` 依赖。** 依赖方向是 `feature → buffer`，反过来就是错的；
   `buffer.h` 也不 include `feature/`。

---

## 5 · 现状（批次 17）

已搬出去的东西：

| 原来在 | 现在在 |
| --- | --- |
| `common/comp.*`（四张组件模式表） | `feature/comp.*` |
| `parser/compile.cpp`（硬编码默认值与拆包） | `feature/defaults.*`，然后整个函数搬到 `pre::buildInitialValues` |
| `parser/compile.cpp` 的 `unitLen` / `clockOf` 后半（读 `origin` / `bpm` / `unit`） | `feature/timeunit.*` |
| `parser/compile.cpp` 的 `compileWindowOp`（三个窗口动词） | `feature/verbs.*` |
| `render/render.cpp` 的 `rectOf` / `readWant` | `feature/window.*` |
| （新增）代词表与解绑 | `feature/pronouns.*`：`PronounDef` / `findPronoun` / `registerPronoun` / `compareLexical` / `orderByCompare` / `PronounAccounts` / `planUnbindPronoun` |
| （批五）修饰词表与代理两段 | `feature/modifier.*`：`ModifierDef`（`read` / `before` / `after`）/ `findModifier` / `registerModifier` / `modifierTable`；两段的手段在 `parser/delegate.h` |
| （批六）修饰词表的三栏判据 | `ModifierDef` 加 `exclusive`，四件内核修饰词的 `scope` 登记成 `both`；判据分两处：`scope` 在 `pre/pre.cpp` 的 `checkNames`（`LNK2008`），`inherits` 下沉与同层互斥在 `parser/compile.cpp`（`checkModifierLayer` / `clockOf`） |
| （批七）资源类型表 + 预制件 | 类型表在 `link/link.*`（`ResourceKindDef{name, generator}`、`findResourceKind`、`resourceKindTable`，v0.1 只有 `prefab` → `createPrefab`）；登记 `#define` 在 `link::scanDirectives`，内容与复制在 `pre/pre.cpp`（`buildPrefab` / `applyPrefab`），两向校正在 `pre::auditResources` |
| （批八）代词的第二处挂点与值域判据 | 生成动词词块之后的 `into` 在 `parser/compile.cpp`（`bindProduct`：按 `VerbClass::spawn` 认、有宾语取宾语、没宾语取第一个位置参数），展开处的值域判据也在那里（按表项 `target`，`WM2072`）。修饰词表项**没有** `channel` 一栏——那句话走哪条通道在 v0.1 由动词类别定 |

解析器里剩下的字面量，都是内核自己的：`begin` / `animate` / `from` / `to` / `expr` / `into` / `unbindPronoun`（只是挂代词的关键词，
不认代词名），以及 `generateObject` / `attachComponent` / `removeObject` 的"这一版不排"占位。

`compile.cpp` 因此只剩三段：词的排版（轨道与事件怎么写）、内核两式（`animate`、`=()=`）、
以及调度（谁交给谁）。
