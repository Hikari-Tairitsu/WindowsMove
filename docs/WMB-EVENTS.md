# 编译文件：事件表（.wmb v17）

`v14` 及以前，`.wmb` 全是**表**：窗口采样表、对象采样表、形状轨道。播放器每一帧做的是「按 t 找到行，
在两行之间插值」。谱面里写了什么、曲线是什么形状，编译期全部消失，只剩下行。

`v15` 在表之外加一张**事件表**。事件不是采样的影子，也不是为了把文件压小：事件是**指令**，
它告诉播放器「这一刻要做什么」，至于怎么做到，由事件自己说——读采样、现场求值、还是交给插件。

三者的关系用一句话说清：

- **采样表**是数据。bake 的谱面全读它；live 的谱面可以根本不生成。
- **事件表**是程序。播放器是调度器：游标推进 → 取事件 → 按 `action` 认内容、按 `opcode` 认方式。
- **插件**既可以向事件表贡献事件，也可以在事件到达时被调用。

这份文档只定格式与语义。文中标「拟」的编号都还没进 `kCodes`。

**状态（2026-12-12）**：格式、读写、编译期产出、播放器游标、插件契约五件都已落地。
`SaveCompiled` / `LoadCompiled` 写读四段新数据，装载校验与 `BIN2010`/`BIN2012`/`BIN2013` 已生效；
`CompileChart` 会为每个动画段按窗口发一条 `set` + `sample` 事件（`property` 说明改哪一半，`rowFrom`/`rowTo` 说明读哪一段行），
按第 8 节的四级键排序；`src/cursor.cpp` 的 `EventCursor` 负责推进与分派，`--selftest` 覆盖了它；
`v17` 起一条内核事件在记录里就说清自己改哪个参数、读哪些行，payload 只装插件参数。
插件侧是 ABI 11：`WM_ENTRY_HANDLER`、`WmEvent` / `WmClock` / `WmOut` / `WmHandlerFn`、
`WmEventDecl`（插件只报动词与 flags），注册期 `PLG3008`–`PLG3013`，装载期 handler 表装订
（`BindHandlers`，报 `PLG5001` / `PLG5003` / `PLG5006` / `PLG5007`）。`RUN3001`–`RUN3005` 也进了码表。
**还差两块**：谱面里还没有能写出插件事件的语法（handler 表只能由自测手工构造），
以及 `WmOut::emit_number` 写下的值还没有映射到对象属性上，所以 handler 的结果暂时只落在 `CursorOutcome` 里。
`tween` / `eval` 的编译仍是纸面。`BIN2011` 已随「顺序自动推导」删除。

## 1. 版本与兼容

| 项 | 值 |
| --- | --- |
| 文件版本 | `v17`（`kVersion = 17`，magic 仍是 `WMB1`） |
| 插件 ABI | `11`（`WMOVE_PLUGIN_ABI`；`WmEntry` 的 `events` 是 `WmEventDecl` 数组，号按文件发；`WmEvent` 的 `action` 与 `opcode` 分家，见第 9 节） |
| 读 | 认 `v2`–`v17`，`v17` 之前的事件表按旧编码翻译，`v14` 及以前当作空 |
| 写 | 只写 `v17` |

`v14` 及以前没有事件表，读进来时 `events` 为空，播放器照旧走「只读采样」的老路——
老文件能播，新特性用不上，这是有意的：事件表只增加能力，不改变已有文件的含义。

`v15` → `v16` 只做一件事：把「这条事件做什么」和「这条事件怎么做」从一个号拆成两个字段
（`action` + `opcode`）。读 `v15` 时 `0x0001..0x0004` 被翻译成 `action = set` 加四种 `opcode`，
其余号原样成为 `action`、`opcode` 记 `once`（第 5 节）。

`v16` → `v17` 也只做一件事：把「这条事件改的是哪个参数、读哪两行」从 payload 里挪进记录本身
（`property` / `rowFrom` / `rowTo`）。读 `v16` 时把那三个 `i32` 解出来填进去，下游只认一种形状。

## 2. 文件结构

在 `v14` 的布局之后追加三段，顺序固定：

```text
文件头（既有字段 + 新增 4 个）
窗口表 · 颜色表 · 形状表 · 对象表 · 插件清单（既有）
──── v15 新增（v16 加一字节，v17 加十二字节）────
事件表       u32 count，紧跟 count × 45 字节定长记录，按时间升序
payload 池   u32 totalLen，紧跟 totalLen 字节（插件私有的参数）
字符串池     u32 totalLen，紧跟长度前缀的 UTF-16 串（表达式、属性名）
handler 表   u32 count，紧跟 count 条记录（插件 action 的装订信息）
```

文件头新增四个字段，放在 `targetTitle` 之前：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `mode` | `u8` | `0` = bake（采样表权威），`1` = live（采样表可缺）。v17 只写 `0`，见第 11 节 |
| `eventCount` | `u32` | 事件条数，与事件表段重复，供快速校验 |
| `seedMode` | `u8` | `0` = 每次播放生成 seed，`1` = 用谱面头固定值（值在 `seedValue`） |
| `seedValue` | `u64` | `seedMode = 1` 时使用 |

（`eventCount` 与段内 count 不一致 → `BIN2010`；这两个字段存在是为了「不读完就能判断要不要读」。）

## 3. 事件记录

定长 45 字节（`v15` 是 32，`v16` 加一字节给 `opcode`，`v17` 加十二字节给内容），
**按 `timeMs` 升序**存放，同刻按编译期的稳定顺序（见第 8 节）。一条记录回答三件事：
何时、做什么、怎么做。

| 偏移 | 类型 | 字段 | 说明 |
| --- | --- | --- | --- |
| 0 | `u32` | `id` | 1 起，按写入顺序分配，文件内唯一。0 保留为「无」 |
| 4 | `u16` | `action` | **做什么**：内核动作或插件 action，见第 5 节 |
| 6 | `u8` | `opcode` | **怎么做**：`once` / `tween` / `sample` / `eval`，见第 5 节 |
| 7 | `u8` | `flags` | 见第 4 节 |
| 8 | `u8` | `targetKind` | 见第 6 节 |
| 9 | `f64` | `timeMs` | 主时间轴上的时刻（归零后的绝对毫秒） |
| 17 | `u32` | `targetIndex` | 目标在同 kind 表里的下标 |
| 21 | `u32` | `property` | **改的是哪个参数**：`1` 位置、`2` 尺寸、`0x1000+` 对象参数，见下 |
| 25 | `u32` | `rowFrom` | **采样从哪一行起**，`0` = 不读行 |
| 29 | `u32` | `rowTo` | **采样到哪一行为止** |
| 33 | `u32` | `payload` | payload 池内偏移（只有插件参数在这里） |
| 37 | `u32` | `payloadLen` | 字节数，0 = 无参 |
| 41 | `u32` | `reserved` | 置 0；留给 live 模式的表达式 id |

`action` 与 `opcode` 分开是有意的：一个说「对谁做什么」，一个说「用哪种方式走完」。
同一个 action 可以配不同 opcode（`set` 立刻到位 / `set` 缓动 500 ms / `set` 读采样行），
而谱面用 `<compile=…>` 选的正是后者。把两者塞回一个号，就等于让「怎么走」去决定「是谁的」，
那是 `v15` 之前的毛病。

`property` / `rowFrom` / `rowTo` 是 `v17` 从 payload 里搬出来的，理由只有一个：
**播放器要能只看记录就知道这条事件在做什么**。一条 `set` + `sample` 事件对着窗口的哪一半、读哪一段行，
全在记录里；它不需要解析一段 TLV 才知道自己该干什么，内核也不必为每个新动词再写一个解包器。
`rowFrom == rowTo == 0` 表示这条事件不读行；`opcode == sample` 时若 `property` 为 0 或 `rowTo < rowFrom`，
装载期直接 `BIN2010`——一条声称读行却说不清读哪儿的记录是坏的。

payload 池因此回到它名字的意思：**插件私有的字节**。内核不写、也不读。
插件事件的内容仍然由插件自己解释（第 7 节），只是它不再顺带承担内核的数据。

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

## 5. action 空间与 opcode

这是两个独立的枚举，不要混看。

**`action`（做什么）**，`u16`，分三段，段位不可挪用：

| 范围 | 归属 | 谁分派 |
| --- | --- | --- |
| `0x0000` | 保留（空操作，读到即跳过） | — |
| `0x0001`–`0x00FF` | 内核 | 播放器内置的 switch |
| `0x0100`–`0xFFFF` | 插件 | handler 表 → 插件回调 |

内核 action（九个，编号即段内序号）：

| 码 | 名 | target | 语义 |
| --- | --- | --- | --- |
| `0x0001` | `set` | 对象 / 窗口 / 舞台 | 写一个属性；至于立刻写、缓动、读表还是现算，由 `opcode` 说 |
| `0x0002` | `spawn` | 窗口 / 对象 | 建舞台窗或对象 |
| `0x0003` | `remove` | 同上 | 拆掉 |
| `0x0004` | `show` | 对象 | 出场（可带窗口集合） |
| `0x0005` | `hide` | 对象 | 退场 |
| `0x0006` | `stage` | 舞台 | 舞台属性（层级、位置、是否跟随） |
| `0x0007` | `clock` | 时钟 | 归零 / 换基准 |
| `0x0008` | `call` | 事件 id | 调一组事件，可嵌套（深度上限 8） |
| `0x0009` | `nop` | — | 显式占位，给工具留锚点 |

**`opcode`（怎么做）**，`u8`，只有四种：

| 值 | 名 | 语义 | 播放器如何执行 |
| --- | --- | --- | --- |
| 0 | `none` | 未定，读到即错 | — |
| 1 | `once` | 在这一刻落地，没有长度 | 立刻执行一次 |
| 2 | `tween` | 只写起止值 + 曲线 | 跨 `[timeMs, timeMs + dur]` 插值（求值器未上线时按 `WM6011` 拒绝编译） |
| 3 | `sample` | 行已经烘好 | 读采样表的一段 `(property, rowStart, rowEnd)` |
| 4 | `eval` | 不烘行，也不写端点 | 每帧按表达式现算（同上，未上线） |

`v15` 的旧编码在读取时按下表翻译，`action` 一律补 `once`：

| `v15` 号 | `action` | `opcode` |
| --- | --- | --- |
| `0x0001` | `set` | `once` |
| `0x0002` | `set` | `tween` |
| `0x0003` | `set` | `sample` |
| `0x0004` | `set` | `eval` |
| `0x0005`–`0x000C` | `spawn`…`nop`（按序） | `once` |
| `0x0100` 以上 | 原号 | `once` |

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

payload 是**插件私有**的一串 TLV：`u8 tag` + `u8 保留` + `u16 len` + `len` 字节。
内核事件不写它——`v17` 起内核要的数据（参数、行）都在记录里（第 3 节）。

| tag | 类型 | 载荷 |
| --- | --- | --- |
| 1 | `f64` | 8 字节 |
| 2 | `i32` | 4 字节 |
| 3 | 索引 | 4 字节，按上下文解释（属性、曲线、函数） |
| 4 | 字符串 | 4 字节：字符串池内偏移 |
| 5 | 点 | 16 字节，两个 `f64` |
| 6 | 字节块 | 插件自有，内核不解释 |

留 TLV 而不是「插件自己随便排」，是因为字符串在池里、点在栈上、字节块在插件里，
同一段代码要能同时装下这三样。内核对这一段只做两件事：按 `payload`/`payloadLen` 划出边界，原样交出去。

字符串池只存 UTF-16（长度前缀 `u32`，单位是字符数），表达式、属性名、handler 的动词名都在里面。
池里不去重是刻意的：去重会把「同名的两处写法」合成一个下标，报错时定位就没了。

## 8. 排序

同一时刻的多个事件通常无先后，但有时有依赖（先 `spawn` 才能 `show`）。**作者不写依赖**：事件 id 是编译期分配的，谱面里根本写不出「依赖第 7 号事件」这种话。顺序由编译器推导，作者只有一个把手——`=[operation:N]`（见 `SYNTAX.md` 10.4）。

推导出的排序键是四个标量，从小到大：

1. **时刻** `timeMs`；
2. **块位置**：一条语句属于某个 `operation` 时取该步第一条语句的行号，否则取自己的行号。这决定「这一步落在源文件的哪个位置」，而不是被拉到最前面；
3. **事件动作**：先 `spawn`，再 `set`，再 `show`，再 `stage`/`clock`/`call`，最后 `hide`、`remove`——「先有它，再动它」。**这一级看的是 `action`，不看 `opcode`**：怎么走完和先做谁没关系。**步内部这一级关掉**，因为「这几行是一步、按书写顺序」就是 `operation` 的全部意思；
4. **行号**，最后是**产生顺序**：把被依赖的东西写在前面，它就一定排在前面。

三条结果：

- 排序是一个全序，没有环可成。`BIN2011`（事件依赖成环）因此删除，不再占用编号。
- 文件中不存任何依赖信息，运行期只按表内顺序执行，不做拓扑判断。
- 隐式排序只存在于「作者没说话」的场合；作者一写 `=[operation:N]`，第 3 级自动让位。

## 9. 插件侧（ABI 13）

`WmEntry` 换三个成员，`WmPluginInfo` 不变：

```c
/* 事件到达时调用一次。没有事件要处理就返回 1。 */
typedef int (*WmHandlerFn)(void* user, const WmEvent* ev, const WmClock* clock,
                           WmOut* out, WmError* error);

/* 一个事件：插件说清动词和参数——号与走法都由编译器填。 */
typedef struct WmEventDecl {
    unsigned char      flags;    /* 1 pure / 2 stateful / 4 external */
    const wchar_t*     verb;     /* 谱面里写的动词 */
    const WmParamDecl* params;   /* 参数签名：编译器照它读语句、写 payload */
    int                paramCount;
} WmEventDecl;

typedef struct WmParamDecl {
    const wchar_t* name;      /* NULL = 不具名，按声明顺序匹配 */
    unsigned char  type;      /* WmParamType：1 number / 2 int / 3 文本 / 4 时间 /
                               * 5 坐标 / 6 on-off / 7 点 */
    unsigned char  required;  /* 0 = 可以不写，payload 里就没有这一项 */
} WmParamDecl;

typedef struct WmEntry {
    const wchar_t* name;
    int            kind;       /* 增 WM_ENTRY_HANDLER = 8 */
    void*          user;
    WmExpandFn     expand;     /* handler 必须为 NULL */
    WmExpandFn     render;
    WmCurveFn      curve;
    WmHandlerFn    handler;    /* WM_ENTRY_HANDLER only */
    const WmEventDecl* events; /* 本 entry 提供的事件 */
    int            eventCount;
} WmEntry;
```

**为什么号归编译器**：号要是插件自报，它就成了跨插件共享的命名空间——装了什么会反过来影响一份无关谱面能不能编，
两个插件撞号还得等人撞上才发现。交给编译器之后号只是「这份文件内部的索引」：预处理时按事件首次出现的顺序发
`0x0100`、`0x0101`……写进该文件的 handler 表，冲突不存在，播放层照表找，插件的可安装性只取决于动词名。

草稿里 `verbs` 写成「NULL 结尾」，ABI 8 落地时改成 `verbCount`：内核在注册时逐项检查，长度由调用方声明，
不用担心谁忘了写结尾而让内核读出表外；也让「一项都没有」和「表没写结尾」成为两个能分别报出来的错误。
ABI 9 把 `verbCount` 换成 `eventCount` + `WmEventDecl`（顺带加了 `flags`）；同一个上午 ABI 10 又把 `opcode` 从声明里拿掉——
「谁定义号」这件事，答案在编译层，不在插件里。ABI 11 把 `WmEvent` 里的旧 `opcode` 一分为二：
`action`（是你声明的哪个动词找上了你）与 `opcode`（这条事件怎么走完）。插件从此看到的和文件里记的是同一对事实。

ABI 6 已经因为别的两件事落地过一次：`WmRequest::units`（内核的字面量读法，`motion` 用它接管 `movePosition`）与 `WmError::code`（插件可以把失败报回码表里已有的码）；ABI 7 又把 `emit_move` 换成带通道的 `emit_motion`（`motion` 借此接管 `controlSize` / `controlState`）；ABI 8 是 handler 通道本身；ABI 9/10 定下「插件只声明动词与 flags，号按文件发」；ABI 11 把 `action` 与 `opcode` 分开。详见 [`PLUGINS.md`](PLUGINS.md) 的 2.3 / 3.5 与第 10 节。

`WmEvent` 给 handler 的是**只读视图**，字段与文件里那条记录一一对应（顺序与宽度见第 3 节；`payloadLen` 用 `unsigned int`，
与文件里的 `u32` 一致，不再借 `size_t`）：

```c
typedef struct WmEvent {
    unsigned int   id;
    unsigned short action;      /* 0x0100 以上：你的哪个动词 */
    unsigned char  opcode;      /* 1 once / 2 tween / 3 sample / 4 eval */
    unsigned char  flags;       /* 第 4 节的三位 */
    unsigned char  targetKind;
    unsigned int   targetIndex;
    double         timeMs;
    const void*    payload;     /* 池内原始字节，内核不解释 */
    unsigned int   payloadLen;
} WmEvent;

typedef struct WmClock {
    double nowMs;      /* 本帧时刻 */
    double deltaMs;    /* 距上一次派发，已按固定步长对齐 */
    double durationMs;
    unsigned long long seed;   /* 本次播放会话的随机种子 */
} WmClock;
```

`WmOut` 是 handler 唯一能往回写东西的地方，与 `WmSink` 同一思路：只给动作，不给状态。
第一版只开 `emit_number`（把结果写进事件指向对象的某个属性）。`emit_chunk` 在播放期**是 NULL**：
`.wmb` 打开之后只读，播放时产出的字节没有地方落，收下再丢掉就是骗人。字段留着（值为空），将来有落地路径也不必再动结构体。

**`self` 就是 `WmEntry.user`**，与 `expand` / `curve` 完全一致：内核把这根指针原样递回来，不读、不存、不释放。
handler 要记状态就记在自己那边；seek 重建时内核按第 10 节回放，插件若嫌慢可以自己快照，
但快照只在内存里活一次播放会话，不落进 `.wmb`（落盘会让「同一文件两种结果」成为可能）。

**handler 表**（第 2 节最后一段）是编译期产物：

| 字段 | 类型 | 含义 |
| --- | --- | --- |
| `action` | `u16` | `0x0100` 以上，本文件内唯一，**编译器预处理时按首次出现顺序发** |
| `plugin` | `u32` | 字符串池偏移，插件名 |
| `verb` | `u32` | 字符串池偏移，动词名 |
| `version` | `u32` | 编译时用的插件版本，装订时核对（打包成 `major * 100 + minor`，补丁号不参与：1.2 编的文件在 1.2.7 上照样播） |

这张表是**权威对应表**：号属于哪一行、哪个插件、哪个动词，全写在这里。播放层打开文件时照表装订，
不数插件、不看装载顺序——插件装得早晚、DLL 谁先谁都一样。

装载时逐条解析：插件没装 → `PLG5001`；动词查不到 → `PLG5006`；
同一 `插件.动词` 被绑到两个码 → `PLG5007`；版本低于记录值 → `PLG5003`。四种都不在「事件真的来了」时才报，
而是在打开文件时就把这份 `.wmb` 拒掉——一份指向不存在代码的文件，早失败比晚失败好。
（`PLG5008`「插件换号」随 ABI 10 一起删了：号不再由插件定义，也就没有「换号」这回事。）
解析成功后，播放器拿到的是 `const HandlerBinding*`（函数指针 + `user` + 出错的插件名），运行期不做字符串查找；
`Deactivate()` 会清空全部绑定，因为那些指针指向的插件表已经不存在了。

ABI 12 起，「不可归约的动词要自带完整方案」写进了声明本身：`params` 是编译器读语句的依据（插件不必解析文本），
缺了就在注册期被拒（`PLG3014` / `PLG3016` / `PLG3017`）——一件事要么三层都通，要么当场说不通。

ABI 13 把 `opcodes` 从声明里拿掉了。它问的是"你能怎么走完"，可编译器从来不照它单独决定：总要和自己的掩码取交集，
而自己的掩码才是唯一说话算数的那半。所以那一位其实是拿插件问了一件**文件**的事——和 ABI 10 里那个事件号一样，
答案该由编译期填、写进文件，插件不必知道 `.wmb` 里放了什么。今天 `once` 是唯一能被驱动的走法；
`<compile=tween>` 之类在编译期被 `WM6011` 拒掉时，怪的是播放器，不是插件。

## 10. 播放语义

播放器每帧做四步：

1. `now = clock + speed`，把 `now` 夹进 `[0, duration]`（循环时取模）。
2. 游标从当前位置顺序推进，取出所有 `timeMs <= now` 的事件，按表内顺序执行。
3. 执行时先按 `action` 分派（内核动作走内置 switch，插件动作走绑好的函数指针），再由 `opcode` 决定方式：
   `once` 当场做完；`sample` 什么也不做，因为行已经在采样表里，位置由第 4 步读；`tween` 把区间交给插值；`eval` 交给求值器。
4. 采样表仍按 `now` 取行（`SampleCompiled` 不动），bake 模式下这就是绝大部分帧的工作。

游标的实现是 `src/cursor.h` / `cursor.cpp`（`EventCursor`）。它只做三件事：推进、分派、报错；
绘制和窗口操作一概不碰——那仍然是 `WindowPlayer` 的事。一步走完，`CursorOutcome` 带回来两个计数
（调了几个 handler、其中几个失败）以及 handler 用 `emit_number` 写下的值。

`seek(t)`：

| 情况 | 做法 |
| --- | --- |
| `t >= now` | 正常推进到 `t`，中途事件照常执行（`once` 补做，这正是「快速前进」的含义） |
| `t < now` | 从 0 重放：`pure` 且带长度的跳过（任何 t 都能重算），`stateful` 顺序重演（插件可快照替代），`external` 不落地 |
| 循环回绕 | 同「`t < now`」，回绕点当作一次 seek |

游标会自己发现「`t < last`」并改走重放；宿主不必区分前进和跳回。
此外它拒三种坏表：时间倒序（`RUN3001`）、动作没绑定（`RUN3002`）、handler 失败（`RUN3003`）；
`call` 指坏 id 或嵌套超过 8 层分别是 `RUN3004` / `RUN3005`。这五个码在面板底部状态栏显示，
播放随即停下——继续播一帧「丢了事件的画面」比停下来更糟。

**随机**：编译期不烘焙随机值，事件里只写「范围 + 盐」，取值是

```text
R(seed, id, n) = splitmix64(seed ^ (id * 0x9E3779B97F4A7C15) ^ n) 的高 53 位 / 2^53
```

`seed` 来自播放会话（每次开始播放生成一次），`id` 是事件 id，`n` 是同一事件内的第几个随机量。
它本身是纯函数，所以 `pure` 事件仍可 seek；bake 等价于把随机定死一次，于是 `--diff` 能对拍。

**增量**：闭式解优先（`v0 t + ½ a t²`）；必须迭代的用 `stateful` + **固定步长累加器**
（吃真实帧间隔会让 60 Hz 与 144 Hz 算出不同结果），每 N 秒存一次快照；最后手段才是标「不可 seek」，
并在装载时给一条警告。

## 11. live 模式（v17 只留字段）

`mode = 1` 的语义：采样表可以缺失，`eval` / `tween` 事件带完整参数，播放期现场求值。
`v17` 的编译器只写 `mode = 0`，读到 `1` 报 `BIN2012`。

留字段不实现，是因为 live 需要一套运行期表达式求值器，和「先把事件表跑通」是两件事；
但字段先占住，将来加求值器时文件格式不必再动一次。

## 12. 报错码落位

装配期的问题不进 `RUN`，运行期的问题不归 `PLG`，这条界线照旧。

| 拟号 | 层 | 触发 | 状态 |
| --- | --- | --- | --- |
| `PLG5006` | 装配 | handler 表里的动词，插件没提供 | 已落 |
| `PLG5007` | 装配 | 同一个 `插件.动词` 被绑到两个码 | 已落 |
| `PLG3008`–`PLG3013` | 注册 | handler 缺回调 / 多给 `expand` / 没声明事件 / 动词为空 / 字段放错 / 两个 handler 抢一个动词 | 已落 |
| `BIN2010` | 装载 | 事件表损坏：越界偏移、时间倒序、`eventCount` 对不上 | 已落 |
| `BIN2012` | 装载 | `mode` 不认识（含 v17 写到 `1`） | 已落 |
| `BIN2013` | 编译 | 插件 action 超过 `0xFFFF` 或 handler 数超限 | 已落 |
| `WM6010` | 谱面 | `=[operation:N]` 的 `N` 不在 1~64 | 已落 |
| `RUN3001` | 播放 | 事件表没有按时间排好（游标拒走） | 已落 |
| `RUN3002` | 播放 | 事件的动作在 handler 表里没有绑定 | 已落 |
| `RUN3003` | 播放 | 插件 handler 返回 0（带插件原话） | 已落 |
| `RUN3004` | 播放 | `call` 指向的事件 id 不存在 | 已落 |
| `RUN3005` | 播放 | 游标状态不一致：`call` 嵌套超过 8 层 | 已落 |

`PLG5008`（插件换号）随 ABI 10 删除：号不再由插件定义，就没有「换」这回事。
`RUN3xxx` 的 note 统一带「由 `plugins\xxx.dll` 报告」，编号仍归 `RUN`：
改代码的是插件作者，但发现问题的时刻是播放。

`RUN3003` / `RUN3004` / `RUN3005` 是这一版新落的；原本纸面上的「handler 算出 NaN」「handler 超时」两条
没有落地——前者是 handler 自己的责任（`emit_number` 收下任何 double，内核不去猜它想表达什么），
后者要一套看门狗，等真的出现卡住播放的插件再说，先不占号。

## 13. 插件能力台阶

插件不是四种互斥的类型，是**四级台阶**，一个插件可以站在某一级上，也可以同时具备多级能力。
文件里的插件清单段（v13 起就有）加一个 `capabilities` 位掩码：

| 位 | 名字 | 含义 |
| --- | --- | --- |
| 0 | `translate` | 只套壳：把自家语法翻成内核已有的语句（现有 `statement` 通道） |
| 1 | `compile` | 接管编译：自己烘出几何、轨道或数据块 |
| 2 | `play` | 接管播放：提供 handler，在事件到达时被调用 |
| 3 | `api` | 提供 API 层扩展，供别的插件调用（附属插件的前提） |

位之间是「能做更多」的关系，不是「二选一」。`play` 位为 1 但 handler 表里没有它的 action 是合法的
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
3. 播放器加游标与分派，`sample` 事件走现有 `SampleCompiled`，行为与 v14 对拍。（已做：`src/cursor.cpp`，`--diff` 14 张谱面全 0）
4. ABI 8：`WmEntry` 加 `handler` / `verbs` / `verbCount`，`plugins.cpp` 装订 handler 表。（已做：契约 + 注册校验 + `BindHandlers`）
   - ABI 9 把 `verbs` 换成 `events` / `eventCount`（`WmEventDecl`），ABI 10 再把号从声明里收回编译器（按文件首次出现顺序发 `0x0100` 起），
     装载时按表核对。这样播放层只认表，不认装载顺序。（已做）
   - ABI 11 把 `WmEvent` 的 `opcode` 拆成 `action` + `opcode`。（已做）
   - 还缺一件：谱面里写出插件事件的语法。handler 表能被装订，但编译器还没有产出它的来源，
     所以现在只有自测能手工程造一份表；语法定下来之前不写死。
5. `--diff` 扩成「同谱 bake 两次、一次走事件一次走直读」的对拍。（未做）
6. 文档：`ERRORS.md` 补码、`PLUGINS.md` 补 handler 章节、`SYNTAX.md` 补 `operation` 与推导规则。（已做）
7. `WmOut::emit_number` 的落地：游标已经收下 handler 写的 `(target, property, value)`，
   但「属性名 → 对象属性」的映射还没做，所以这些值目前只进 `CursorOutcome`，没有画到屏上。（未做）
8. `v17`：把内容搬进记录（`property` / `rowFrom` / `rowTo`），payload 从此只装插件参数；
   读 `v16` 时解包那三个 `i32` 填进去。（已做）