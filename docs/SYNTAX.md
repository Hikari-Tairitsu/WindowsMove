# WindowsMove 语法参考

本文是**语法参考**：每条语句长什么样、做什么、有什么约束。

它不讲怎么写好看，也不讲命令怎么用；那些在 `README.md`。插件怎么写、怎么装、怎么调，在 `PLUGINS.md`。

一条口径贯穿全文：**本文只描述内核认的语法**。由插件提供的名字（生成函数形状 `star` / `ngon` / `arrow` / `cross`、缓动曲线 `sine` / `cubic` / `back` …、插件自己的语句与轨迹）在文中只标出"来自插件"，参数含义由插件自己负责——写了 `#plugin` 之后它们才存在。

## 目录

1. [文件与语句](#1-文件与语句)
2. [头部指令](#2-头部指令)
3. [数字与单位](#3-数字与单位)
4. [尖括号作用域](#4-尖括号作用域)
5. [计时器](#5-计时器)
6. [窗口](#6-窗口)
7. [坐标](#7-坐标)
8. [位置与尺寸](#8-位置与尺寸)
9. [参数动画](#9-参数动画)
10. [操作组与切线](#10-操作组与切线)
11. [对象](#11-对象)
12. [颜色与形状](#12-颜色与形状)
13. [编译产物](#13-编译产物)
14. [报错速查](#14-报错速查)
15. [完整示例](#15-完整示例)

---

## 1. 文件与语句

谱面是纯文本，扩展名 `.wmc`（`.txt` 仍可读）。一行一条语句，从上到下按出现顺序解析；语句可以用换行、逗号继续写下去。

**词法**

| 元素 | 规则 |
| --- | --- |
| 注释 | `//` 到行尾；`/* … */` 可跨行。字符串里的不算 |
| `#` | 不是注释，是**指令标记**：`#plugin` / `#module` / `#include` / `#define` / `#using`，必须排在所有头部与语句之前 |
| 大小写 | 动词、键名、枚举值都不敏感；字符串（标题、路径、文字）敏感 |
| 空白 | 键值对内外随意；`key: value` 与 `key=value` 等价 |
| 编码 | UTF-8，带 BOM 也能读 |
| 空行 | 忽略 |

**一条语句的骨架**

```
[<作用域>]  动词(参数)  [=[group:N, t1, t2]]  [=[operation:N]]
```

三个部件都可以省：没有尖括号就是默认作用域（计时器 0、窗口 0），没有方括号就是普通动画段。

`group` 和 `operation` **都是方括号参数**，写在行尾的 `=[…]` 里，也可以并排写在一个方括号里：`=[group:2, operation:3]`。

**块**

```
<clock=1, window=(0, 1)> =[group:2, 0, 1000] {
    movePosition(0, 1000, 0.2, 0.5, 0.5, 0.5)
    controlSize(0, 1000, 0.2, 0.2, 0.3, 0.3)
}
```

块把尖括号的作用域套在一组语句上；块可以嵌套。组标记写在块开头那一行（或收尾 `}` 之后），表示整块加入该组；`operation` 不走这条继承路线，它只作用在自己所在的那一条语句上（见 [10.4](#104-步骤-operationn)）。

**头部指令**（`Key: Value`）只能写在顶层——写进块里会报错。

### 1.1 指令

`#` 开头的行不是注释，是指令。认这五个，其余一律报错：

| 指令 | 作用 |
| --- | --- |
| `#plugin 名字(版本), 名字2` | 声明这份谱面用到哪些插件（见 [1.2](#12-插件声明)） |
| `#module 名字` | 声明这个文件属于哪个模块（见 [1.3](#13-模块)） |
| `#include "文件"` / `#include <名字>` | 引入另一个文件 |
| `#define 名字=生成函数(参数)` | 在模块里声明一个可复用的对象 |
| `#using …` | 去掉模块前缀：`using namespace core;` / `using core::purple;` / `using core as c;` |

### 1.2 插件声明

`#plugin` 的版本只有一种写法：`名字`（任意版本）、`名字(1.2)`（正好 1.2）、`名字(1.2+)`（不低于 1.2）。一个括号里只放一种语法，`>=1.0`、`1.2-beta`、`1..2` 都是错误。声明是许可也是要求：播放器据此校验 `.wmb` 需要的插件清单。

`#plugin` 必须写在所有头部与语句之前；写在中间报"要写在文件最前面"。

### 1.3 模块

谱面可以拆成多个文件，靠模块共享对象。

```
#module core                      // 这个文件属于模块 core
#include "util.wmc"               // 先找当前文件所在目录，再找库路径
#include <core>                   // 只找库路径；省略扩展名时自动补 .wmc
#define purple=createColor(type: pure, rgb: "#A78BFA", transparent: 0)
```

- **库路径**：`exe 同目录\lib\`、**入口谱面**同目录 `lib\`、环境变量 `WINDOWS_MOVE_PATH`（分号分隔）。
- **`#define` 不是宏**。它声明**一个对象**：`名字` 成为模块成员，生成函数说明它是什么（`createColor` / `createShape` / `createObject` / `createWindow` / `colorTemplate` …），参数原样保留。模块里**不写 `index`**，编号由引用方的谱面分配。
- **首次引用才物化**：谱面里第一次写 `core::purple` 时，内核才照那份 `createColor` 参数建出颜色，并分配本谱的编号。所以模块里的对象与谱面自己的 `color[0]`、`shape[2]` 编号互不干扰，同一份库里两个对象也不会抢号。
- **三种引用**：全名 `core::purple`；`using namespace core;` 之后裸名 `purple`；`using core as c;` 之后 `c::purple`。只想放开一个名字就写 `using core::purple;`。
- **`#plugin` 会合并**：入口谱面与它引入的所有文件里的声明取并集，就是这份谱面需要的插件清单。所以 `lib\core.wmc` 自己用了 `star`，就在库里写 `#plugin basic-shapes(1.0+)`，引用它的谱面不必再写。
- 同一个文件被引入两次只展开第一次；循环引入会被挡下来，报在引入链上。

---

## 2. 头部指令

| 指令 | 取值 | 默认 | 含义 |
| --- | --- | --- | --- |
| `Target:` | 窗口标题（部分匹配）或进程名 | 无 | 要控制的窗口；不写就在面板上选 |
| `Units:` | `ms` / `beat` | `ms` | 时间数字的默认单位 |
| `CoordUnits:` | `px` / `percent` | `px` | 坐标与宽高的默认单位 |
| `BPM:` | 正数 | 无 | `beat` 谱面的基准，一拍 = `60000/BPM` 毫秒 |
| `AudioOffset:` | 毫秒 | `0` | 整体时间偏移，正数=推迟 |
| `Loop:` | `0`/`1`（也接受 `on`/`off`、`true`/`false`） | `0` | 播完是否重来 |
| `Duration:` | 时间（跟随 `Units`，也可写 `8s` / `4000ms` / `16bt`） | 最后一条语句的终点 | 总时长 |

`Units` 与 `CoordUnits` 相互独立：时间按拍不代表坐标用比例。

比例坐标指**虚拟桌面**的百分比：`x=0.5, y=0.5` 是屏幕正中，`w=0.25` 是四分之一屏宽。

---

## 3. 数字与单位

全局单位只是默认值；任何时间或坐标数字后面都能跟一个后缀，只覆盖这一个值。

| 后缀 | 含义 | 换算 |
| --- | --- | --- |
| `ms` / `s` / `m` | 毫秒 / 秒 / 分 | `1s = 1000ms`，`1m = 60000ms` |
| `bt` | 拍 | `60000/BPM` 毫秒 |
| `px` | 像素 | 原值 |
| `pt` | 比例 | `0.5pt` = 50%；也接受 `pct` / `percent` / `%` |

写法是数字紧贴后缀，大小写不敏感：`500ms`、`2s`、`1.5m`、`4bt`、`100px`、`0.5pt`。

**单位由数字所在的位置决定**，写错位置直接报错：

| 槽位 | 允许的后缀 |
| --- | --- |
| 时间槽（`Duration` / `AudioOffset` / `createClock` 的 `start`、`duration` / 动作的 `t1`、`t2` / `showObject` 时间 / 组区间） | `ms` `s` `m` `bt` |
| 坐标槽（`x` `y` `width` `height`、`position` / `size`、动作坐标、`animateParameter` 的几何值） | `px` `pt` |
| 无量纲参数（`overlay` `offset` `layer` `bpm` `index` `degree` `scale`） | 不接受任何后缀 |

几条细则：

- `AudioOffset:` 即使用 `Units:beat`，不带单位也按毫秒算。
- 比例 `pt` 始终相对虚拟桌面；只有对象 `space: view` 的 `pt` 相对显示窗口客户区。
- `space: view` 的对象允许四个几何字段各用各的单位（`position: (x: 32px, y: 0.1pt)`），但它的动画必须沿用该字段已有的单位，`px` 与 `pt` 不能互插。
- 组区间里的 `bt` 在读完 `BPM` 后换算，所以可以写在谱面前部。
- `bt` 而谱面没有 `BPM` → 报错。

---

## 4. 尖括号作用域

尖括号写在**行首**：单独一行时管下一条语句，紧跟 `{` 时管整块。

```
<clock=1, window=(1, 2)>
movePosition(0, 2000, 0.1, 0.1, 0.5, 0.5)

<window=(2)>{                          // 只写 window 也行，计时器默认 0
    movePosition(0, 1000, 0.2, 0.2, 0.6, 0.6)
    controlSize(0, 1000, 0.2, 0.2, 0.3, 0.3)
}
```

可用的键（逗号分隔，`=` 与 `:` 等价）：

| 键 | 作用 | 详见 |
| --- | --- | --- |
| `clock=N` | 挂到第 N 号计时器，块内时间是它的本地时间 | [5](#5-计时器) |
| `window=(A, B, …)` | 动作打向哪些窗口 | [6](#6-窗口) |
| `reference=N` / `ref=N` / `screen` / `-1` | 坐标相对哪个窗口的锚点 | [7](#7-坐标) |
| `transform=(A, B)` | 轨迹所在的坐标系，A→B 时原点滑动，配合 `}~>{` 就是过渡 | [7](#7-坐标) |
| `overlay=` / `offset=` | 过渡的交叠宽度与位置 | [7](#7-坐标) |
| `compile=` | 这条语句（或这块）用哪种方式编进 `.wmb` | 见下 |

`group` / `operation` **不是**尖括号参数，写在行尾的 `=[…]` 里（见 [10](#10-操作组与切线)）。

### 4.1 `compile=`：编成什么

`.wmb` 里存的是**事件表**：每个事件说"这一刻这件事发生了"，怎么执行由 `opcode` 决定。同一条动画可以有好几种表达方式，`compile=` 就是你选的那一种。它收的是**名字**，不是枚举：

| 名字 | opcode | 含义 | 状态 |
| --- | --- | --- | --- |
| `auto`（默认） | — | 交给编译器：选**已实现的、优先级最高**的那种；事件（handler 动词）固定取 `once` | 动画语句是 `sample`，事件是 `once` |
| `sample` | `3` | 烘成采样行，播放器读表 | 已实现（只对动画语句；插件动词写它是 `WM6011`） |
| `tween` | `2` | 动画语句：只写起止值和曲线，播放时现场插值；事件：跨整段每帧叫一次 handler | 动画语句未实现（要等运行期求值器）；事件已实现 |
| `eval` / `live` | `4` | 播放期现场算（live 模式） | 未实现；对插件动词与 `tween` 等价，因此只收 `tween` |
| **插件方法名** | `0x10` 起 | 由那个插件每帧驱动，见 [4.3](#43-方法-插件提供的走法) | 已实现 |

前四个名字归内核，任何机器上都指同一件事；其余名字在 active 插件的方法里找，找不到就是 `WM1007`（会附上可用的方法名，以及"是不是漏了 `#plugin`"）。

对**事件**，`tween` 的含义是"这条 handler 事件跨整段，每帧调一次同一个回调"：插件的参数在 payload 里只有一份，任何一帧的值都由 `nowMs` 算出来，所以没有端点要存，它也不是采样的影子。`sample` / `eval` 都不给它——前者是内核读行，后者与 `tween` 等价。

四个内核值都只改 `opcode`：事件的 `action` 仍是 `set`，谁在动、动多少都不变。
别名：`bake` / `table` = `sample`，`span` / `interp` = `tween`，`runtime` = `eval`，`default` = `auto`。

```
<compile=tween>{
    movePosition(0, 1000, 0.2, 0.2, 0.6, 0.6)   // 继承来的 tween，语句自己烘成行
    spin()                                       // 继承来的 tween，这条跑成跨度
}

<compile=tween>
movePosition(0, 2000, 0.1, 0.1, 0.9, 0.9)        // 写在动画语句上：WM6011

<compile=wobble>{
    movePosition(0, 1000, 0.2, 0.2, 0.6, 0.6)
    spin()
}
```

- 继承规则与别的键一样：**语句 > 内层块 > 外层块 > auto**。
- 写了没实现的方式**不会退回 `sample`**：那会让谱面说一套、文件做另一套。报 `WM6011`，指到写它的那一行。
- **`tween` / `eval` 与方法名同一条规矩：只作用于能接手它的语句**。块上的 `<compile=tween>` 会被块内每条语句继承，但只有事件（handler 动词）能接手；动画语句照常烘成行——块既说"这些事件跨整段"，也装着它们驱动的动画，那是常态。反过来，把 `<compile=tween>` 直接写在 `movePosition` 这类语句头上，是要求一件烘不出来也存不下的东西（端点在文件里就是烘出的行），报 `WM6011`。
- **方法只作用于事件**。块上的 `<compile=方法名>` 同样被继承，但同样只有事件能接手；直接写在普通语句头上报 `WM1007`。
- 这是谱面层唯一一个"关于编译产物"的参数，和动作本身无关：同一份动画换个写法，播出来的轨迹应当一模一样。

规则：

- 作用域只到"下一条语句"或"配对的 `}`"；优先级是 **语句自带 > 内层块 > 外层块 > 默认**（计时器 0、窗口 0）。
- 块可嵌套：内层不写就继承，写了就覆盖。
- **不写 `window` 就是对 0 号窗口操作**。
- 声明类语句（`createWindow` / `createClock` / `adjustClock` / `tangent` / `bindWindow`）不接受 `window` / `reference` / `transform`，报"只能给排动作的语句用"。
- 尖括号写在语句**后面**是错误（旧写法已废弃），报"尖括号要写在行首"。
- 键名只认上表七个，其余报错。

### 4.2 插件事件：不可归约的动词

谱面里的动词分两种。多数是**可归约的**：`movePosition` 也好、插件提供的轨道也好，编译器总能把它翻译成内核语句，再变成采样行。少数是**不可归约的**：只有某个插件的 handler 知道该做什么，编译器翻不动，于是把它原样记成事件表里的一行。

写法与别的语句一样，动词和参数由插件声明：

```
#plugin my-events(1.0)
Target:WindowsMove
Duration:4000

{
    controlSize(500, 1500, 0.5, 0.5, 0.3, 0.3)
    ping("hi", times: 3)
}
```

- **时刻**取所在作用域的**起点**：块的起点是块内最早的一刻（上面这个事件落在 500 ms，而不是 0）。顶层裸语句和没有任何计时语句的块记 0 ms。handler 动词**不带自己的时间参数**——什么时候发生由语言决定，发生了什么由插件决定。
- **结束**取所在作用域的终点：块内最晚停下的那一刻。不用方法时这不影响什么（`once` 落地一次）；用了方法或 `<compile=tween>`，跨度就是 `[起点, 终点)`。
- **参数**由编译器照声明读：`number` / 整数 / `"文本"` / 时间（`500ms`、`4bt`）/ 坐标（`120px`、`0.5pt`）/ `on|off` / `(x, y)`。写错类型、少写必填、多写、重名，都是指到行的谱面错误，插件不解析文本。
- **作用域窗口**：写在 `<window=(0)>` 块里的语句，事件记在 0 号窗口名下；没写就是"不对准任何窗口"。
- **`compile=`** 对它们同样有效：`once`（默认）落地一次，`tween` 跨整段每帧调一次，都只用你绑的那个 handler；`sample` 与 `eval` 是 `WM6011`；写插件方法名就交给那个方法跨整个跨度驱动（见 [4.3](#43-方法-插件提供的走法)）。
- 变换块 `{ … }~>{ … }` 里不接事件：那里只放位置动画。

### 4.3 方法：插件提供的走法

事件说的是"这一刻这件事"，**跨多久、怎么跨**由方法决定。方法由插件提供（`WM_ENTRY_METHOD`，见 [`PLUGINS.md`](PLUGINS.md) 3.6），谱面用 `<compile=名字>` 选它。

```
#plugin my-methods(1.0)
<window=(0), compile=wobble>{
    movePosition(0, 800, 0, 0, 100, 100)
    spin()
}
```

- **跨度就是块**：起点是块内最早的一刻，终点是块内最晚停下的那一刻。上面这个块是 `[0, 800)`——`spin()` 落在 0，`movePosition` 到 800 为止。
- 播放器只在跨度里每帧调一次方法的驱动；走到终点就把它移出，seek 到更早时会重新入表。
- 方法没有自己的参数：它拿到的是那个事件的 `payload`，由事件的 handler 声明决定。
- 一个插件提供事件、另一个提供走法是允许的——两者在 `.wmb` 里靠号对接，谱面只写名字。

---

## 5. 计时器

时间不是一条直线，而是若干条可独立变速的时间轴。

**主计时器**固定是 `clock=0`：起点 0、跑满全谱、是所有子计时器的基准，参数不能改。

**子计时器**用 `createClock` 引入：

| 参数 | 别名 | 默认 | 说明 |
| --- | --- | --- | --- |
| `number` | `n` / `id` / `index` | 必填 | 1~64；0 是主计时器，不能定义 |
| `start` | `begin` / `from` | `0` | 出生时间（主时间轴） |
| `duration` | `life` / `length` | 到谱面结束 | 寿命，`[start, start+duration)` 之外不贡献 |
| `bpm` | `speed` | 继承主 | 本地时间按 `bpm / 基准 bpm` 推进 |
| `priority` | `prio` / `p` | `0` | 同一时刻多条计时器有效时，高的盖住低的 |

**挂语句**：`<clock=N>` 管下一条或下一块，块内时间是**相对该计时器起点**的本地时间。

```
<clock=1>movePosition(0, 500, 0.1, 0.1, 0.3, 0.3)

<clock=2>{
    movePosition(0, 800, 0.3, 0.3, 0.6, 0.3)
    controlSize(0, 800, 0.2, 0.2, 0.35, 0.35)
}
```

- 语句超出计时器寿命的部分**截断，不报错**。
- 多条计时器同时有效时按 `priority` 从低到高作用；同优先级"后声明的覆盖先声明的"；主计时器优先级固定 0。
- 子计时器想压住主计时器，写 `priority: 1`。

**变速**：`adjustClock(t1, t2, number: N, bpm: (初值, 末值))` 在区间内把 bpm 线性推过去；`t1`、`t2` 是**被调整那个计时器的本地时间**，不是主时间轴。

```
adjustClock(2000, 4000, number: 1, bpm: (120, 60))
```

只能改 `bpm`（`start` / `duration` 是身份，改不了；主计时器也改不了），同一计时器的调整段不能重叠。`ms` 谱面也能用：基准取该计时器自己声明的 bpm。

**周期性运动的正确写法**是按拍写、把速度交给计时器：一圈写 8 拍，塞进计时器，bpm 就是转速；`adjustClock` 现场变速，不必靠"多切几段"。

---

## 6. 窗口

谱面驱动的是一组窗口，不是一个窗口。

### 6.1 声明：`createWindow`

```
createWindow(index: 1, x: 0.10, y: 0.10, width: 0.30, height: 0.20, layer: 1.0)
```

| 参数 | 必填 | 说明 |
| --- | --- | --- |
| `index` | 是 | 0~255，谱面内唯一 |
| `x` / `y` | 是 | **初始左上角**（按 `CoordUnits`）。注意动作语句里的 `x`/`y` 是**中心** |
| `width` / `height` | 是 | 初始尺寸，必须大于 0 |
| `layer` | **是** | 浮点 z 轴：大的画在上面；同层时 `index` 小的在上面 |
| `anchor` | 否 | 被参考时的锚点，默认 `center`；可写 `top-left` / `top` / `bottom` / `left` / `right` / `top-right` / `bottom-left` / `bottom-right`，或比例对 `(0.25, 0.75)` |

- `0` 号就是 `Target:` 那个主窗口。声明它等于给它定初值；不声明就沿用窗口当前状态（但用 `animateParameter` 驱动它时必须声明）。
- `anchor` 只改"参考原点"，不改 `x`/`y` 的含义，也不改 `movePosition` 曲线点的中心含义；`screen` / `window(-1)` 永远固定左上角。
- 层级会真的作用到桌面：开始播放（或绑定集合变化）时按 `(layer 升序, 同层 index 降序)` 从下往上排一条链。置顶（`WS_EX_TOPMOST`）窗口单独成链，`layer` 管不到它。面板始终在这条链上方。层级只在上述时机重排，期间用户手动提窗不会被抢回来。
- `createWindow` 只声明，不指定真实窗口；也不能挂计时器、窗口作用域或组标记。

### 6.2 绑定：`bindWindow`

```
bindWindow(index: 0, target: "无标题 - 记事本")
bindWindow(index: 1, target: "记事本", match: fuzzy)
bindWindow(index: 2, target: "Visual Studio Code", match: exact)
bindWindow(index: 3, target: self)
```

| 参数 | 别名 | 说明 |
| --- | --- | --- |
| `index` | `n` / `id` / `number` | 绑哪个谱面窗口，0~255 |
| `target` | `title` / `name` / `window` | 真实窗口标题；写 `self` 表示**自行生成**舞台窗 |
| `match` | — | `fuzzy`（默认，标题包含即可）/ `exact`（一字不差） |

三种窗口来源，一个 `index` 有且只有一种：

| 状态 | 怎么得到 | 播放时 |
| --- | --- | --- |
| 绑定 | `bindWindow(target: "标题")` | 驱动那个真实窗口 |
| 自行生成 | `bindWindow(target: self)` | 程序自己开一个带编号的深色舞台窗，播完销毁 |
| 空 | 没写，或面板解绑 | 动作照常解析、`--check` 通过，但不显示 |

- 一条 `index` 只能绑一次；只能写在顶层；不支持 `hwnd:`。
- 标题匹配到多个窗口取第一个，想指定就 `match: exact`。
- 面板上的绑定/自行生成/解绑**覆盖**谱面里的 `bindWindow`，重新载入谱面时清空。
- 开始播放要求至少一个窗口可播。

---

## 7. 坐标

### 7.1 相对窗口：`reference`

`<reference=N>` 让坐标变成"第 N 号窗口的锚点 + 一个偏移"。

```
<window=(1), reference=0>{
    movePosition(0, 4000, -0.10, -0.05, 0.10, 0.05)
    controlSize(0, 4000, 0.12, 0.08, 0.08, 0.06)
}
```

| 写法 | `(0, 0)` 在哪 |
| --- | --- |
| `reference=0` | 0 号窗口此刻的锚点（默认中心） |
| `reference=screen` / `reference=-1` | 虚拟屏幕左上角，即绝对坐标 |
| `percent` 的 `(0.1, -0.05)` | 往右 10% 屏宽、往上 5% 屏高 |
| `px` 的 `(100, 50)` | 往右下 100 / 50 像素 |

- 偏移单位默认跟 `CoordUnits`，单个数字可带 `px` / `pt` 覆盖。
- 参考的是**当前时刻**的锚点：参考窗口自己在动，被参考的窗口就跟着动；链最多 8 层。
- **尺寸不受参考影响**（`controlSize`、`width`/`height` 仍是绝对值）。
- `createWindow` 的初始状态永远是绝对坐标。
- 不能参考自己：`reference=N` 的 N 不能出现在同一条语句的 `window=(…)` 里。

### 7.2 坐标系：`transform`

`transform:(A, B)` 直接把"这段轨迹在哪个坐标系里"写清楚，A 与 B 可以不同——原点随时间从 A 滑到 B。

| 坐标系 | 写法 | 原点 |
| --- | --- | --- |
| 屏幕 | `screen` / `window(-1)` | 虚拟屏幕左上角 |
| 某窗口 | `(window, N)` / `window(N)` | 第 N 号窗口此刻的锚点 |
| 某对象 | `(object, N)` | 第 N 号对象的中心 |

```
<transform:(screen, window(1))>
movePosition(0, 1000, 0, 0, 100, 100)
```

- `transform` 与 `reference` **互斥**；`reference=N` 等价于 `transform:((window,N), (window,N))`。
- 只修饰位置（`movePosition` 的 x/y、`animateParameter` 的 x/y）；尺寸、`controlState`、`adjustClock` 不接受。
- 轨迹不能以"自己正在动的窗口"为原点（窗口在哪由曲线决定）。
- 写成同一个坐标系（`(screen, screen)`）就是固定坐标系；A≠B 时才滑动。

### 7.3 过渡：`{ … }~>{ … }`

把"同一个物件、同一条坐标参数"的两条轨迹接起来，从 A 平滑进入 B。

```
<window=(1), transform=(screen, window(0)), overlay: 0.4, offset: 0.5> =[group:2] {
    movePosition(0, 4000, 360, 320, 780, 320)
}~>{
    movePosition(0, 4000, -120, -40, 0, 0)
}
```

| 参数 | 默认 | 说明 |
| --- | --- | --- |
| `overlay` | `0.25` | 交叠宽度 0~1；越小切得越硬（0 = 硬切），1 = 整个组区间都在渐变 |
| `offset` | `0.5` | 交叠区落在组区间的哪里 0~1；越大越靠后 |

混合方式：组区间上取进度 `p`，交叠区为 `[offset ± overlay/2]`；区外取纯 A 或纯 B，区内按权重 `w` 线性插值两条轨迹的求值结果。切换的缓急由该组上的 `tangent(group: N, mod: …)` 决定，不写就线性。

一个块里可以写**任意多条**位置语句，两块之间不是按书写顺序配对，而是**按目标**配：同一个窗口的位置是一条轨道，同一个对象的同一个轴是一条轨道，两块只要把同一批目标各写一遍就行（顺序随意）。一条语句驱动多个窗口时，按窗口拆成多条轨道。

```
<transform=(screen, screen)>{
    movePosition(0, 2000, 100, 100, 300, 100)     // 窗口 0
    <window=(1)>
    movePosition(0, 2000, 500, 100, 700, 100)     // 窗口 1
}~>{
    movePosition(0, 2000, 0, 0, 100, 0)
    <window=(1)>
    movePosition(0, 2000, 0, 0, 200, 0)
}
```

`transform` 接的是**所有位置动画**：

- 窗口位置：`movePosition`（由核心插件 `motion` 读参数），以及插件提供的轨迹动词（插件写曲线，内核写轨道）。
- 窗口的单轴位置：`animateParameter(object: window(N), parameter: x / y)`。一个轴也是一条轨道，可以单独配对，另一轴不动。
- 对象位置：`animateParameter(object: obj(N), parameter: object.x / object.y, …)`。**`transform` 的意义就是跨坐标系**，对象也不例外：两侧的 x / y 各自在**自己那一侧声明的坐标系**里求值，换算成屏幕像素之后才混合，混合完再换回对象自己的单位（`space: view` 下是相对它的显示窗口，`space: screen` 下是屏幕像素）。所以同一串数字写在 `window(N)` 里会跟着那个窗口的锚点走，写在 `screen` 里就固定在屏幕上。只写一个轴也配对，另一个轴不动。
- 对象可以自带 `<transform=(…, …)>`，也可以由所在块的 `transform` 盖章，写法与会话同窗口位置一致。
- 其它语句没有“两端”，放进变换块会被拒绝（`WM6005`）：尺寸（`controlSize` / `animateParameter(parameter: width / height)`）不是位置，请写在块外。

约束：

- 两侧的目标集合必须一致：一边有某个窗口/某个轴，另一边也必须有；否则 `WM6006`。
- 同一块里同一目标只能写一次（一条位置只有一条轨迹），写两遍报 `WM6005`。
- 两侧同一时间段，否则 `WM6006`。
- 两侧单位可以不同（一边比例、一边像素）：各自换算成像素后混合，不再要求对齐。
- 组号写在块开头那一行的 `=[group:N]` 里（不是尖括号参数），成员语句不要再打 `=[group:N]`，`}~>{` 上也不能写。
- 成对轨迹不再作为独立移动段播放，只由这一条轨道输出，不会互相覆盖。

---

## 8. 位置与尺寸

位置和尺寸是**两条独立轨道**：没写 `controlSize` 就绝不会改窗口大小。

### 8.1 `movePosition(t1, t2, 点…)`

```
movePosition(t1, t2, x0, y0)                            // 直线
movePosition(t1, t2, x0, y0, cx, cy, x1, y1)            // 二次贝塞尔
movePosition(t1, t2, x0, y0, c1x, c1y, c2x, c2y, x1, y1) // 三次贝塞尔
```

- 后面的点按顺序构成一条贝塞尔曲线（de Casteljau，点数不限 2/3/4，更多点即更高阶）。
- 语义是"窗口**中心**沿这条曲线走"：`u` 随时间从 0 到 1，`u` 处的曲线点就是中心。
- 中间控制点只是牵引，曲线不经过它们。
- 区间结束后停在**最后一个点**，直到下一条动作；第一条 `movePosition` 之前窗口完全不动。
- 这句的**参数读法由 `motion` 插件负责**（核心插件，永久开着，谱面不用写 `#plugin`）：它把 `0, 2s, 10px, 20px…` 读成数字，内核再按谱面规则套上时间基准、`<reference>`、`<transform>` 与过渡对。对你没有区别：单位还是 `ms/s/m/bt` 与 `px/pt`，报错还是 `WM3002` / `WM1006`。`move(...)` 是它的短名字。

### 8.2 `controlSize(t1, t2, w0, h0, w1, h1)`

固定 6 个参数：时间区间 + 起始宽高 + 结束宽高。区间内按比例变化，之后保持 `w1, h1`。

尺寸默认线性；要缓动就把它放进组，用 `tangent` 调。

这句的参数读法和 `movePosition` 一样在 `motion` 插件里（`controlSize` / `size`），内核只收数字后再校验"宽高大于 0、不超过 20000"。

### 8.3 `controlState(t1, t2, position: (…), size: (…))`

把一条 `movePosition` 和一条 `controlSize` 合成一句，**共用同一个时间区间**。

```
controlState(0, 400,
    position: (0.2, 0.3, 0.8, 0.6),
    size: (0.2, 0.2, 0.5, 0.4))
```

- `position:` 的点列表语义完全等同 `movePosition`（偶数个，至少两组）；`size:` 等同 `controlSize`。
- 至少给一项；只给 `size:` 就只改尺寸。
- 展开后仍是两段（一段 move、一段 size），`--check` 的 `moves` / `sizes` 各 +1。
- 组标记照写，`tangent` 一次同时管住位置和尺寸。
- 只认 `position` / `size`（别名 `pos` / `move`、`controlsize`）。
- 这条语句整体由 `motion` 插件解析：它写出**两条通道**（一条位置、一条尺寸），内核各自当成 `movePosition` / `controlSize` 的数字来用。所以 `controlState` 在核心里已经不存在了，它只是插件那侧的一个写法。

---

## 9. 参数动画

### 9.1 `animateParameter(t1, t2, object: …, parameter: …, value: (初值, 末值))`

一个入口管所有可动参数：时间区间 + 操控对象 + 参数名 + 初末值。

```
animateParameter(0, 800, object: window(0), parameter: x, value: (0.20, 0.80))
animateParameter(0, 2000, object: obj(5), parameter: x, value: (0.10, 0.60))
animateParameter(0, 2000, object: clock(2), parameter: bpm, value: (120, 300))
```

| 键 | 别名 | 说明 |
| --- | --- | --- |
| `object` | `obj` | `window(N)`（可 `window(1, 2)`）、`clock(N)`、`obj(N)`，三选一 |
| `parameter` | `param` / `prop` | 简单名 `x` / `y` / `width` / `height` / `bpm`（别名 `left` / `top` / `w` / `h` / `speed`），或点路径 |
| `value` | — | `(初值, 末值)`；也可拆成 `from:` / `to:` |

**点路径**：编号写进方括号，最后一段是参数名。

```
parameter: window[0].x
parameter: object[1].scale
parameter: object.shape.radius        配合 object: obj(1)
parameter: clock[2].bpm
```

规则：

- 路径里写了 `[N]` 就已指定目标，不能再写 `object:`。
- 窗口的 `x` / `y` 是**中心**；`width` / `height` 必须大于 0。
- **x 与 y 各自独立**：只动 x 时 y 保持当前值。
- 只在区间内生效，区间外"不说话"，交给别的语句接管。
- 可以打组；同一目标的同一参数不能有重叠区间。
- 采样按窗口分开：每条语句只对 `window=(…)` 里点到的窗口说话。
- 不能插值：颜色编号、`text`、`shape.type` 这类枚举或资源引用。

**简写**（`object` / `parameter` 都省）：

```
animateParameter(0, 500, x: (0.2, 0.8))
animateParameter(0, 500, window: (2), width: (0.2, 0.6))
animateParameter(0, 500, clock: 2, bpm: (120, 360))
```

简写里 `window` / `clock` 与 `object` 不能混用；`parameter: x` 与 `x: (…)` 也不能混用。

**多参数**：`parameter:` 写成元组、`value:` 写成两段元组，一条语句驱动多条通道。

```
animateParameter(0, 900, object: obj(1),
                 parameter: (object.x, object.y, object.scale, object.transparent),
                 value: ((0.10, 0.10, 0.50, 0.00), (0.60, 0.45, 1.40, 1.00)))
```

- 与"一条通道一行"完全等价：派发前就拆成多条普通语句，后续的重叠检查、缓动、编译都不知道有元组。
- 通道数与两段值的个数必须一一对应；`value:` 必须正好两段。
- `object.shape`（整体轮廓变形）不能进元组——它要两端轮廓，不是两个数字。

### 9.2 对象与时钟的特例

- `object: clock(N)` 只能配 `parameter: bpm`，且必须写在顶层（不能挂在 `<clock=N>` 里）；主计时器不能改。
- `object: obj(N)` 的值默认按对象该字段的单位，也能带 `px` / `pt` 覆盖；不能配 `bpm`。细节见 [11.3](#113-对象的动画)。

---

## 10. 操作组与切线

### 10.1 组标记 `=[group:N]` / `=[group:N, t1, t2]`

把语句（或整块）打上组号，之后整体调整。

```
movePosition(0, 1000, 0.2, 0.5, 0.4, 0.5)=[group:1]
controlSize(0, 1600, 0.3, 0.3, 0.36, 0.36)=[group:1]
```

- 标记写在语句末尾的 `=[…]` 里，或写在块开头那一行 / 收尾 `}` 之后（不是尖括号参数）。
- 组号 1~64。
- 可挂在 `movePosition` / `controlSize` / `controlState` / `animateParameter` 上；声明类语句不接受。
- 块标记只给块内**没打标记**的语句补上，语句自带的优先。
- 块标记里**只能有 `group`**（和两个时间）；带 `operation` 会报 `WM6005`。

### 10.2 组的时间区间

方括号里再写两个数，就是这个组的时间区间（主时间轴，可用 `ms` / `s` / `bt`）：

```
movePosition(0, 1000, 0.2, 0.5, 0.5, 0.5)=[group:1, 0, 2000]
controlSize(0, 1600, 0.3, 0.3, 0.5, 0.5)=[group:1, 0, 2000]
```

- 组内所有成员**共用一条时间轴**：缓动的是组进度，不是各段自己的进度，所以 1000 ms 与 1600 ms 两段会一起走、一起收尾。
- 不写区间时，组的区间取全体成员在主时间轴上的并集。
- 同一个组在两处写了不同区间会报错；后来只写 `=[group:N]` 的成员沿用已声明的区间。
- 组区间比成员长：成员走完停在端点，不按组进度外推。
- 组区间恰好等于某段自己的区间时，该段允许过冲跑出 `0..1`。

### 10.3 切线 `tangent(group: N, mod: …)`

换掉整组的动画节奏——曲线与起终点不变，变的只是快慢分布。

```
tangent(group: 1, mod: linear)
```

- 只能写在顶层；不能自带组标记；必须在组已经存在之后引用；同一个组只能调一次。
- 不写就是 `linear`。

**`mod` 的取值**：内核只认 `linear`（同义 `none`）。其他曲线（`sine` / `quad` / `cubic` / `quart` / `quint` / `expo` / `circ` / `back` / `elastic` / `bounce` 及其 `-in` / `-out` / `inout` 变体，含 `transform` 家族）全部由插件提供，需要先 `#plugin` 才能用——名字、手感与数学形式见插件自己的说明（随程序附带的 `easings` 提供全套）。

曲线是**进度映射**：输入组进度 0→1，输出动画进度，可以故意跑出 0~1（`back` / `elastic` 的过冲）。对 `movePosition` 是沿曲线倒退或冲过终点，对 `controlSize` 是比目标更大或更小。过冲是平滑的，不会跳帧。

### 10.4 步骤 `=[operation:N]`

`group` 管的是「这几段一起去哪儿」，`operation` 管的是「这一刻先做哪件事」。它是播放次序的把手，只影响**同一时刻**的事件的先后。

```
createWindow(index: 0, x: 0, y: 0, width: 800, height: 600, layer: 0)
movePosition(0, 0, 100, 100)=[operation:1]
controlSize(0, 0, 400, 300)=[operation:1]
```

- 同一个 number 的语句是**同一步**，在这一刻按**书写顺序**排，编译器不再替你推导。
- 步骤**只作用在它所在的那一条语句上**：不继承、不下发。写在 `{`、`}` 或 `}~>{` 上会报 `WM6005`，因为花括号不是语句。
- 步骤整体落在**块内第一条语句的行号**上：写在两步之间的语句不会插进某一步里面，它会排到那一步之后。
- 一步最多 64 个（`N` 取 1~64），超了报 `WM6010`。
- 只影响顺序，不影响时间：步内的时刻仍由各自的 `t1` / `t2` 决定；步骤不会把语句拉到同一时刻。
- 与 `group` 互不干扰：可以写 `=[group:2, operation:3]`，一个管缓动、一个管先后。

不写 `operation` 时，同一时刻的顺序是**推导**出来的，作者不用管：

1. 先按**时刻**；
2. 同一时刻按**块的位置**（步骤看第一条语句的行号，普通语句看自己那一行）；
3. 再按**事件种类**：先造（`createWindow` / `createObject`），再设属性，再显示，再动，最后隐藏、销毁——「先有它，再动它」；
4. 同种同刻按**行号**，最后按**产生顺序**。被依赖的东西写在前面，就一定排在前面。

步骤内部的第 3 条会被关掉——「这几行是一步，按我写的顺序来」就是它的全部意思。因此也不可能出现循环依赖，`BIN2011`（事件依赖成环）已经删除。

---

## 11. 对象

对象像幻灯片里的一个物件：它属于屏幕，不属于窗口。`createObject` 声明长什么样、放在哪；`showObject` 决定什么时候、在哪个窗口露面。

### 11.1 `createObject`

对象的全部内容只有六组，外加 `index` / `window` / `space` 三个顶层键。

```
createObject(index: 1,
          size: (width: 0.3, height: 0.3, degree: 12, scale: 1),
          position: (x: 0.6, y: 0.5, layer: -2, anchor: (0.5, 0.5), center: (0.5, 0.5)),
          fill: (type: color, color: 2),
          border: (type: line, lineType: dashed, color: 1, thick: 2px),
          text: (content: "六组", align: center, margin: (0.02, 0.02),
                 font: (family: "Microsoft YaHei UI", size: 24px, weight: bold), color: 1),
          shape: (type: rounded, radius: 0.1))
```

| 组 | 字段 | 说明 |
| --- | --- | --- |
| `size` | `width` `height` `degree` `scale` `fixed` | 盒子大小、旋转、统一缩放；`fixed: true` 时只写一个尺寸就复制给另一个 |
| `position` | `x` `y` `layer` `anchor` `center` | `x`/`y` 必填；`layer` 默认 `-1`，与窗口共用层级；`anchor` 默认 `(0,0)`、`center` 默认 `(0.5,0.5)` |
| `fill` | `type` `color` `path` | `none` / `color`（引用 `createColor` 编号）/ `img`（用 `path`） |
| `border` | `type` `lineType` `color` `thick` | `none` / `line`；`line` 时 `color` 必填；`thick` 默认 `1px` |
| `text` | `content` `align` `margin` `direction` `font` `color` | 纯文字对象 `content` 必填 |
| `shape` | `type` `radius` `width` `height` | 填充轮廓；`width`/`height` 只改形状盒子，在对象框里居中 |

**`anchor` 与 `center` 是两件事**：`center` 是 `scale` / `degree` 的支点；`anchor` 是对外的那一点——`position.x/y` 指的是 anchor 落在哪，所以缩放旋转之后对象会被平移补偿，让 anchor 钉在原地。

其他约定：

- `layer` 与窗口同一套数，小的先画。同 layer 按编号升序画。
- `fill.type: img` 的相对路径相对**谱面文件所在目录**；找不到图只警告一次，这个对象的填充当空，边框文字照画（`.wmb` 同理降级）。
- `border.lineType`：`solid` / `dashed` / `dotted` / `dash_dot` / `dash_dot_dot`；边框沿轮廓描边，可与填充共存。
- `text.font` 可简写字符串或写 `(family:, size:, weight: normal|bold, italic:)`；`size` 不写则自动适配，`px` 绝对、`pt` 按对象框高度取比例。`align: left|center|right`（默认 `center`），`margin` 可写 `0`、`(上下, 左右)`、`(上, 右, 下, 左)`，`direction: horizontal|vertical`。
- 形状规则：`rect` 不接受 `radius`；`round` 只接受 `radius`（`radius > 0` 画正圆，不写则填满内接椭圆）；`rounded` 的 `radius` 是圆角半径，clamp 到短边一半。形状只有填充，描边用 `border`。
- 透明不再写在对象上：并进 `createColor` 与 `border` / `text` 的颜色。

**空间**：

- 默认 `space: screen`：屏幕绝对坐标，`percent` 按虚拟屏幕，对象只有一份几何。
- `space: view`：按显示它的窗口客户区排版（需先声明 `window`），窗口移动缩放会带着对象走；四个几何字段可各带单位，但动画不能跨单位插值。
- 跨窗口渲染：默认屏幕坐标下，`showObject` 列出的每个窗口都是**取景框**，各裁出落在自己客户区的那一块。
- **只有自行生成的舞台窗能显示对象**；落在绑定的真实窗口上的对象会被安静忽略。
- 不写 `showObject` 的对象默认出现在每个舞台窗；写了 `window` 就只待在那个默认取景窗。
- 舞台窗有对象在显示时不画那个占位大编号。

### 11.2 模板

`createObject` 可以给 `template` 代替六组，只允许写模板的扁平参数（`x` / `y` / `width` / `height` / `degree` / `scale` / `content` / `radius` / `color`）；要写六组就放进 `override`。

```
createObject(index: 0, template: rect, x: 0.15, y: 0.15, width: 0.35, height: 0.3, color: 0)
createObject(index: 2, template: round, x: 0.8, y: 0.3, width: 0.1, height: 0.1, color: 1,
          override: (position: (x: 0.7, y: 0.3), size: (width: 0.12, height: 0.12)))
```

内置模板：`rect` / `round` / `rounded`（半径 0.1）/ `text`。`override` 浅层合并，优先于模板参数。

### 11.3 对象的动画

```
animateParameter(0, 2000, parameter: object[4].scale, value: (1.0, 1.4))
animateParameter(0, 2000, parameter: object[4].degree, value: (0, 45))
animateParameter(0, 2000, object: obj(4), parameter: object.shape.radius, value: (0.1, 0.24))
```

| 路径 | 单位 / 范围 |
| --- | --- |
| `object[N].x` / `y` / `width` / `height` | 按字段单位；`space: view` 下同一字段不能混单位 |
| `object[N].scale` | 无单位，`0~1000`；统一缩放，围绕对象框中心 |
| `object[N].degree` | 度，正值顺时针 |
| `object[N].transparent` | `0~1` |
| `object[N].shape.width` / `shape.height` | `rect` / `rounded`；大于 0 |
| `object[N].shape.radius` | `round` / `rounded`；`px` 绝对，`pt` 按短边比例 |
| `object[N].shape.<参数名>` | 生成函数形状的参数（见 [12.2](#122-形状)）；小数连续，整数阶跃 |

颜色引用、`text`、`shape.type` 不能插值。对象动画与 `showObject` 互不干扰：一个改几何样式，一个决定这一帧画不画。

### 11.4 出场：`showObject`

```
showObject(0, 3000, object: 1, window: 0)
showObject(4000, 9000, object: 2, window: (0, 2))
```

| 参数 | 必填 | 说明 |
| --- | --- | --- |
| 前两个位置参数 | 是 | 区间 `[t1, t2)`（左闭右开，相对所在计时器） |
| `object` | 是 | 对象编号 |
| `window` | 否 | 在哪些窗口露面；缺省用对象的 `window`，都没有就是所有舞台窗 |

- 同一对象可写多条，同一时刻的可见窗口取**并集**。
- 区间之间留空隙 = 这段时间它不存在。
- 不能打组标记，也不接受 `reference`。

---

## 12. 颜色与形状

### 12.1 颜色：`createColor`

颜色是独立资源，`fill` / `border` / `text` 用编号引用。

```
createColor(index: 0, type: pure, rgb: "#1F6FEB", transparent: 0)
createColor(index: 1, type: gradient, gradientType: linear, direction: 90,
         colorGroup((0.0, "#1F1E33", 0), (0.4, "#C2410C", 0), (1.0, "#FFE8A3", 0)))
createColor(index: 2, type: gradient, gradientType: radial, controlPoint: (0.35, 0.35),
         colorGroup((0.0, "#FFFFFF", 0), (1.0, "#1F6FEB", 0.2)))
```

- `index` 全谱唯一。
- `pure`：`rgb` 写 `"#RRGGBB"`，`transparent` 是 0~1（0 不透明、1 全透明）。
- `gradient`：`gradientType` 取 `linear`（需要 `direction` 度数，0 = 从左到右，顺时针为正）/ `radial` / `surround`（两者用 `controlPoint`，默认 `(0.5, 0.5)`，相对**被填充形状自己的包围盒**）。
- `colorGroup((比例, "#RRGGBB", transparent), …)`：至少两个节点，比例 0~1 严格递增，相邻节点按 sRGB 与 alpha 线性插值。`surround` 首尾建议同色，否则接缝有硬边。
- 同一个颜色被填充、边框、文字共用，改一处三处都变。

**`colorTemplate`** 是一组预制颜色，只允许模板参数，改默认用 `override`：

| 预设 | 内容 |
| --- | --- |
| `pure_white` / `pure_black` / `pure_gray` | `#FFFFFF` / `#000000` / `#808080` |
| `pure_blue` / `pure_red` | `#1F6FEB` / `#E5484D` |
| `sunset` | linear 90°，`#1F1E33` → `#C2410C` → `#F59E0B` → `#FFE8A3` |
| `ocean` | linear 90°，`#031E49` → `#0B6E99` → `#4CC9F0` → `#D6F7FF` |
| `mono` | linear 90°，`#111111` → `#777777` → `#FFFFFF` |
| `rainbow` | surround，红橙黄绿蓝紫各 1/6，首尾都是 `#FF3B30` |

### 12.2 形状

三种基本形状（`rect` / `round` / `rounded`）之外都叫"任意轮廓"，可以出现在三个地方：`createShape` 声明、库里的 `#define`、对象里行内的 `shape: (…)`。

```
createShape(index: 0, type: polygon, points: ((0.08, 0.96), (0.5, 0.06), (0.92, 0.96)))
createShape(index: 1, type: path,
    path: "M0.5,0.04 L0.96,0.5 L0.5,0.96 L0.04,0.5 Z M0.5,0.32 L0.68,0.5 L0.5,0.68 L0.32,0.5 Z")
```

坐标一律是**形状盒子的比例**：`(0,0)` 左上、`(1,1)` 右下。所以改尺寸或对 `scale` 做动画，轮廓跟着伸缩，不用改形状本身。

`points` 写 `((x,y), …)`，至少 3 个，自动闭合。`path` 是 SVG 风格命令串：

| 命令 | 参数 | 含义 |
| --- | --- | --- |
| `M` / `m` | `x y` | 移动（`m` 是相对上一个点的增量） |
| `L` / `l` | `x y` | 直线到 |
| `H` / `h`、`V` / `v` | `x` / `y` | 水平 / 垂直直线到 |
| `Q` / `q` | `cx cy x y` | 二次贝塞尔 |
| `C` / `c` | `c1x c1y c2x c2y x y` | 三次贝塞尔 |
| `Z` / `z` | — | 闭合当前子路径 |

- 必须从 `M` 开始；命令可省略重复（`M0,0 1,0 1,1`）。
- 多个 `M` 就是多个子路径；首个子路径是外形，后面的**默认挖洞**（alternate 填充），空心形状写两条即可。
- 贝塞尔原生支持，不会折线近似；报错会指到具体字符位置。

**生成函数**是插件提供的形状（`type: star` / `ngon` / `arrow` / `cross` 来自插件），参数由生成函数自己解释。规则：

- 参数名写错会被挡下来（编译器用试探值重建轮廓，轮廓不变就是没读过这个参数）。
- **小数 = 连续参数，整数 = 离散参数**：`inner: 0.42` 连续插值，`points: 5` 一档一档跳。
- 只有生成函数形状能动画参数，且该形状只能被一个对象引用。
- 参数只在区间内生效，区间结束回到谱面写的值，起止值最好接得上。

**内部只有一种表示**：三种写法都编译成同一张路径表，所以填充、渐变、描边、图片裁剪、缩放动画对三者完全一致；多个对象引用同一个 `createShape` 时只记形状编号。

### 12.3 整体变形：`object.shape`

`parameter: object.shape` 是"整个形状"这一组参数，`value:` 两端各写一个形状。

```
createShape(index: 0, type: star, points: 5, inner: 0.42)
createObject(index: 1, shape: 0, size: (width: 0.24, height: 0.683), position: (x: 0.08, y: 0.15))

animateParameter(0, 1600, object: obj(1), parameter: object.shape,
                 value: (identity, ngon(sides: 7)))
animateParameter(1600, 3600, object: obj(1), parameter: object.shape,
                 value: (ngon(sides: 7), shape[0]))
```

两端写法：

| 写法 | 含义 |
| --- | --- |
| `identity` | 此刻对象的形状（也可写 `self` / `current`）：接住紧邻前一段的终点，没有前一段就是 `createObject` 里那份 |
| `shape[5]` | 另一个 `createShape` 声明的形状 |
| `ngon(sides: 7)` | 内联写一个；未写的参数按"类型相同则沿用它自己的值，类型不同则用默认值" |

规则：

- 两端必须能落成路径轮廓（`path` / `points` / 生成函数）；基本形状 `rect` / `round` 不行，`identity` 也就要求对象本身借的是一份 `createShape`。
- 两端一样没有意义，直接报错；`identity` 可以只用一次。
- **回程要写显式形状**：上一段刚变成七边形，此刻的 `identity` 就是七边形，写 `(ngon(sides: 7), identity)` 会撞上"两端是同一个形状"。
- `identity` 要求前一段已经走完，否则报"前一段变形到这时还没走完"。
- **一个形状只能被一个对象变形**（轨道按形状存）。
- 区间语义与参数动画一致；要停在新形状上，用后一段的 `identity` 接下去。
- 单位不用操心：`identity` 报的就是该字段声明的单位。

变换方式用 `type:` 写在 `animateParameter` 上，可省略：

| `type` | 别名 | 做法 | 特点 |
| --- | --- | --- | --- |
| `align` | `linear` / `vertex` | 按弧长重采样，尖角单独占点，再用单调 DP 配成保持顺序的对应，逐点插值 | 尖角保持尖；要求两边子路径数相同；轨道小 |
| `field` | `sdf` / `distance` / `blob` | 各算一张有符号距离场，混合后抽零等值线 | 不需要对应，洞可以张开消失；尖角被磨圆，轨道大一个量级 |
| 省略 | — | 能 `align` 就 `align`，不能就退到 `field` | — |

`type:` 只能出现在 `object.shape` 上。体积参考：两段 align 约 45 KB，一段 4 秒的 field 约 400 KB。

`createShape(type: morph, …)` 是 v13 的写法，已移除；旧谱面报"不再有 type: morph"。

---

## 13. 编译产物

同一份语言有两套时间表：

- **program 模式**（`.wmc`）：文本解析一次，缓动、参考解算、参数动画、形状生成每帧现算。编辑期用它，插件改动立刻可见。
- **table 模式**（`.wmb`）：所有能算的一次算完，播放是查表 + 线性插值。不解析、不求值、不碰插件，与机器无关。

两者共用同一份对象装配逻辑，差别只在数字从哪来；`--diff` 就是拿它们逐 4 ms 对撞的手段。

**烘平的东西**：

| 文本里 | 编译后 |
| --- | --- |
| `1.2s`、`8 拍` | 绝对毫秒 |
| `CoordUnits:percent` 的 `0.5` | 屏幕像素 |
| `<clock=N>` 的本地时间 | 主时间轴上的绝对毫秒 |
| `=[group:N]` + `tangent` | 已缓动好的采样点 |
| `=[operation:N]` | 事件表里的先后次序 |
| `<reference=N>` | 同一毫秒参考窗口的中心，已解算 |
| `animateParameter` | 已叠加到目标参数的采样值 |
| 生成函数形状 | 编译期算好的轮廓；参数有动画时多一条关键帧轨道 |
| 段 / 计时器 / 组结构 | 丢弃，只留结果 |

一句话：播放器读表时不再认识"段""组""缓动""参考"，只认识"这一毫秒的矩形"。

**表长什么样**：每个窗口一条独立的采样行表，步长由内核固定（4 ms，每秒 250 行）；每行一个 32 位 `flags` 加 `x` / `y` / `w` / `h` 四个 64 位浮点，`flags` 的位表示这一行有没有位置 / 尺寸（`1` 位置、`2` 尺寸、`4` 仅 x、`8` 仅 y）。播放时取最近一行并对同一个 flag 做线性插值。文件头是 `WMB1` 魔数 + 版本号 + 时长 / 步长 / 循环 / 单位 / 坐标 / 计数 / 默认标题 / 窗口数，随后是窗口表、颜色表、形状表与对象表。

当前版本 **v14**；旧版本仍可读（v3~v13 依次补齐颜色、样式、轮廓、参数轨道、插件数据块）。文件里还记着**插件清单**：需要哪个插件、要什么版本，缺了或版本不够就拒绝打开，而不是带着缺口播放。

**什么时候必须重新编译**：改了文本；换了显示器 / 分辨率 / 缩放（`percent` 已烘成像素）；编译文件版本比程序新（报"请重新编译"）。只想临时看效果就直接播 `.wmc`。

---

## 14. 报错速查

这一节按**症状**查：你会撞到什么、程序怎么处理。编号、级别和逐条的改法在
[`ERRORS.md`](ERRORS.md)；`PRE` 段（预处理与插件声明）已经编号，`WM` 段（本文这一节的大半）
还在迁移中，暂时只有话术。

解析失败会在谱面旁边写 `<谱名>.error.txt`，带行号与原因；解析成功会删掉旧文件。

| 类别 | 典型情况 | 结果 |
| --- | --- | --- |
| 词法 | 括号不闭合、无法解析的行、`#` 当注释用 | 报错并指出位置 |
| 单位 | 时间槽写 `px`、坐标槽写 `ms`、无量纲参数带后缀、`bt` 但没有 `BPM` | 报错并提示该位置允许什么 |
| 时间 | `t2 <= t1`、组区间倒置、同一组两处不同区间 | 报错，指出前一次的行号 |
| 重叠 | 同一窗口的位置或尺寸轨道时段重叠；同一对象的同一参数重叠 | 报错并指出前一段的行号。不同窗口各动各的没问题 |
| 窗口 | `index` 越界或重复声明、缺 `layer`、缺几何、`anchor` 不认识 | 报错 |
| 绑定 | 同一 `index` 绑两次、`hwnd:`、`match` 不认识、标题空 | 报错；播放时一个窗口都没绑 → 面板提示 |
| 坐标 | `reference` 指向没声明或自己、`transform` 与 `reference` 混写、`transform` 用在尺寸上、`}~>{` 前面不是 transform 块 | 报错 |
| 作用域 | 尖括号写在语句后、键名不认识、声明类语句带了动作作用域 | 报错 |
| 组与切线 | 组号越界、标记挂在声明语句上、`tangent` 指向不存在的组或调两次、`tangent` 写在计时器块里 | 报错 |
| 对象 | 六组里出现不认识的组/键、颜色编号没声明、`rect` 写 `radius`、`line` 边框缺颜色、`img` 缺 `path` | 报错，指出是哪一组的哪个键 |
| 参数动画 | 目标与 `object:` 混写、参数不认识、值不是两个数、元组通道数不匹配、插值了颜色或文字、几何参数带单位 | 报错，部分会列出可用属性 |
| 插件 | 名字没装、版本不够、`mod` 不是内核的 `linear` 也没声明对应插件 | 报错：说清是"没安装""版本不符"还是"由插件提供，先 `#plugin`" |
| 不报错 | 语句超出计时器寿命（截断）、空窗口的动作（解析通过但不显示）、图片路径失效（警告一次） | — |

---

## 15. 完整示例

```txt
// 缓动曲线由插件提供，声明必须写在最前面
#plugin easings(1.0)

Target:  MoveTarget
Units:   ms
CoordUnits: percent
Duration: 6000
Loop:    1

// 0 号就是 Target 窗口，按标题绑上
createWindow(index: 0, x: 0.20, y: 0.50, width: 0.20, height: 0.20, layer: 0)
bindWindow(index: 0, target: "MoveTarget")

// 开场：从左侧滑到中间，缓入缓出
movePosition(0, 1200, 0.20, 0.50, 0.50, 0.50)=[group:1]
tangent(group: 1, mod: sine)

// 子计时器 1：比主慢一半，1000 ms 出生
createClock(number: 1, start: 1000, bpm: 60)
<clock=1>{
    controlSize(0, 800, 0.25, 0.25, 0.35, 0.35)
    movePosition(0, 800, 0.50, 0.50, 0.60, 0.50)
}

// 子计时器 2：3000 ms 出生，在自己本地 0~1000 ms 内把速度从 120 推到 240
createClock(number: 2, start: 3000)
adjustClock(0, 1000, number: 2, bpm: (120, 240))

// 收尾：从右边弹回中间
movePosition(3200, 4200, 0.80, 0.50, 0.50, 0.50)=[group:3]
tangent(group: 3, mod: bounce-out)
```