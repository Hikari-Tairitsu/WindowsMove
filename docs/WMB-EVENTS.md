# 编译文件：事件表（.wmb v15 草案）

`v14` 及以前，`.wmb` 全是**表**：窗口采样表、对象采样表、形状轨道。播放器每一帧做的是「按 t 找到行，
在两行之间插值」。谱面里写了什么、曲线是什么形状，编译期全部消失，只剩下行。

`v15` 在表之外加一张**事件表**。事件不是采样的影子，也不是为了把文件压小：事件是**指令**，
它告诉播放器「这一刻要做什么」，至于怎么做到，由事件自己说——读采样、现场求值、还是交给插件。

三者的关系用一句话说清：

- **采样表**是数据。bake 的谱面全读它；live 的谱面可以根本不生成。
- **事件表**是程序。播放器是调度器：游标推进 → 取事件 → 按 opcode 分派。
- **插件**既可以往事件表里写事件，也可以在事件到达时被调用。

这份文档只定格式与语义，不含实现。文中标「拟」的编号都还没进 `kCodes`。

**状态（2026-12-12）**：格式、读写、编译期产出三件都已落地——`SaveCompiled` / `LoadCompiled` 写读四段新数据，
装载校验与 `BIN2010`/`BIN2012`/`BIN2013` 已生效；`CompileChart` 会为每个动画段按窗口发一条 `sample` 事件
（payload 三个 `i32`：属性、起始行、结束行），并按第 8 节的四级键排序。播放器还没有游标，`tween` 事件与 `RUN3xxx` 仍只是纸面。
`BIN2011` 已随「顺序自动推导」删除。

## 1. 版本与兼容

| 项 | 值 |
| --- | --- |
| 文件版本 | `v15`（`kVersion = 15`，magic 仍是 `WMB1`） |
| 插件 ABI | `6`（`WMOVE_PLUGIN_ABI`；`WmEntry` 增两个成员，`WmRequest::units` 与 `WmError::code` 也在这一版，见第 9 节） |
| 读 | 认 `v2`–`v15`，`v15` 之前的事件表当作空 |
| 写 | 只写 `v15` |

`v14` 及以前没有事件表，读进来时 `events` 为空，播放器照旧走「只读采样」的老路——
老文件能播，新特性用不上，这是有意的：事件表只增加能力，不改变已有文件的含义。

## 2. 文件结构

在 `v14` 的布局之后追加三段，顺序固定：

```text
文件头（既有字段 + 新增 4 个）
窗口表 · 颜色表 · 形状表 · 对象表 · 插件清单（既有）
──── v15 新增 ────
事件表       u32 count，紧跟 count × 32 字节定长记录，按时间升序
payload 池   u32 totalLen，紧跟 totalLen 字节（事件的变长参数）
字符串池     u32 totalLen，紧跟长度前缀的 UTF-16 串（表达式、属性名）
handler 表   u32 count，紧跟 count 条记录（插件 opcode 的装订信息）
```

文件头新增四个字段，放在 `targetTitle` 之前：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `mode` | `u8` | `0` = bake（采样表权威），`1` = live（采样表可缺）。v15 只写 `0`，见第 11 节 |
| `eventCount` | `u32` | 事件条数，与事件表段重复，供快速校验 |
| `seedMode` | `u8` | `0` = 每次播放生成 seed，`1` = 用谱面头固定值（值在 `seedValue`） |
| `seedValue` | `u64` | `seedMode = 1` 时使用 |

（`eventCount` 与段内 count 不一致 → `BIN2010`；这两个字段存在是为了「不读完就能判断要不要读」。）

## 3. 事件记录

定长 32 字节，**按 `timeMs` 升序**存放，同刻按编译期的稳定顺序（见第 8 节）。

| 偏移 | 类型 | 字段 | 说明 |
| --- | --- | --- | --- |
| 0 | `u32` | `id` | 1 起，按写入顺序分配，文件内唯一。0 保留为「无」 |
| 4 | `u16` | `opcode` | 见第 5 节 |
| 6 | `u8` | `flags` | 见第 4 节 |
| 7 | `u8` | `targetKind` | 见第 6 节 |
| 8 | `f64` | `timeMs` | 主时间轴上的时刻（归零后的绝对毫秒） |
| 16 | `u32` | `targetIndex` | 目标在同 kind 表里的下标 |
| 20 | `u32` | `payload` | payload 池内偏移 |
| 24 | `u32` | `payloadLen` | 字节数，0 = 无参 |
| 28 | `u32` | `reserved` | 置 0；留给 live 模式的表达式 id |

`id` 同时是随机数的盐（第 10 节），所以它必须稳定：同一份谱面编译两次，`id` 不变。

## 4. 能力位（flags）

三个位描述「这条事件在时间轴上可不可以被跳过」，直接决定 seek 能不能成立：

| 位 | 名字 | 判据 | seek 时怎么办 |
| --- | --- | --- | --- |
| bit0 | `pure` | 给定 `timeMs` 与 payload，结果唯一确定 | 直接重算，不必回放 |
| bit1 | `stateful` | 结果依赖之前发生过什么 | 从 0 回放，或由插件快照恢复 |
| bit2 | `external` | 会对内核之外的世界动手（建窗、发消息、动别人的窗口） | 跳过去时的那一次不补做，只在真正跨过时做一次 |

只允许置一位：`pure` 与 `stateful` 互斥，`external` 可以和一个组合（真实世界动作往往也不纯），
组合写法的语义是「按 stateful 重建状态，但重建路径上的 external 落地被抑制」。

三条例子，按容易搞错的程度排：

- `sample`（读一行采样）→ `pure`。任何 t 都查得到，回放与直达结果一样。
- `tween` 的累加器版本 → `stateful`。它靠「上一帧的值 + 步长」推进，跳过去就少了中间项。
- `spawn`（建舞台窗）→ `external`。seek 到 3000 ms 时不该把 0–3000 之间建了又关的窗口再演一遍。

## 5. opcode 空间

`u16`，分三段，段位不可挪用：

| 范围 | 归属 | 谁分派 |
| --- | --- | --- |
| `0x0000` | 保留（空操作，读到即跳过） | — |
| `0x0001`–`0x00FF` | 内核 | 播放器内置的 switch |
| `0x0100`–`0xFFFF` | 插件 | handler 表 → 插件回调 |

内核 opcode（初稿十二个，编号即段内序号）：

| 码 | 名 | target | 语义 |
| --- | --- | --- | --- |
| `0x0001` | `set` | 对象 / 窗口 / 舞台 | 把一个属性置为常量 |
| `0x0002` | `tween` | 同上 | 从当前值缓动到目标值，跨 `[timeMs, timeMs + dur]` |
| `0x0003` | `sample` | 窗口 / 对象 | 取采样表的一段 `(track, rowStart, rowEnd)` 依次应用 |
| `0x0004` | `eval` | 同上 | 现场求值：字符串池里的表达式 + 本次的作用域 |
| `0x0005` | `spawn` | 窗口 / 对象 | 建舞台窗或对象 |
| `0x0006` | `remove` | 同上 | 拆掉 |
| `0x0007` | `show` | 对象 | 出场（可带窗口集合） |
| `0x0008` | `hide` | 对象 | 退场 |
| `0x0009` | `stage` | 舞台 | 舞台属性（层级、位置、是否跟随） |
| `0x000A` | `clock` | 时钟 | 归零 / 换基准 |
| `0x000B` | `call` | 事件 id | 调一组事件，可嵌套（深度上限 8） |
| `0x000C` | `nop` | — | 显式占位，给工具留锚点 |

**没有 `jump`**。时间轴必须单调，seek 才成立；循环由播放器做，不由谱面做。
需要「回到前面重演」的写法一律在编译期展开成重复的事件。

## 6. target 编码

`targetKind` 取值：

| 值 | 指向 | `targetIndex` 含义 |
| --- | --- | --- |
| 0 | 无 | 忽略（全局事件） |
| 1 | 窗口 | `windows` 表下标 |
| 2 | 对象 | `objectTable` 下标 |
| 3 | 形状 | `shapes` 表下标 |
| 4 | 颜色 | `colors` 表下标 |
| 5 | 舞台 | 0 = 本谱面自建的那个，其余留给宿主 |
| 6 | 时钟 | 时钟槽位 |
| 7 | 事件 | `targetIndex` = 另一个事件的 `id`（`call` 用） |

下标越界在**装载时**就查，报 `BIN2010`（表坏了），不拖到播放期。

## 7. payload 与字符串池

payload 是一串 TLV：`u8 tag` + `u8 保留` + `u16 len` + `len` 字节。

| tag | 类型 | 载荷 |
| --- | --- | --- |
| 1 | `f64` | 8 字节 |
| 2 | `i32` | 4 字节 |
| 3 | 索引 | 4 字节，按上下文解释（属性、曲线、函数） |
| 4 | 字符串 | 4 字节：字符串池内偏移 |
| 5 | 点 | 16 字节，两个 `f64` |
| 6 | 字节块 | 插件自有，内核不解释 |

用 TLV 而不是定长结构，是为了同一套读写代码能给十二个 opcode 用，也为了让插件 payload 走同一条路。

字符串池只存 UTF-16（长度前缀 `u32`，单位是字符数），表达式、属性名、handler 的动词名都在里面。
池里不去重是刻意的：去重会把「同名的两处写法」合成一个下标，报错时定位就没了。

## 8. 排序

同一时刻的多个事件通常无先后，但有时有依赖（先 `spawn` 才能 `show`）。**作者不写依赖**：事件 id 是编译期分配的，谱面里根本写不出「依赖第 7 号事件」这种话。顺序由编译器推导，作者只有一个把手——`=[operation:N]`（见 `SYNTAX.md` 10.4）。

推导出的排序键是四个标量，从小到大：

1. **时刻** `timeMs`；
2. **块位置**：一条语句属于某个 `operation` 时取该步第一条语句的行号，否则取自己的行号。这决定「这一步落在源文件的哪个位置」，而不是被拉到最前面；
3. **事件种类**：先 `spawn`，再 `set`，再 `show`，再 `sample`/`tween`/`eval`/`stage`，最后 `hide`、`remove`——「先有它，再动它」。**步内部这一级关掉**，因为「这几行是一步、按书写顺序」就是 `operation` 的全部意思；
4. **行号**，最后是**产生顺序**：把被依赖的东西写在前面，它就一定排在前面。

三条结果：

- 排序是一个全序，没有环可成。`BIN2011`（事件依赖成环）因此删除，不再占用编号。
- 文件中不存任何依赖信息，运行期只按表内顺序执行，不做拓扑判断。
- 隐式排序只存在于「作者没说话」的场合；作者一写 `=[operation:N]`，第 3 级自动让位。

## 9. 插件侧（ABI 8）

`WmEntry` 增两个成员，`WmPluginInfo` 不变：

```c
/* 事件到达时调用一次。没有事件要处理就返回 1。 */
typedef int (*WmHandlerFn)(void* user, const WmEvent* ev, const WmClock* clock,
                           WmOut* out, WmError* error);

typedef struct WmEntry {
    const wchar_t* name;
    int            kind;       /* 增 WM_ENTRY_HANDLER = 8 */
    void*          user;
    WmExpandFn     expand;
    WmExpandFn     render;
    WmCurveFn      curve;
    WmHandlerFn    handler;    /* WM_ENTRY_HANDLER only */
    const wchar_t* const* verbs;   /* 本 entry 提供的动词名，NULL 结尾 */
} WmEntry;
```

ABI 6 已经因为别的两件事落地过一次：`WmRequest::units`（内核的字面量读法，`motion` 用它接管 `movePosition`）与 `WmError::code`（插件可以把失败报回码表里已有的码）；ABI 7 又把 `emit_move` 换成带通道的 `emit_motion`（`motion` 借此接管 `controlSize` / `controlState`）。这两个版本都已经用掉了，handler 通道需要自己的那一次 bump（8）：`WmEntry` 加两个成员、`plugins.cpp` 装订 handler 表。详见 [`PLUGINS.md`](PLUGINS.md) 的 2.6 / 2.8 与第 10 节。

`WmEvent` 给 handler 的是**只读视图**，字段与文件里那条记录一一对应：

```c
typedef struct WmEvent {
    unsigned int  id;
    unsigned int  opcode;      /* 0x0100 以上 */
    unsigned int  flags;       /* 第 4 节的三位 */
    unsigned int  targetKind;
    unsigned int  targetIndex;
    double        timeMs;
    const void*   payload;     /* 池内原始字节，内核不解释 */
    size_t        payloadLen;
} WmEvent;

typedef struct WmClock {
    double nowMs;      /* 本帧时刻 */
    double deltaMs;    /* 距上一次派发，已按固定步长对齐 */
    double durationMs;
    unsigned long long seed;   /* 本次播放会话的随机种子 */
} WmClock;
```

`WmOut` 是 handler 唯一能往回写东西的地方，与 `WmSink` 同一思路：只给动作，不给状态。
第一版只有 `emit_number`（把结果写进对象的某个属性）和 `emit_chunk`（往 `.wmb` 里塞自己的数据）。

**`self` 就是 `WmEntry.user`**，与 `expand` / `curve` 完全一致：内核把这根指针原样递回来，不读、不存、不释放。
handler 要记状态就记在自己那边；seek 重建时内核按第 10 节回放，插件若嫌慢可以自己快照，
但快照只在内存里活一次播放会话，不落进 `.wmb`（落盘会让「同一文件两种结果」成为可能）。

**handler 表**（第 2 节最后一段）是编译期产物：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `opcode` | `u16` | `0x0100` 以上，本文件内唯一 |
| `plugin` | `u32` | 字符串池偏移，插件名 |
| `verb` | `u32` | 字符串池偏移，动词名 |
| `version` | `u32` | 编译时用的插件版本，装订时核对 |

装载时逐条解析：插件没装 → `PLG5001`；动词查不到 → `PLG5006`；版本低于记录值 → `PLG5003`。
解析成功后，播放器把这条 opcode 绑成函数指针，运行期不做字符串查找。

## 10. 播放语义

播放器每帧做四步：

1. `now = clock + speed`，把 `now` 夹进 `[0, duration]`（循环时取模）。
2. 游标从当前位置顺序推进，取出所有 `timeMs <= now` 的事件，按表内顺序执行。
3. 执行时按 opcode 分派：内核 opcode 走内置 switch，插件 opcode 走绑好的函数指针。
4. 采样表仍按 `now` 取行（`SampleCompiled` 不动），bake 模式下这就是绝大部分帧的工作。

`seek(t)`：

| 情况 | 做法 |
| --- | --- |
| `t >= now` | 正常推进到 `t`，中途事件照常执行 |
| `t < now` | 从 0 重放：`pure` 按 `t` 直接算，`stateful` 顺序重演（插件可 `restore` 快照替代），`external` 只重建状态、不落地 |
| 循环回绕 | 同「`t < now`」，回绕点当作一次 seek |

**随机**：编译期不烘焙随机值，事件里只写「范围 + 盐」，取值是

```text
R(seed, id, n) = splitmix64(seed ^ (id * 0x9E3779B97F4A7C15) ^ n) 的高 53 位 / 2^53
```

`seed` 来自播放会话（每次开始播放生成一次），`id` 是事件 id，`n` 是同一事件内的第几个随机量。
它本身是纯函数，所以 `pure` 事件仍可 seek；bake 等价于把随机定死一次，于是 `--diff` 能对拍。

**增量**：闭式解优先（`v0 t + ½ a t²`）；必须迭代的用 `stateful` + **固定步长累加器**
（吃真实帧间隔会让 60 Hz 与 144 Hz 算出不同结果），每 N 秒存一次快照；最后手段才是标「不可 seek」，
并在装载时给一条警告。

## 11. live 模式（v15 只留字段）

`mode = 1` 的语义：采样表可以缺失，`eval` / `tween` 事件带完整参数，播放期现场求值。
`v15` 的编译器只写 `mode = 0`，读到 `1` 报「这版还不认」（拟 `BIN2012`）。

留字段不实现，是因为 live 需要一套运行期表达式求值器，和「先把事件表跑通」是两件事；
但字段先占住，`v16` 加求值器时文件格式不必再动一次。

## 12. 报错码落位

装配期的问题不进 `RUN`，运行期的问题不归 `PLG`，这条界线照旧。

| 拟号 | 层 | 触发 |
| --- | --- | --- |
| `PLG5006` | 装配 | handler 表里的动词，插件没提供 |
| `PLG5007` | 装配 | 同一个 `插件.动词` 被两个 entry 提供 |
| `BIN2010` | 装载 | 事件表损坏：越界偏移、时间倒序、`eventCount` 对不上 |
| `BIN2012` | 装载 | `mode` 不认识（含 v15 写到 `1`） |
| `BIN2013` | 编译 | 插件 opcode 超过 `0xFFFF` 或 handler 数超限 |
| `WM6010` | 谱面 | `=[operation:N]` 的 `N` 不在 1~64 |
| `RUN3001` | 播放 | 事件要调 handler，装订时没绑上 |
| `RUN3002` | 播放 | handler 返回失败 |
| `RUN3003` | 播放 | handler 算出非有限值（NaN / Inf） |
| `RUN3004` | 播放 | handler 超时 |
| `RUN3005` | 播放 | 事件指向的目标已经没了 |

`RUN3xxx` 的 note 统一带「由 `plugins\xxx.dll` 报告」，编号仍归 `RUN`：
改代码的是插件作者，但发现问题的时刻是播放。

## 13. 插件能力台阶

插件不是四种互斥的类型，是**四级台阶**，一个插件可以站在某一级上，也可以同时具备多级能力。
文件里的插件清单段（v13 起就有）加一个 `capabilities` 位掩码：

| 位 | 名字 | 含义 |
| --- | --- | --- |
| 0 | `translate` | 只套壳：把自家语法翻成内核已有的语句（现有 `statement` 通道） |
| 1 | `compile` | 接管编译：自己烘出几何、轨道或数据块 |
| 2 | `play` | 接管播放：提供 handler，在事件到达时被调用 |
| 3 | `api` | 提供 API 层扩展，供别的插件调用（附属插件的前提） |

位之间是「能做更多」的关系，不是「二选一」。`play` 位为 1 但 handler 表里没有它的 opcode 是合法的
（这个谱面没用它的动词），不算错。

## 14. 本版不做

- **live 求值**（第 11 节）：只留字段。
- **快照落盘**：只在内存里活一次会话。
- **per-track 模式**：先按整张谱面选 bake / live，按轨道选留到以后。
- **`jump`**：不做，理由见第 5 节。
- **列号**：事件表报错只有行号，和现有诊断一致。

## 15. 落地顺序

1. `compiled.h` 加 `CompiledEvent` / `kEventFlags` / `Opcode` 枚举，`SaveCompiled` / `LoadCompiled` 写读三段新数据。（已做）
2. `chart.cpp` / `CompileChart` 在编译期产出事件、按第 8 节四级键排序后分配 id。（已做：只发 `sample` 段事件）
   - **`tween` 暂时不发**。bake 的文件里，一条 `tween` 与它烘出来的那些行是同一组数字的第二份拷贝，
     而事件表不是采样的影子；它的价值在 live 模式（行可以缺失，事件里的数就是唯一一份）。
     等求值器上线再发，而不是现在先写一份用不上的。
3. 播放器加游标与分派，`sample` 事件走现有 `SampleCompiled`，行为与 v14 对拍。
4. ABI 8：`WmEntry` 加 `handler` / `verbs`，`plugins.cpp` 装订 handler 表。
5. `--diff` 扩成「同谱 bake 两次、一次走事件一次走直读」的对拍。
6. 文档：`ERRORS.md` 补码、`PLUGINS.md` 补 handler 章节、`SYNTAX.md` 补 `operation` 与推导规则。（已做）