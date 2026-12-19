# WindowsMove 插件编写参考

写给要写插件的人：插件能扩展什么、必须交什么、内核替你做什么、出错时你该说什么。

语法本身（谱面怎么写）在 `SYNTAX.md`；程序怎么用（命令行、面板）在 `README.md`。

本文的示例都取自仓库里三个真实插件，可以对照源码读：`plugins/basic-shapes`、`plugins/path-move`、`plugins/easings`，以及编在程序里的 `src/builtin_plugins.cpp`。

## 目录

1. [插件是什么](#1-插件是什么)
2. [契约](#2-契约)
3. [六类扩展点](#3-六类扩展点)
4. [被拒绝的三类](#4-被拒绝的三类)
5. [内核替你做什么](#5-内核替你做什么)
6. [烘焙的规矩](#6-烘焙的规矩)
7. [`.wmb` 数据块](#7-wmb-数据块)
8. [安装与版本](#8-安装与版本)
9. [会被拒绝的情形](#9-会被拒绝的情形)
10. [ABI 变更史](#10-abi-变更史)
11. [四个范例解剖](#11-四个范例解剖)
12. [写完之后的调试](#12-写完之后的调试)

---

## 1. 插件是什么

一个插件是 **一个 DLL**，导出**一个符号**，交回**一张 entry 表**。

```
plugins\my-thing\my_thing.cpp   →   bin\plugins\my-thing.dll
                                     bin\plugins\plugins.txt 加一行
```

四步走完它才真正生效：

| 阶段 | 发生什么 | 失败会怎样 |
| --- | --- | --- |
| **安装** | `plugins.txt` 里的一行被读到，DLL 被 `LoadLibrary`，`wmove_plugin_register` 被调用 | 记一条"问题"，**不致命**：不点名它的谱面照常播 |
| **声明** | 谱面写 `#plugin my-thing(1.0)` | 谱面报"没有安装"或"版本要的是…，装的是…" |
| **激活** | 编译一份谱面前，把该谱面声明的插件标成 active | 只有 active 插件里的名字会被查到 |
| **调用** | 内核遇到不认识的动词/形状/曲线时，去 active 插件里查 | 查不到就报错，绝不猜 |

**"装好了"不等于"打开了"**：`plugins.txt` 里装着、但谱面没写 `#plugin` 的插件，它的名字一律不可见。这是故意的——同一份谱面在不同机器上不能因为"谁多装了一个插件"而表现不同。

**能扩展的六件事**，一句话对照：

| 种类 | 你交什么 | 谱面里长什么样 | 谁把它变成数据 |
| --- | --- | --- | --- |
| `shape` | 一串路径命令（0~1 盒坐标） | `createShape(type: star, …)` | 内核把你的命令写进形状表 |
| `statement` | **谱面文本**（内核已有的动词） | `basicRow(index: 10, …)` | 内核原地替换这句，再照常解析 |
| `track` | 一串数字（时间 + 控制点） | `bezierMove(0, 2000, …)` | 内核按自己的规则解单位、参考、坐标系、组，再采样成行 |
| `function` | 一个纯函数 `double f(u)` | `tangent(group: 1, mod: sine)` | 内核在编译期采样成行 |
| `handler` | 一个回调 `int f(event, clock, out)` | 你声明的动词（见 3.5） | 编译器写成事件行，**播放时**才调用你 |
| `method` | 一个逐帧驱动 `int f(event, clock, out)` | `<compile=你的名字>`（见 3.6） | 编译器把名字记进方法表，事件说"用第几个方法"，**播放时**跨整个跨度每帧问你 |

前四者的共同点：**最终都变成内核认得的普通数据**（路径命令、谱面文本、采样行），所以播放器不需要你，`.wmb` 也不需要你——除非你主动往 `.wmb` 里塞自己的字节（见 [7](#7-wmb-数据块)）。

`handler` 是"某一刻"的通道：它不把动作烘焙成数字，而是把"这一刻要发生什么"写成事件，播放到那一刻再问你。`method` 是"一段时间"的通道：它不改事件是什么，只改事件**怎么走完**——同一个事件，用你的方法就意味着播到跨度里每一帧都要来问你一次。两者的代价一样：插件从"编译完就可以丢掉"变成了"播这份 `.wmb` 就必须在"。

---

## 2. 契约

头文件 `include/wmove_plugin.h`，**纯 C**，不用 `std::`、不用异常、不用 C++ ABI。你用什么编译器、什么语言都行，只要能导出 `extern "C"` 的那个符号。

### 2.1 ABI

```c
#define WMOVE_PLUGIN_ABI 14
```

结构体形状一变就加一。插件报的 `abi` 与程序不等，**装载时就被拒绝**，不会被调用进去。这样旧 DLL 不会用错误的布局去读新字段。

### 2.2 `WmPluginInfo`

```c
typedef struct WmPluginInfo {
    int              abi;          // 必须等于 WMOVE_PLUGIN_ABI
    const wchar_t*   name;         // 与 #plugin 写的名字逐字一致
    const wchar_t*   version;      // "1.2"：一个事实，不是范围，不带 '+'
    const WmEntry*   entries;
    int              entryCount;
    int (*read_chunk)(const wchar_t* name, const void* data, size_t size, WmError* error);
} WmPluginInfo;
```

- `name`：与 `#plugin` 比较、与 `plugins.txt` 声明比较，都**不区分大小写**。名字里不要写种类前缀（不是 `shape.my-thing`，而是 `my-thing`）。
- `version`：点分数字，如 `1.0`、`1.2.3`；`1` 与 `1.0` 等价。写 `1.2+` 或范围没有意义（那是谱面那边的语法，插件只报告自己是什么）。
- `read_chunk`：只有你会往 `.wmb` 里写字节时才需要，见 [7](#7-wmb-数据块)。不发 chunk 就填 `nullptr`。
- 整张表必须**活到进程结束**：`static const` 是标准答案。

### 2.3 `WmEntry`

```c
typedef struct WmEntry {
    const wchar_t* name;
    int            kind;
    void*          user;    // 原样传回给你
    WmExpandFn     expand;  // 除 function / handler / method 外都必须给
    WmExpandFn     render;  // 目前只能是 NULL
    WmCurveFn      curve;   // 仅 function，其它必须 NULL
    WmHandlerFn    handler; // 仅 handler，其它必须 NULL
    const WmEventDecl* events;   // 仅 handler：你答的事件，每项 = flags + 动词
    int            eventCount;
    WmDriveFn      drive;   // 仅 method：事件跨度里每帧调一次，其它必须 NULL
} WmEntry;
```

`WmEventDecl`：

```c
typedef struct WmEventDecl {
    unsigned char      flags;    // 1 = pure，2 = stateful，4 = external
    const wchar_t*     verb;     // 谱面里写的动词（号由编译器发，见 3.5）
    const WmParamDecl* params;   // 参数签名；编译器照它读语句、写 payload
    int                paramCount;
} WmEventDecl;

typedef struct WmParamDecl {
    const wchar_t* name;      // NULL = 不具名，按声明顺序匹配
    unsigned char  type;      // WmParamType
    unsigned char  required;  // 0 = 可以不写，payload 里就没有这一项
} WmParamDecl;

/* 参数类型（WmParamType）：1 number / 2 int / 3 "文本" / 4 时间 / 5 坐标 /
 * 6 on|off / 7 (x, y)。每一个都由编译器读成值再写进 payload，插件不解析文本。*/
```

谱面那边写起来就是一条普通语句，参数按这份声明读：

```
#plugin my-events(1.0)
{
    controlSize(500, 1500, 0.5, 0.5, 0.3, 0.3)
    ping("hi", times: 3)
}
```

**能省的事**：不用写时间——事件落在它所在作用域的起点（这个块最早的一刻，这里是 500 ms）；不用处理引号、`4bt`、`0.5pt`、`off`——编译器按 `type` 读成 `f64` / `i32` / 字符串池偏移，按声明顺序写进 payload（`docs/WMB-EVENTS.md` 第 7 节）；**也不用说它能怎么走完**：`once` / `tween` / `sample` / `eval` 是 `.wmb` 里的列，由编译器照播放器的能力填，和事件编号一样不是插件的事——除非你想自己提供一种走法，那是另一类扩展点（`method`，见 3.6），不是在这份声明里写。**不能省的事**：动词与参数要如实——编译器照这份签名读语句，读不进去就报谱面错误，插件永远不用解析文本。

`kind` 取值：

| 常量 | 值 | 状态 |
| --- | --- | --- |
| `WM_ENTRY_SHAPE` | 1 | 可用 |
| `WM_ENTRY_STYLE` | 2 | 拒收 |
| `WM_ENTRY_TEMPLATE` | 3 | 拒收 |
| `WM_ENTRY_STATEMENT` | 4 | 可用 |
| `WM_ENTRY_RENDER` | 5 | 拒收 |
| `WM_ENTRY_FUNCTION` | 6 | 可用（不需要 `expand`） |
| `WM_ENTRY_TRACK` | 7 | 可用 |
| `WM_ENTRY_HANDLER` | 8 | 可用（不需要 `expand`，但必须声明 `events`） |
| `WM_ENTRY_METHOD` | 9 | 可用（不需要 `expand`，但必须给 `drive`） |

规则由内核在注册时逐条检查，任何一条不符整个插件都不被接受：

- `name` 不能空；同一个插件内 `(kind, name)` 不能重复（比较不区分大小写）。
- `kind == FUNCTION` → `curve` 必须非空；`expand` 可空。
- `kind == HANDLER` → `handler` 必须非空，`events` 至少一项；`expand` 必须为空（参数由编译器原样写进事件，没有可烘焙的文本）。
- `kind == METHOD` → `drive` 必须非空（`PLG3018`）；`expand` / `handler` / `curve` / `events` 必须为空（`PLG3019`）；名字不能是内核自己的四种走法（`PLG3020`）；也不能与已装插件的方法重名（`PLG3021`）。
- 动词不能空（`PLG3011`）。
- 动词撞名字 → `PLG3013`，**同一插件内、和别的已装插件之间都查**。号不查：它是编译器按文件发的。
- **一个语句名只归一层**（`PLG3022` / `PLG3023`）：
  - `HANDLER` 的动词不能叫内核语句名（`movePosition`、`createWindow`、`animateParameter` …）。内核先认走句首那个字，这样的 handler 会被装上去、永远轮不到调用——注册期就拒（`PLG3022`）。
  - `HANDLER` 的动词也不能与任何 `STATEMENT` / `TRACK` 的名字相同，反过来也一样（`PLG3023`），两种注册顺序都查。
  - **内核语句名可以由 `STATEMENT` / `TRACK` 来答**：核心插件 `motion` 就是六条 `WM_ENTRY_TRACK` 答 `movePosition / move / controlSize / size / controlState / state`——内核认动词、插件供数字。别把这条规矩读成"不许碰内核名字"。
- 其它 `kind` → `expand` 必须非空；`curve` / `handler` / `events` 必须为空（`PLG3012`）。
- 未知的 `kind` 值、以及 2 / 3 / 5 三种拒收种类，都直接报错。

### 2.4 `WmRequest`

```c
typedef struct WmRequest {
    const wchar_t* name;        // entry 名，不带种类前缀
    int            kind;        // WmEntryKind
    const WmParam* params;      // 可能为 NULL
    int            paramCount;
    double         stepMs;      // 内核的采样步长（4.0）
    const WmUnits* units;       // 内核的字面量读法，见 2.8；可能为 NULL
} WmRequest;

typedef struct WmParam { const wchar_t* key; const wchar_t* value; } WmParam;
```

- `key` / `value` 都是**谱面原文**（已去首尾空白），没有解析：`"5"`、`"38%"`、`"thin"` 原样给你，怎么解释是你的自由。
- 同一个键写两次，后写的覆盖先写的（`Param()` 取最后一次）。
- `stepMs` **只读**。它是内核的采样精度，你没有字段能改——否则两条曲线会以不同平滑度混进同一条时间轴。你输出连续几何（控制点、时间）时根本不用管它。

### 2.5 `WmSink`

你往这里写结果，内核照单全收——**不重新推导、不平滑、不"顺手修正"你的几何**。

```c
typedef struct WmSink {
    void* user;
    void (*move_to)(void*, double x, double y);
    void (*line_to)(void*, double x, double y);
    void (*quad_to)(void*, double cx, double cy, double x, double y);
    void (*cubic_to)(void*, double c1x, double c1y, double c2x, double c2y, double x, double y);
    void (*close_path)(void*);
    void (*emit_number)(void*, const wchar_t* name, double value);
    void (*emit_chunk)(void*, const wchar_t* name, const void* data, size_t size);
    void (*emit_text)(void*, const wchar_t* statements);
    void (*emit_motion)(void*, int channel, const double* numbers, int count);
} WmSink;
```

| 成员 | 谁用 | 说明 |
| --- | --- | --- |
| `move_to` / `line_to` / `quad_to` / `cubic_to` / `close_path` | shape | 坐标是 0~1 盒空间，`(0,0)` 左上，与 `path:` / `points:` 同一个空间 |
| `emit_number` | 编辑期插件 | 编译期写进采样行（`emit_number(L"x", 320)` 就是一条 `set`）；播放期是 handler 唯一的输出，见 3.6 |
| `emit_text` | statement | 交回谱面文本，一行一条 |
| `emit_motion` | track | 交回一串数字；`channel` 说明这串数字是什么动作，见 2.5.1 |
| `emit_chunk` | 任意 | 往 `.wmb` 里写你自己的字节 |

#### 2.5.1 `WmMotionChannel`

一条 track 语句可能写不止一种动作（`controlState` 就是同时写位置和尺寸），所以通道是参数，不是函数名：

| 通道 | 数字 | 变成什么 |
| --- | --- | --- |
| `WM_MOTION_POSITION` | `t1, t2, x0, y0, x1, y1, …`（至少两对） | 位置轨迹，与 `movePosition` 完全同义 |
| `WM_MOTION_SIZE` | `t1, t2, w0, h0, w1, h1`（正好六个数） | 一次尺寸过渡，与 `controlSize` 完全同义 |

“变成什么”是字面意思：内核按通道把数字交给它自己的数字动词（`movePosition` / `controlSize`），单位、`<reference>`、`<transform>`、窗口和组都在那一步套用。所以插件看不到坐标系，也不需要知道这段动作最后落在 `.wmb` 的哪张表里。

指针可能为 `NULL`（内核没提供该通道）。**用之前判空**，别假设都在。

### 2.6 `WmError`

```c
typedef struct WmError { wchar_t* text; int capacity; const wchar_t* code; } WmError;
```

往 `text` 里写**一行中文**，说明"哪里错了"。规矩：

- 写不下就截断，但**别不写**：返回 0 且一个字都没写，内核只能报"插件失败了，没说原因"，那是把调试成本丢给用户。
- 不要保存这个指针，调用返回后它就失效。
- 拿到的是你的原话，内核会加上行号与"插件 X 说的"再抛给用户，所以**别在消息里重复插件名和行号**，也别写"error:"。
- `code` 可选：填一个**内核码表里已有的**码（`WM3002`、`WM1006`…），这条错误就以那个码抛出；内核查不到这个码就忽略，退回 `WM1013`。用处是"这个动词原本由内核实现，现在搬进了插件，但报错不该跟着搬家"——`motion` 就是这么把 `movePosition` 的单位错误仍报成 `WM3002` 的。用 `p::SetCode(error, L"WM3002")`。

### 2.7 注册函数

```cpp
extern "C" WMOVE_PLUGIN_EXPORT int wmove_plugin_register(const WmPluginInfo** out) {
    if (out == nullptr) {
        return 0;
    }
    *out = &kInfo;
    return 1;
}
```

- 一个 DLL **只导出这一个符号**。名字写死为 `wmove_plugin_register`。
- 返回 1 表示握手成功；返回 0 或 `*out` 为空，内核记"注册函数拒绝握手"。
- 这个函数会在**每次安装扫描时**被调用一次，做轻量检查就好，别在这里读文件、开窗口、起线程。

### 2.8 `WmUnits`：内核的字面量读法

```c
typedef struct WmUnits {
    void* user;
    int (*time)(void* user, const wchar_t* text, double* out, const wchar_t** why);
    int (*coord)(void* user, const wchar_t* text, int xAxis, double* out, const wchar_t** why);
} WmUnits;
```

一个动词要吃谱面写的数字，就得知道 `0.5s`、`4bt`、`120px`、`120pt` 各自是什么意思。这些答案取决于 `Units`、`BPM`、`CoordUnits` 三个头部字段——插件不该知道它们，更不该各抄一份，否则同一个后缀在不同动词里会读出不同的数。所以内核把**读法**递过来，不给**事实**：`time` 把时间字面量读成谱面的时间单位，`coord` 把坐标字面量读成谱面的坐标单位，用的就是内核自己解析语句时那段代码。失败时 `*why` 指向一句可以直接转述的中文（别 free）。

- 只在 `expand` 期间有效，别留指针。`units == NULL` 表示这一步没有这个服务，此时按裸数字处理（`p::ParseNumber`）。
- `p::ParseTime` / `p::ParseCoord` 已经把这两件事包好了：有服务就转交，没有就退回裸数字。
- 这套服务让"插件写轨迹、内核管单位"成立。`motion` 就是这样接管 `movePosition` 的：它只负责把参数读成数字，`<reference>`、`<transform>`、过渡对、时间基准仍然归内核。

---

## 3. 六类扩展点

### 3.1 `shape`：参数化轮廓

把形状算成路径命令。谱面侧是 `createShape(type: 你的名字, 参数…)`，或者对象里 `shape: (type: 你的名字, …)`。

```cpp
int Star(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    int points = 5;
    bool wrote = false;
    if (!p::TryCount(request, L"points", points, wrote, error) && wrote) {
        return 0;                       // 写了但不对 → 报错
    }                                   // 没写 → 用默认值 5，继续
    double inner = 0.38;
    if (!p::TryFraction(request, L"inner", inner, wrote, error) && wrote) {
        return 0;
    }

    std::vector<std::pair<double, double>> ring;
    for (int i = 0; i < points * 2; ++i) {
        const double radius = (i % 2 == 0) ? 0.5 : 0.5 * inner;
        const double turns = -0.25 + static_cast<double>(i) / (points * 2.0);
        ring.push_back(p::OnCircle(0.5, 0.5, radius, radius, turns));
    }
    p::Polygon(sink, ring);             // move_to + line_to… + close_path
    return 1;
}
```

要点：

- **盒坐标**：`(0,0)` 左上、`(1,1)` 右下。对象改尺寸、对 `scale` 做动画时，轮廓跟着伸缩，你不用关心真实像素。
- **可以画多条子路径**：`move_to` 又一次就是新子路径。第一条是外形，后面的按挖洞填充——空心形状就是外圈 + 内圈，方向不用管。
- **参数怎么读**：`Param()` / `Written()` / `TryNumber()` / `TryFraction()` / `TryCount()` 返回"写了没有"，让你区分"没写，用默认"和"写了但错"。
- **参数名会被校验**：编译期内核会用试探值重建轮廓，如果某个参数写错名字而轮廓毫无变化，会报"这个参数好像没被读过"。所以别偷偷忽略不认识的键——要么读它，要么报错。
- **可以动**：`points`（整数）一档一档跳，`inner`（小数）连续插值。整数与小数是内核判断的依据，你的参数类型要稳定。
- **一个生成函数形状只能被一个对象引用**（参数轨道是按形状存的，两个对象会打架）。

### 3.2 `statement`：自己的语句

把一句你不认识的语句，翻译成若干句内核认识的语句。

```cpp
int BasicRow(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    const std::vector<std::wstring> args = p::SplitArgs(p::RawArgs(request));
    // …解析 index / object / y / size / gap / color…
    std::wstring text;
    for (int i = 0; i < 4; ++i) {
        text += L"createShape(index: " + std::to_wstring(baseShape + i) + L", type: …)\n";
        text += L"createObject(index: " + std::to_wstring(baseObject + i) + L", …)\n";
    }
    p::EmitText(sink, text);
    return 1;
}
```

- 进来的是**整串参数原文**：`RawArgs()` 拿到的就是括号里那一坨，怎么切是你的事。用 `SplitArgs()`（按不在括号/引号里的逗号切）与 `SplitNamed()`（切 `key: value`）能省不少事。
- 交回去的是**谱面文本**：一行一条，只用内核已有的动词（`createShape` / `createObject` / `animateParameter` / `movePosition`…）。内核把它原地替换掉这一句，再照常解析——所以错了会指到你生成的那一行，动画、编译、`.wmb` 全都照常在做事，没有人知道中间有过插件。
- **交回空文本 = 错误**，不是"什么都不做"。你要"条件性什么都不做"，就自己报一句为什么。
- 这条通道也能造对象：`basicRow` 一句话造出四个形状 + 四个对象，内核从没听说过 `basicRow`。
- 展开发生在**解析期**，所以你在展开文本里写的单位、参考、组，全都按谱面规则生效。原语句自带的作用域（尖括号）与组标记会跟着搬过去，你不必处理。

### 3.3 `track`：自己的动作

把一条运动直接写进轨道——给"内核的动词写不出来"的形状用（比如穿过两个以上控制点的贝塞尔），也给"内核不再自己解析的动词"用（`movePosition` / `controlSize` / `controlState` 全在 `motion` 里）。

```cpp
int ExpandBezierMove(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    const std::vector<std::wstring> parts = SplitArgs(RawArgs(request));
    if (parts.size() < 6 || parts.size() > 10 || parts.size() % 2 != 0) {
        SetError(error, L"bezierMove 要写成 bezierMove(t1, t2, x0, y0[, x1, y1 …])");
        return 0;
    }
    std::vector<double> numbers;
    for (const std::wstring& part : parts) {
        double value = 0.0;
        if (!ParseNumber(part, value)) { /* 报错 */ return 0; }
        numbers.push_back(value);
    }
    sink->emit_motion(sink->user, WM_MOTION_POSITION, numbers.data(),
                      static_cast<int>(numbers.size()));
    return 1;
}
```

- 通道决定数字怎么读：`WM_MOTION_POSITION` 是 `t1, t2, x0, y0, x1, y1, …`（与 `movePosition` 同序同义，两对点是直线、三对二次、四对三次），`WM_MOTION_SIZE` 是 `t1, t2, w0, h0, w1, h1`（与 `controlSize` 同义，正好六个数）。
- **单位和参考由内核解**：`CoordUnits`、计时器时间基准、`<reference=N>`、`<transform:(A,B)>`、`=[group:N]` 全部照谱面规则作用，你交的是"谱面单位下的数字"，不用自己换算。
- **一个通道一条动作**：一条语句可以写多条（`controlState` 就写两条：一条位置、一条尺寸），每条调一次 `emit_motion`。同一窗口的同类动作时间段不能重叠，重叠了内核报错并指出前一段。
- 位置轨道交的是**窗口中心轨迹**，不是左上角；尺寸轨道交的是宽高对，不是路径。
- 语句自带的作用域会跟着过来：你的动作可以挂在 `<transform:(…)>` 里、可以出现在 `}~>{` 过渡块里，你和内核都不需要为此做任何事——但尺寸通道在过渡块里没有"哪一边"可言，内核会拒绝。
- 现成的例子有两个：`path-move`（最小范例）与 `motion`（核心插件，接管 `movePosition` / `controlSize` / `controlState`）。后者的参数是带单位的字面量，它用 `p::ParseTime` / `p::ParseCoord` 交给内核读，自己不碰 `Units` / `BPM`。

### 3.4 `function`：自己的曲线

一条进度曲线：组进度进，动画进度出。

```cpp
double SineIn(void*, double u) { return 1.0 - std::cos(u * kPi * 0.5); }

const WmEntry kEntries[] = {
    { L"sine-in",      WM_ENTRY_FUNCTION, nullptr, nullptr, nullptr, &SineIn },
    { L"easein",       WM_ENTRY_FUNCTION, nullptr, nullptr, nullptr, &SineIn },
    { L"cubic-out",    WM_ENTRY_FUNCTION, nullptr, nullptr, nullptr, &CubicOut },
    // …56 个名字共用十几个函数
};
```

- `u` 是组进度，恒在 0~1。返回值是"成员应该被查到哪个进度"，**可以跑出 0~1**：`back` 先低于 0，`elastic` 冲过 1，内核不夹紧，因为过冲正是它们的意义。
- **没有 `expand`**：你没有什么要烘焙的，采样时钟与写入行都在内核手里。也因此 `.wmb` 里**不存曲线**，只存采样结果——播放器不需要你，table 档完全无视你。
- **名字可以面向人**：`cubic-out` 这种带连字符的名字没问题。查找时双方都把名字规范成"小写 + 去掉非字母数字"，所以 `cubic-out`、`CubicOut`、`cubicout` 是同一个名字，`cubic_out` 也是。
- 谱面必须 `#plugin 你的插件`，否则 `mod:` 会报"由插件 X 提供，先写 `#plugin X`"（插件装好了不等于打开了）。
- 曲线要**连续、单值、无状态**：别在里面读时间、读窗口、用静态计数器。内核只保证按 0~1 的进度查你，其它一概不保证。

### 3.5 `handler`：播放期的一刻

前面四类都是"编译时把动作变成数据"。`handler` 相反：它保留**一段在播放时执行的代码**，由事件表在某一刻叫醒你。凡是要跟外部世界打交道（另一个窗口、系统状态、机器负载），或者要在播放时才知道该做什么的，才用这条通道。

```cpp
int Ping(void* user, const WmEvent* ev, const WmClock* clock, WmOut* out, WmError* error) {
    // 写着 ping(…) 的那条语句，此刻被播放器取到
    out->emit_number(out->user, L"x", 320.0);   // 事件对准的窗口，中心挪到 320px
    return 1;
}

// 你只声明语义：动词叫什么、参数是什么、seek 时怎么办。号与走法都是编译器的事。
const WmEventDecl kEvents[] = {
    { 2, L"ping", kParams, 2 },    // 2 = stateful：seek 时按顺序重放
    { 1, L"blink", nullptr, 0 },   // 1 = pure：只跟参数有关，可以随时重算
};
const WmEntry kEntries[] = {
    { L"pinger", WM_ENTRY_HANDLER, nullptr, nullptr, nullptr, nullptr, &Ping, kEvents, 2 },
};
```

规则：

- **必须声明 `events`**，每一项两个字段：`flags`、**动词**。谱面里写 `ping(...)` 就是"在这一刻产生一个事件"，动词决定谱面怎么写。
- **号不归你管**。编译器在预处理这份谱面时按事件首次出现的顺序发号（`0x0100`、`0x0101`…），并写进这份 `.wmb` 的 handler 表。所以同一个动词在两份谱面里可以是不同的号——每份文件自己带表，播放层照表找，不数插件、不看装载顺序。你的插件里没有、也不能有"我的号是多少"。
- **动词必须唯一**：一个插件内两项重名、或两个装着的插件都答 `ping` → 注册时 `PLG3013`。号不用你操心，名字要。
- **`flags` 说 seek 怎么办**：`1` = pure（只由参数决定，可以随时重算）、`2` = stateful（按文件顺序重放才能补回状态）、`4` = external（seek 时跳过落地动作）。你说，因为只有你知道自己做的事能不能做两遍。
- **没有 `expand`**。事件不经过你烘焙：编译器照你声明的参数签名读谱面那一行，按签名顺序写成 payload（TLV：`f64` / `i32` / 字符串池偏移 / 点），你 `ev->payload` 拿到的就是这些字节，自己按 tag 读。读不懂就返回 0 并写 `error`。
- **只在播放期跑**。装载 `.wmb` 时内核把 handler 表的每一行解析成函数指针（插件没装 `PLG5001`、动词没有 `PLG5006`、版本更低 `PLG5003`），之后每帧按时间取事件、直接调用——运行期不做字符串查找，也不依赖插件装载顺序。
- **要能重放**。播放器可以 seek 到中间，为了把状态补回来会把之前的事件**按文件顺序再放一遍**；标了 `external` 的会跳过"落地动作"但仍然重建状态。所以：别依赖"我只被调用一次"，别把结果写到文件或全局状态里，也别假设上一次调用一定发生过。
- **随机用 `clock->seed`**：`splitmix64(seed ^ (id * 0x9E3779B97F4A7C15) ^ n)`。别用 `rand()`——那是进程状态，seek 会让动画变样。
- **输出面只有 `emit_number`**：往事件对准的窗口写一个标量，名字是 `x` / `y` / `width` / `height`（像素，中心与尺寸），和一条采样行能写的东西完全同义。写下的值留到本次播放结束，播放器每个（窗口, 属性）只存一个，逐帧叠在谱面之上。写一个窗口没有的名字是当场的 `RUN3006`，不是悄悄丢掉的数；对象暂时还不能被事件对准（谱面里没有对象作用域），所以写对象的参数要等语法先长出来。`emit_chunk` 这一版是 NULL（`.wmb` 打开后只读，播放期产出的字节无处可放），留着位置不改结构体。
- **失败报告在播放层**（`RUN3xxx`），不在解析层：同一份 `.wmb` 在别人机器上照样编得出来，只是播的时候会报"这个插件没答上来"。

**为什么号归编译器**：号要是插件自报，号就成了跨插件共享的命名空间——装了什么会反过来影响一份无关谱面能不能编，两个插件撞号还得等人撞上才发现。交给编译器之后号只是"这份文件内部的索引"，冲突不存在，插件的可安装性只取决于动词名字，而那是作者本来就该管的事。

**`WmEvent` 里有两个号，别混**（ABI 11 起）：

```c
typedef struct WmEvent {
    unsigned int   id;
    unsigned short action;      // 哪个动词：0x0100 以上，就是你声明的那个
    unsigned char  opcode;      // 怎么走完：1 once / 2 tween / 3 sample / 4 eval / 0x10+ 方法
    unsigned char  flags;
    unsigned char  targetKind;
    unsigned int   targetIndex;
    double         timeMs;
    const void*    payload;
    unsigned int   payloadLen;
    double         endMs;       // 跨度到此为止（ABI 14）；once 事件等于 timeMs
} WmEvent;
```

`action` 回答"这是你哪个动词"，`opcode` 回答"这一刻是落地一次、跨一段时间缓动、读采样行、还是现算"。
ABI 10 之前两者挤在一个 `opcode` 字段里，于是"插件事件能不能缓动"这种问题在字段层面根本问不出来。
现在 `opcode != 1` 时你要准备好在 `[timeMs, endMs)` 上被多次调用；`endMs` 由谱面的块给出（块内最后一条语句停在哪，跨度就在哪结束），不需要你去 payload 里翻时长。

今天能给插件动词的走法是 `once` 与 `tween`：前者调一次，后者在整段里每帧调一次，`clock->nowMs` 与 `clock->durationMs` 就是全部你要知道的。`<compile=sample>` 对插件动词没有意义（那是内核查行），`<compile=eval>` 与 `tween` 等价因此也只收 `tween`，两者都是 `WM6011`。默认（`auto`）是 `once`——不会因为 `tween` 上线就把既有谱面里的插件事件默默变成跨度。

**它是能力和代价一起长的一级台阶**：前四类插件编完就可以从机器上删掉，`handler` 不行——`.wmb` 声明了它、事件表指向它，缺了就不播。

### 3.6 `method`：事件怎么走完

`handler` 说的是"这一刻要发生什么"，`method` 说的是"**这件事怎么进行下去**"。同一个事件，让内核按采样行播是一种样子，让它每帧来问你一次是另一种样子——后者就写在谱面的 `<compile=…>` 里。

```cpp
int Wobble(void* user, const WmEvent* ev, const WmClock* clock, WmOut* out, WmError* error) {
    const double u = (clock->nowMs - ev->timeMs) / (ev->endMs - ev->timeMs);  // 跨度里的进度
    out->emit_number(out->user, L"x", 640.0 + 60.0 * std::sin(u * 6.283185307)); 
    return 1;   // 0 会让播放器报 RUN3007
}
const WmEntry kEntries[] = {
    { L"wobble", WM_ENTRY_METHOD, nullptr, nullptr, nullptr, nullptr, nullptr, nullptr, 0, &Wobble },
};
```

谱面里：

```
#plugin my-methods(1.0)
<window=(0), compile=wobble>{
    movePosition(0, 800, 0, 0, 100, 100)
    spin()
}
```

规则：

- **名字由你起，号不由你起**。谱面写 `<compile=wobble>`，编译器认出这是 `my-methods` 的方法，给它一个 `0x10` 以上的号，写进这份 `.wmb` 的方法表（`号 → 插件 + 方法名 + 版本`）。装载时照表装订成函数指针，运行期不查字符串、不看装载顺序。
- **`once` / `tween` / `sample` / `eval` 四个名字是内核的**，插件不能叫这个（`PLG3020`）；它们分别占用号 1–4，插件从 `0x10` 起。
- **方法的参数就是事件本身**。你不声明参数、不读谱面文本——`WmEvent` 里的 `payload` 是那个事件自己的参数，由它的 handler 声明决定。
- **跨度真的会到**。事件的 `endMs` 是它所在块的末尾（块内最晚停下的那一刻）；播放器只在你被放进的 `[timeMs, endMs)` 里每帧调你一次，走到 `endMs` 就把你移出去，`Advance` 到更早的时刻也不会再算进来。
- **`clock->nowMs` 是唯一的时间来源**。帧率是机器的，seek 可能直接落进跨度中段，所以不能用"这次减上次"算进度，只能拿绝对时刻和 `timeMs` / `endMs` 比。
- **只作用于事件**。方法会被块继承到块内每一条语句，但只有事件（handler 动词）能被方法接手；普通语句照常烘成采样行。写在语句头上的 `<compile=…>` 若指的还是方法，谱面直接报 `WM1007`——那是作者在要求一件不存在的事。
- **返回 0 = 出事**。写 `WmError`，播放层报 `RUN3007`。不要静默吞掉。
- **写窗口的那一套和 handler 完全一样**（`emit_number`，`x` / `y` / `width` / `height`），离开跨度时你写的值留到本次播放结束。

**为什么方法要单独一类**：把它塞进 handler 会让"这个动词叫什么"和"这件事怎么进行"混成一个声明；而分成两类之后，一个写交互的插件可以只管事件（`handler`），另一个只提供走法（`method`），谱面用 `<compile=…>` 把两者接起来。

---

## 4. 被拒绝的三类

`style` / `template` / `render` 在枚举里占着号，但这一版**注册时就拒绝**，理由是"收了却永远不调用"比"说不"更糟。

| 种类 | 内核的原话 | 意思 |
| --- | --- | --- |
| `style` | 内核没有特效层，style 声明了也不会被调用 | 没有派发点，等特效层真做出来再开 |
| `template` | 模板是编译层的东西（按模板复制出一个新对象），由内核自己展开，插件不能加 | 模板是编译期复制，不是运行期引用，属于内核 |
| `render` | 程序模式的分层绘制还没有接插件，render 声明了也不会被调用 | 目前只有 `expand` 一条路，`render` 不能替代烘焙 |

一个插件里只要有一条 entry 落在这些种类上，**整个插件都不被接受**，错误信息会点名是哪一条 entry。

---

## 5. 内核替你做什么

这是"插件借公共设施成事"的具体清单。你**能用**这些，但**不能改**它们：

| 设施 | 你怎么碰到它 | 你不能做什么 |
| --- | --- | --- |
| 坐标系 | 在语句作用域里（`<reference=N>`、`<transform:(A,B)>`），你收到的仍是数字 | 自己解析参考窗口、自己换算屏幕像素 |
| 计时器 | 语句挂在 `<clock=N>` 里，你收到的时间是那个计时器的本地时间 | 自己算 bpm、自己折算成主时间轴 |
| 窗口作用域 | 语句的 `<window=(…)>` | 自己决定打到哪个窗口 |
| 操作组 | `=[group:N]` 与 `tangent` 在外面套着 | 自己实现缓动 |
| 采样精度 | `request->stepMs` 只读 | 改步长、自己写时间表 |
| 单位 | `request->units` 把内核的读法交给你（`p::ParseTime` / `p::ParseCoord`） | 自己还原一遍 `Units` / `BPM` / `CoordUnits` 的规则 |

一句话：**你只负责"这条轨迹/这个形状/这条曲线长什么样"，其余全部属于内核**。轨迹动词的展开已经挪到头部字段生效之后，所以单位可读；但它仍然发生在段落构建之前，因此插件看不到组区间，也看不到缓动曲线。

---

## 6. 烘焙的规矩

内核与插件之间只有一条硬约定：**你交出来的东西必须是完备的**。

1. **必须 `expand`**（除 `function`）。插件不能把"怎么画"留到播放期，因为播放期没有你。
2. **不许静默降级**。算不出来就返回 0 并写清原因；不要"少画一点"、"大概画一下"、"忽略这个参数"。用户看到的是"某一句报错了"，而不是"某个形状莫名其妙缺了一块"。
3. **不许让异常穿过边界**。`expand` 是 C 函数指针，抛出去会穿过内核栈。用 `try` / `catch` 兜住，转成 `SetError` + 返回 0。
4. **返回值的含义**：1 = 成功，0 = 失败。失败但没写错误信息，内核会报"插件失败了，没说原因"——那算插件 bug。
5. **不要缓存内核指针**。`request` / `sink` / `error` 只在这次调用里有效。
6. **不要有全局可变状态**。同一个插件可能在编译多份谱面时被反复调用；状态会让结果依赖顺序。

错误文本的风格（照抄现成的就好）：

```
bezierMove 要写成 bezierMove(t1, t2, x0, y0[, x1, y1 …])，时间两个、坐标 2 到 4 对
“points” 要写 1 到 512 之间的整数
arrow 的 shaft 和 head 都要大于 0，head 还要小于 1
```

说清"哪个名字、什么要求、现在写的是什么"。别写"参数错误"。

---

## 7. `.wmb` 数据块

不想只交几何、还想在编译文件里留点自己的东西？可以，但要**成对**。

```cpp
// 写：编译期
if (sink->emit_chunk != nullptr) {
    const double payload[2] = { spikes, inner };
    sink->emit_chunk(sink->user, L"pentagram", payload, sizeof(payload));
}

// 读：装载 .wmb 时，逐块交回给你
int ReadPentagram(const wchar_t* name, const void* data, size_t size, WmError* error) {
    if (name == nullptr || std::wcscmp(name, L"pentagram") != 0) { /* 报错 */ return 0; }
    if (data == nullptr || size != sizeof(double) * 2) {
        Fail(error, L"pentagram 的数据长度不对，可能是别的版本写下的");
        return 0;
    }
    return 1;
}
```

规则：

- `emit_chunk(name, data, size)` 的数据**按字节原样**存进 `.wmb`，内核不解释；`data` 会被复制，所有权仍在你。
- 块归属于**发出它的插件**：文件里记着"这份数据属于 my-thing"，装载时只交回给 my-thing 的 `read_chunk`。
- `read_chunk` 返回 0 → **整份文件拒绝播放**，并显示你的原话。这是故意的：一份你担保不了的文件不该带着空洞播出去。
- `read_chunk` 是 `WmPluginInfo` 上的，不是 entry 上的：一个插件只有一个读函数，靠 `name` 区分自己的多种块。
- 不发 chunk 就 `nullptr`，这是最常见的状态。`star-pack` 是唯一发块的例子，它连"数据越界"都要在装载时验一遍。
- 块里**别放指针、别放结构体内存布局**（编译器不同、版本不同都会变）。放定长数字、UTF-8 文本、明确写好的字节序。

`.wmb` 里同时记着**插件清单**：文件需要哪些插件、要什么版本。缺了或版本不够，装载就报"这份 .wmb 用了插件 X，但程序里没有安装"，不会带着缺口播。

---

## 8. 安装与版本

### 8.1 放哪、怎么登记

```
bin\
  WindowsMove.exe
  plugins\
    plugins.txt
    basic-shapes.dll
    path-move.dll
    easings.dll
```

`plugins.txt` 一行一个：

```
// 井号不行，注释用双斜杠
basic-shapes = basic-shapes.dll
path-move    = path-move.dll
easings      = easings.dll
```

- 左边是**声明名**，右边是文件名（可加引号）。
- 声明名与 DLL 自称的 `WmPluginInfo::name` 必须一致，不一致报"安装单写的是 A，但文件自称 B，没有注册（可能拿错了文件）"。
- 只写文件名也可以，此时不校验名字。
- **搜索路径只有 exe 同目录的 `plugins\`**，不读系统目录、不读 PATH。

### 8.2 版本

- 插件报的 `version` 是一个事实：`1.0`、`1.2.3`。
- 谱面写的 `#plugin name(1.2+)` 是要求：不低于 1.2。补零比较，`1.2` 与 `1.2.0` 等价。
- 版本不够时的原话：`插件 "x"(1.2+) 要的是 1.2+，装的是 1.0`。

### 8.3 加载失败不致命

任何一步失败（文件不在、`LoadLibrary` 失败、注册函数拒绝、ABI 不符、名字对不上、entry 不合规）都只**记一条问题**：

- 没点名这个插件的谱面，照常编译、照常播；
- 点名了的谱面，在它自己那一行报错，说清是"没安装""版本不符"还是"安装单里没有这个文件"。

问题清单在 `WindowsMove.exe --plugins` 里能看到：装了什么、每个插件自称什么版本、提供了哪些扩展点、哪些没装上以及为什么。

### 8.4 核心插件

有一类插件**不必写 `#plugin`**，永久开着：它们承担的是"语言本身该有、但内核不再自己留着"的动词。目前只有一个：

| 插件 | 提供 | 说明 |
| --- | --- | --- |
| `motion` | `track.movePosition`、`track.move`、`track.controlSize`、`track.size`、`track.controlState`、`track.state` | 把 `movePosition(0, 2s, 10px, 20px, …)`、`controlSize(…, 400, 300, 800, 600)`、`controlState(…, position: (…), size: (…))` 的参数读成数字；时间基准、`<reference>`、`<transform>`、过渡对仍归内核 |

- 核心插件只能是**编进程序的**（`AddCoreBuiltin`），不能是 DLL：语言里的动词不能依赖别人有没有拷那个文件。
- 谱面写 `#plugin motion(1.0)` 不会报错（重复激活被忽略），但真没必要。
- 因为它是插件，所以它的原生动词和别人的动词走同一条路：`emit_motion` → 数字 → 内核写轨道。把 `motion` 换成 DLL 只需要改一行注册调用。
- `controlState` 是两条通道一起写（位置一条、尺寸一条）；内核那边不再有这个动词，只有 `movePosition` 和 `controlSize` 两个"只收数字"的分支。

---

## 9. 会被拒绝的情形

谱面侧的那几条已经有编号了：这一节列的是**话术**，编号、级别与判据见
[`ERRORS.md`](ERRORS.md) 的 `PRE3xxx` 段。

注册阶段（整个插件不被接受）：

| 情形 | 原话（节选） |
| --- | --- |
| ABI 不符 | 插件 ABI 版本不对（插件是 9，程序是 10） |
| 没名字 | 插件没有名字 |
| 没有 entry | 插件 "x" 没有提供任何扩展点 |
| 重名插件 | 插件 "x" 重复注册 |
| 版本看不懂 | 插件 "x" 的版本 "1.x" 看不懂 |
| entry 没名字 | 插件 "x" 有一个扩展点没写名字 |
| function 没曲线 | 插件 "x" 的 "sine" 声称是 function，却没有给出曲线函数 |
| 非 function 没 expand | 插件 "x" 的 "star" 没有提供 expand（编译期烘焙），插件必须自己完成这件事 |
| 非 function 给了曲线 | 插件 "x" 的 "star" 不是 function，却给了曲线函数 |
| 种类编号不认识 | 插件 "x" 的 "y" 类型编号 10 不认识 |
| entry 重复 | 插件 "x" 重复提供 shape.star |
| method 没驱动器 | `PLG3018`：插件 "x" 的 "wobble" 声称是 method，却没有给出驱动器 |
| method 带了别的东西 | `PLG3019`：`expand` / `handler` / `curve` / `events` 一样都不能给 |
| method 抢了内核的名字 | `PLG3020`：`once` / `tween` / `sample` / `eval` 归内核，换名字 |
| 两个插件同名方法 | `PLG3021`：`<compile=…>` 只能写一个名字，名字必须唯一 |
| handler 占了内核语句名 | `PLG3022`：语句名归内核，handler 装上去也永远轮不到调用，换动词或改用 track |
| 拒收种类 | 插件 "x" 提供了 style.glow，可是 内核没有特效层…：这一版不收这个扩展点 |

使用阶段（谱面报错，你写的话术会被转述）：

| 情形 | 结果 |
| --- | --- |
| 谱面没 `#plugin` | 名字不可见：`不认识的缓动 "sine"：内核只有 linear，其它曲线要靠插件提供` |
| 装了但没声明 | `缓动 "sine" 由插件 "easings" 提供，这份谱面没有写 #plugin easings（插件装好了不等于打开了）` |
| 没装 | `错误 PRE3006`：`“easings”(1.0)”: 没有安装（程序里找不到这个名字）` |
| 版本不够 | `错误 PRE3007`：`“easings”(2.0+)”: 要的是 2.0+，装的是 1.1` |
| `expand` 失败 | 谱面报你给的那句话，带行号 |
| `expand` 失败但没写原因 | `插件 "x" 失败了，没说原因`（这算你的 bug） |
| `read_chunk` 返回 0 | 装载时报你的原话，并拒绝打开这份 `.wmb` |

---

## 10. ABI 变更史

| ABI | 加了什么 | 影响 |
| --- | --- | --- |
| 1 | 初版：`WmPluginInfo` / `WmEntry` / `WmRequest` / `WmSink` / `WmError`，只有 shape 通道（`emit_number` 当时就预留着） | — |
| 2 | `emit_chunk` + `read_chunk`（`.wmb` 数据块，`.wmb` v14） | 插件能扩格式，代价是必须自带读者 |
| 3 | `emit_text`（statement 通道）；`WM_ENTRY_FUNCTION` 占号但仍拒收 | 插件能加语句、造对象 |
| 4 | `WmRequest::stepMs`、`WM_ENTRY_TRACK`、`emit_move`（track 通道） | 插件交数字，内核写轨迹行 |
| 5 | `WmCurveFn` 与 `WmEntry::curve`，function 通道真正开通 | 缓动可以离开内核；`WmEntry` 从 5 个字段变 6 个 |
| 6 | `WmRequest::units`（`WmUnits` 字面量读法）、`WmError::code` | 插件动词可以吃带单位的谱面数字，并把失败报回内核已有的码；`motion` 借此接管 `movePosition`。事件表的 handler 通道也用这个版本号（见 [`WMB-EVENTS.md`](WMB-EVENTS.md)） |
| 7 | `emit_move` → `emit_motion(user, channel, numbers, count)`，新增 `WM_MOTION_POSITION` / `WM_MOTION_SIZE` | 一条 track 语句可以写不止一种动作（`motion` 借此接管 `controlSize` / `controlState`）；尺寸与位置共用一条通道，靠通道号区分 |
| 8 | `WM_ENTRY_HANDLER` 开通：`WmEntry` 加 `handler` / `verbs` / `verbCount`，新增 `WmEvent` / `WmClock` / `WmOut` / `WmHandlerFn` | 插件第一次能在**播放期**被调用；`.wmb` 的 handler 表真正可装订（`PLG5006` / `PLG5007`），旧 DLL 因结构体变长而必须重编 |
| 9 | `verbs` 换成 `events` / `eventCount`（`WmEventDecl`，带 flags），号一度写进声明 | 同一上午回退：号给插件等于把号变成全局命名空间，装什么会影响一份无关谱面 | 
| 10 | `WmEventDecl` 去掉 `opcode`，只剩 `flags` + `verb` | 号回到编译器：预处理时按首次出现顺序发 `0x0100` 起，写进该文件的 handler 表，播放层照表找；插件的可安装性只取决于动词名。按 9 编的插件要重编 |
| 11 | `WmEvent` 的 `opcode` 拆成 `action` + `opcode`（新增一个 `unsigned char`，结构体变宽） | "事件是什么"与"事件怎么走完"从此分开：`action` 是你的动词号，`opcode` 说 once / tween / sample / eval。`.wmb` 同步升到 v16，旧 v15 文件读进来时自动翻译。按 10 编的插件要重编 |
| 12 | `WmEventDecl` 加 `params` / `paramCount` / `opcodes` | 不可归约的动词要自带完整方案：编译器照签名读参数、写 payload，`opcodes` 说你能怎么走完。半份声明在注册期就被拒（`PLG3014`–`PLG3017`）。`.wmb` 不动，仍是 v17；按 11 编的插件要重编 |
| 13 | `WmEventDecl` 去掉 `opcodes` | 和 10 里那个号同一个理由：`once` / `tween` / `sample` / `eval` 是文件里的一列，由编译器照播放器能驱动什么来填。原来那一位其实从不单独决定什么——编译器总要和自己的掩码取交集——所以是拿插件问了一件文件的事。`PLG3015` 随之停发。`.wmb` 不动；按 12 编的插件要重编 |
| 14 | `WM_ENTRY_METHOD` 开通：`WmEntry` 加 `drive`（`WmDriveFn`），`WmEvent` 加 `endMs` | 插件第一次能**提供"怎么走完"**，而不只是"这一刻做什么"：`<compile=名字>` 选它，`.wmb` v18 给每个事件记跨度 `[timeMs, endMs)`，播放层在跨度里逐帧调 `drive`。`endMs` 放在结构体末尾，所以按 13 编的 `WmEvent` 聚合初始化仍能编译，但装载时会被 ABI 拒绝——重编即可 |

跨版本不兼容是**故意的**：ABI 不同就装载失败，不会拿着错位的结构体去调用。重新编译一次即可。

---

## 11. 四个范例解剖

### 11.1 `basic-shapes`：形状 + 语句

`plugins/basic-shapes/basic_shapes.cpp`，约 270 行，四个形状 + 一条语句。

- 形状部分就是 [3.1](#31-shape参数化轮廓) 的 `Star`：读 `points` / `inner` / `start`，算一圈点，`Polygon()` 交出去。
- 语句部分 `BasicRow` 是这条通道的范本：自己解析 `key: value`，校验范围，然后用 `swprintf` 拼出 `createShape` + `createObject` 文本，`EmitText()` 交回。
- 值得抄的两个细节：`TryFraction()` 失败时用 `wrote` 区分"没写"与"写错"；所有错误都用中文说清是哪个参数、要求什么。

### 11.2 `path-move`：最小 track

`plugins/path-move/path_move.cpp`，80 行，只干一件事：把 `bezierMove(t1, t2, 点…)` 变成一条轨迹。

- 它**不解析单位**，也不看坐标系：只把参数切成数字，交 `emit_motion(... WM_MOTION_POSITION ...)`。这正是 `track` 的定位——形态归你，语义归内核。
- 它连贝塞尔都不算：交给内核的只是控制点，采样是内核的事。
- 校验只有三条：参数个数、每个都是数字、结束时间大于开始时间。

### 11.3 `easings`：表驱动的 function

`plugins/easings/easings.cpp`，约 340 行，56 个名字共用十几个函数。

- 曲线从内核**逐字搬来**（包括那个非标准的 `EaseInOut`：前半段跑两倍速），所以迁移前后同一份谱面的采样点完全一致。
- 用宏列表减少重复：

```cpp
#define EASE(name, fn) { name, WM_ENTRY_FUNCTION, nullptr, nullptr, nullptr, &fn }
const WmEntry kEntries[] = {
    EASE(L"ease",        TransformInOut),   // 别名，同一函数
    EASE(L"sine",        SineInOut),
    EASE(L"sine-in",     SineIn),
    EASE(L"cubic-out",   CubicOut),
    // …
};
#undef EASE
```

- `kInfo.read_chunk = nullptr`：这类插件没有自己的字节。

### 11.4 `star-pack`：chunk 的成对义务

`src/builtin_plugins.cpp` 里的 `pentagram`，是唯一往 `.wmb` 写字节的例子。

- 烘焙时 `emit_chunk(L"pentagram", payload, sizeof(payload))`，把 `spikes` / `inner` 两个 `double` 存进去。
- 装载时 `ReadPentagram` 校验名字、长度、取值范围，任何一条不对就拒绝打开这份文件。
- 它证明了一件事：内置插件与外部插件写的是同一份契约——`star-pack` 用的是 `AddBuiltin()`，换成 `LoadLibrary` 就是外部插件。

---

## 12. 写完之后的调试

1. **`--plugins`**：确认装上了、名字对、版本对、entry 都在。装不上时的原因也在这里。
2. **`--check 谱面.wmc`**：只看解析，不播放。插件报的错会带行号出现在这里；形状算出来的点、轨迹的采样也能在摘要里看到。
3. **`--diff 谱面.wmc`**：program 与 table 两档逐 4 ms 对撞。你写的东西如果只在 program 档对、table 档偏，说明它没有真正烘焙进数据——那是你的 `expand` 有问题。
4. **`--compile`**：生成 `.wmb`。**关掉插件目录再播一次**，能播就说明你的东西真的烘进去了（这是 `function` 通道天生满足的一条，也是它为什么不需要写 `.wmb`）。
5. **自测里注册夹具**：`src/selftest.cpp` 的 `RegisterTestCurves()` 在进程内注册了一个 `selftest-curves` 插件，让自测不依赖 `bin\plugins` 里有没有 DLL。你要给自己的插件写单测，照这个套路做最稳。