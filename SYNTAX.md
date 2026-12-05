# WindowsMove 谱面语法说明

WindowsMove 把一个真实窗口当作动画模型：谱面（`.txt`）规定它在什么时间、出现在哪里、多大；播放器按时间轴逐帧把窗口推到位。谱面写法刻意做成"函数调用"的样子，读起来像一段脚本。

本文是语法的完整参考。快速上手看 `README.md`。

---

## 1. 文件结构

谱面是纯文本，一行一条语句，从上到下按出现顺序解析。

```
// 这是注释，整行忽略
#plugin glow(1.2+), star-pack   ← 预处理指令：声明这张谱面用到的插件
Target:  MoveTarget             ← 头部指令：Key: Value
Units:   ms
Duration: 5000

movePosition(0, 1000, 0.2, 0.5, 0.4, 0.5)   ← 动作语句
```

- 注释只有 C/C++ 两种写法：`//` 到行尾，`/* … */` 可以跨行，字符串里的不算
- `#` 不是注释，是**指令标记**：只认 `#module` / `#include` / `#define` / `#plugin` / `#using`，其余一律报错（见 1.1）
- 空行随意
- 编码用 UTF-8；带 BOM 也能读
- 头部指令默认只在顶层写，写进 `<clock=N>{…}` 块里会报错

### 1.1 预处理指令与 `#plugin`

凡是"约定、开关、预处理"性质的东西都写在 `#` 后面，一条一行，且必须排在所有头部与语句前面。写晚了、写错了都是硬错误，不会被悄悄忽略——`#` 曾经是注释符，现在拿它当注释会直接失败，这是有意的。

| 指令 | 含义 |
| --- | --- |
| `#module` / `#include` / `#using` | 模块、模块引入、命名空间（见 `charts/` 下的例子） |
| `#plugin 名字(版本), 名字2` | 声明这张谱面用到的插件；不写就用不到，写了才加载 |

```
#plugin star-pack(1.0+)
```

- 括号里的版本只有一种写法：数字和点，末尾可以跟一个 `+`
  - `star-pack` — 任意版本
  - `star-pack(1.2)` — 正好 1.2（`1.2` 与 `1.2.0` 视为同一版）
  - `star-pack(1.2+)` — 1.2 或更新
  - `>=1.0`、`1.2-beta`、`1..2` 都是语法错误，会被当场指出来——一个括号里只放一种语法
- 名字以字母开头，可含字母、数字、`_`、`-`、`.`
- 同一个插件在一张谱面里只能声明一次
- 声明是**许可**也是**要求**：没声明的插件不加载，写了个没装的名字会报「没有安装」，版本不够会报「要的是 X，装的是 Y」
- `.wmb` 从 v13 起记下这份清单，播放器据此知道该加载谁

插件能扩展的东西按种类分名：`shape.*`（参数化轮廓）、`statement.*`（自己的语句）、`track.*`（自己的运动轨迹）、`function.*`（自己的缓动曲线），这四个内核真的会派发；`style.*`（效果层）、`template.*`（对象模板）、`render.*`（只负责画）这一版**不收**——见下面的"没有派发通道的种类"。名字按种类隔开，所以 `shape.star` 与 `style.star` 互不干扰。

已经能用的四类：

- `shape.*`：`charts\demo\plugin-star.wmc` 里的 `type: pentagram` 来自内置插件 `star-pack`；`star` / `ngon` / `arrow` / `cross` 来自外置插件 `basic-shapes`。程序里没有这些名字，谱面声明后它们才存在。
- `statement.*`：插件自己的动词。`charts\demo\plugin-syntax.wmc` 里的一行 `basicRow(index: 10, object: 20, …)` 会被插件换成八行 `createShape` / `createObject`，之后动画、编译、`.wmb` 全都不用知道有插件这回事。
- `track.*`：插件自己写轨迹。`charts\demo\plugin-path.wmc` 里的 `bezierMove(t1, t2, x0, y0, …)` 来自外置插件 `path-move`。

  插件交出的是一串**数字**（两个时间 + 2~4 对控制点），内核把它当成一条 `movePosition` 处理：`CoordUnits`、`<reference=N>`、`<transform:(A,B)>`、`=[group:N]` 全都照旧，然后按内核自己的 `stepMs` 铺进 `.wmb`。播放器一行都不用改——落点是它本来就会读的那张 move 表。

  所以插件拿到的是一整套**现成的公共设施**：坐标系、计时器、操作组、采样精度。它不必也不该自己造一套——这正是这些能力留在内核里的理由。操作组尤其如此：它是可组合的（区间、缓动、包含多条轨迹），插件交出的曲线挂上 `=[group:2]` 就和手写的轨迹一样被整体缩放和一齐起落。缓动本身则**不在**核心里了——它现在是一条 `function.*` 扩展点，由插件供曲线、内核负责采样（见下面第四类）。

  需要这条通道的理由很具体：`animateParameter` 是**过点**的两端直线，把一条贝塞尔拆成若干条它，曲线形状就变了，不再是一条曲线。所以曲线运动不能靠"化归成语句"，只能让插件直接交轨迹。

  插件若需要知道采样精度（比如自己铺采样行），向内核要：`WmRequest::stepMs`。读得到，改不了——精度是内核的。

  `track.*` 和 `movePosition` 吃同一套坐标系写法，两种都能用（尖括号都在行首）：

  ```
  <window=(0), transform=(screen, window(2))>
  bezierMove(…)

  <transform:(screen, window(1))>{ bezierMove(…) }~>{ bezierMove(…) }
  ```

  两块写法里 A 块按第一个坐标系读、B 块按第二个读，中间按 `overlay` 过渡；插件对此一无所知，它只管交数字。一条硬规矩：坐标原点不能是这条轨迹**自己正在动的窗口**（窗口在哪由曲线决定，"相对自己"没有答案），写错会当场报错——这跟手写 `movePosition` 是同一条限制。示例见 `charts\demo\plugin-transform.wmc`。
- `function.*`：插件自己的缓动曲线，喂给 `tangent` 的 `mod:`。所有缓动都住在这里：外置插件 `easings` 提供 `sine` / `cubic` / `back` / `elastic` / `bounce` … 全套（含 `-in` / `-out` / `inout` 与 `transform` 家族），内核自己只认 `linear`（和它的同义写法 `none`）。

  曲线是**纯函数**：`double f(void* user, double u)`，`u` 是组内时间进度 0→1，返回值是动画进度，可以小于 0 或大于 1（`back` / `elastic` 的过冲就是这样实现的）。内核负责采样，所以播放器不需要插件，`.wmb` 里存的仍是采样好的矩形——**这是唯一一个不写进 `.wmb` 的扩展点**，也是唯一一个 table 档可以完全无视的。

  代价是曲线名要声明：`#plugin easings(1.0)` 之后 `mod: cubic-out` 才认得出来。拼错或没声明时，报错会分清楚是"内核只有 linear"还是"这个曲线由插件 X 提供，先 `#plugin X`"。

规则是"谁提供功能，谁负责完备"：

- 每个扩展点都必须提供 `expand`（编译期烘焙），把结果写成内核认识的东西：形状写成路径命令，语句写成谱面文本；`render` 只是程序模式下的绘制钩子，不能代替烘焙。唯一的例外是 `function.*`——曲线本身就是完备的，内核自己会采样
- 语句类扩展点交回的是**谱面文本**（一行一条），内核原地替换那条语句再照常解析；交回空文本是一个错误，不是"什么都不做"
- 插件画不出东西、报错或返回空结果时，编译会失败并转述插件自己的话，绝不静默降级
- 内核不为插件补课：它只负责忠实搬运，不替插件猜几何、平滑轮廓或修正参数

### 没有派发通道的种类

`style` / `template` / `render` 在契约里占着名字，但这一版内核没有对应的调用点。装了这样的插件，注册会**失败并说明原因**，而不是被接受之后永远不被调用——一个收了却兑现不了的承诺，比直接说不更糟。`template` 尤其明确：模板是**编译层**的东西（按模板复制出一个新对象，不是引用），由内核在解析 `createObject` 时展开，插件不能加。等内核真的有了特效层，再放开那些。

插件也可以扩展 `.wmb` 本身：烘焙时用 `emit_chunk` 交一段自己的字节，内核原样存进 `.wmb`（v14 起）、不解释内容。**代价是必须同时写播放端**——插件要提供 `read_chunk` 把那段字节读回来并校验。少了这一半，任何带该数据块的文件都会在打开时被拒绝，而不是带着一个空洞开始播放：

- 文件里的数据块没人认领 → 拒绝
- 装了插件但它读不懂自己的数据（版本不同、长度不对）→ 拒绝
- `.wmb` 清单里的插件没装、或版号不满足 → 拒绝

对写插件的人：契约在 `include\wmove_plugin.h`，是纯 C 的，不依赖任何 C++ 类型；方便工具（参数读取、多边形、语句文本、参数拆分）在 `include\wmove_plugin_util.h`，header-only、零链接依赖。三个现成的例子：内置的 `src\builtin_plugins.cpp`（`shape.pentagram`，会顺手写一块自己的数据并在加载时校验）、外置插件 `plugins\basic-shapes\basic_shapes.cpp`（四个形状 + 一条语句）、`plugins\path-move\path_move.cpp`（贝塞尔轨迹），以及纯函数形态的 `plugins\easings\easings.cpp`（53 条曲线名共用十几个函数）。

### 插件是 DLL，装在哪里

插件是真正的动态库，不是编译进程序的东西：

- 安装目录是 `<exe 所在目录>\plugins`，安装单是同目录的 `plugins.txt`，一行一个 `名字 = 文件.dll`，`//` 开头是注释
- 装好不等于启用：DLL 会被载入（`LoadLibraryExW`，搜索路径只含它自己的目录和 System32，不搜当前目录和 PATH），但里面的东西要等谱面写 `#plugin` 才够得着
- 安装单里的名字和 DLL 自称的名字不一致时拒绝注册，防止拿错文件
- 一个装坏了的插件不会让程序崩：`--plugins` 会把它列在"加载问题"里，而不用它的谱面照常播放
- `--plugins` 打印安装目录、已装插件、每个插件提供的扩展点，以及加载过程中的问题

改了插件要重编 DLL 重新拷贝，改的是契约（`wmove_plugin.h` 里的 `WMOVE_PLUGIN_ABI`）则版号会变，旧 DLL 会被拒绝而不是被误调用。

---

## 2. 头部指令

| 指令 | 取值 | 默认 | 含义 |
| --- | --- | --- | --- |
| `Target:` | 窗口标题（部分匹配）或进程名 | 无 | 要控制的窗口；不写就在面板上点"选窗口" |
| `Units:` | `ms` / `beat` | `ms` | 谱面里时间数字的默认单位；单个值可以用 `ms` / `s` / `m` / `bt` 覆盖（见 2.1） |
| `CoordUnits:` | `px` / `percent` | `px` | 坐标与宽高的默认单位；单个值可以用 `px` / `pt` 覆盖 |
| `BPM:` | 正数 | 无 | `beat` 谱面的基准，一拍 = `60000/BPM` 毫秒 |
| `AudioOffset:` | 毫秒 | `0` | 整体时间偏移，正数=推迟播放 |
| `Loop:` | `0` / `1` | `0` | 播完是否从头再来 |
| `Duration:` | 毫秒或拍（跟随 `Units`，也可直接写 `8s` / `4000ms` / `16bt`） | 谱面最后一条语句的终点 | 总时长 |

`Units` 与 `CoordUnits` 是**互相独立**的两件事：时间用拍不代表坐标也用比例。比例坐标说的是"虚拟桌面上的百分比"：`x=0.5, y=0.5` 就是屏幕正中，`w=0.25` 是四分之一屏宽。

### 2.1 局部单位：每个数字都能自己带单位

全局单位只是默认值。任何时间或坐标数字后面都可以直接跟一个后缀，只覆盖这一个值：

| 后缀 | 含义 | 换算 |
| --- | --- | --- |
| `ms` | 毫秒 | 原值 |
| `s` | 秒 | `1s = 1000ms` |
| `m` | 分钟 | `1m = 60000ms` |
| `bt` | 拍 | 按 `BPM` 换算，`1bt = 60000/BPM` 毫秒 |
| `px` | 像素 | 原值 |
| `pt` | 比例（percent） | `0.5pt` = 50%，也接受 `pct` / `percent` / `%` |

写法是数字紧贴后缀，中间可以有空格，大小写不敏感：`500ms`、`2s`、`1.5m`、`4bt`、`100px`、`0.5pt`。没写后缀才跟随 `Units` / `CoordUnits`。

```text
Units:beat
BPM:120
CoordUnits:percent
Duration:8s
createWindow(index: 0, x: 96px, y: 0.22, width: 640px, height: 240px, layer: 0)
movePosition(0ms, 2s, 0.05, 0.22, 0.35, 0.22)=[group:1, 0bt, 4bt]
```

上例里 `8s` 是 8 秒，`96px` 是 96 像素，`0ms..2s` 是毫秒/秒；没带后缀的 `0.22` 仍按 `percent`，`0bt..4bt` 在 BPM=120 时是 0..2000 毫秒。

几条规定：

* 单位由**数字所在的位置**决定：`ms/s/m/bt` 只能写在时间槽（`Duration`、`AudioOffset`、`createClock` 的 `start/duration`、动作的 `t1/t2`、`showObject` 时间、组区间 `t1/t2`），`px/pt` 只能写在坐标槽（`x/y/width/height`、`position/size`、动作坐标、`animateParameter` 的几何值）。写错会报错。
* `AudioOffset:` 即使谱面是 `Units:beat`，不带单位的数字仍按毫秒算；要写秒就写 `2s`。
* 比例 `pt` 始终相对**虚拟桌面**：percent 谱面里 `100px` 会换算成 `100/屏宽`；px 谱面里 `0.5pt` 会换算成半个屏宽。只有 `space: view` 的对象的 `pt` 是相对显示窗口客户区。
* `space: view` 的对象允许 `x/y/width/height` 各用各的单位，例如 `position: (32px, 0.1pt), size: (480px, 0.12pt)`；但它的动画 `from/to` 必须和该字段已有的单位一致，`px` 与 `pt` 不能直接插值。
* `overlay` / `offset` / `layer` / `bpm` / `index` 这类无量纲参数不接受单位后缀。
* 组区间的 `bt` 会在读完 `BPM` 后再换算，因此可以写在谱面前部，不受标记出现顺序影响。

---

## 3. 位置：`movePosition(t1, t2, 点…)`

```
movePosition(t1, t2, x0, y0, x1, y1)            // 两个点 = 直线
movePosition(t1, t2, x0,y0, cx,cy, x1,y1)       // 三个点 = 二次贝塞尔
movePosition(t1, t2, x0,y0, c1x,c1y, c2x,c2y, x1,y1)   // 四个点 = 三次贝塞尔
```

- `t1`/`t2` 是这条动画的起止时间，`t2 > t1`
- 后面的点按顺序构成一条 **贝塞尔曲线**（de Casteljau 通用算法，点数不限于 2/3/4，更多点就是更高阶）
- 语义是"窗口**中心**沿这条曲线走"：`u` 随时间从 0 线性推进到 1，`u` 处的曲线点就是窗口中心
- 曲线端点之外的中间控制点不经过本身，只是牵引形状
- 区间结束之后窗口停在**最后一个点**上，直到下一条动作为止
- 第一条 `movePosition` 开始之前窗口**完全不动**（不会被提前挪走）

---

## 4. 尺寸：`controlSize(t1, t2, w0, h0, w1, h1)`

- 固定 6 个参数：时间区间 + 起始宽高 + 结束宽高
- 区间内按比例从 `w0,h0` 变到 `w1,h1`，区间之后保持 `w1,h1`
- 尺寸和位置是**两条独立轨道**：没写 `controlSize` 的谱面绝不会改窗口大小；只写 `controlSize` 的谱面窗口原地变大变小
- 尺寸默认走线性；想要缓动就把它打包进组，用 `tangent` 调（见第 8 节）

---

## 4.1 位置 + 尺寸一起：`controlState(t1, t2, position: (…), size: (…))`

`controlState` 是语法糖：把一条 `movePosition` 和一条 `controlSize` 合成一句，**两条轨道共用同一个时间区间**，天然同步起停。

```
controlState(0, 400,
    position: (0.2, 0.3, 0.8, 0.6),
    size: (0.2, 0.2, 0.5, 0.4))

controlState(0, 400,
    position: (0.2, 0.3, 0.5, 0.2, 0.8, 0.6),   // 三个点照样是二次贝塞尔
    size: (0.2, 0.2, 0.5, 0.4))=[group:1, 0, 400]
```

- 前两个参数仍是起止时间，后面用 `position:` 和 `size:` 指明要控制哪些元素，圆括号里写数值
- `position: (x0, y0, x1, y1 [, …])`：语义完全等同 `movePosition` 的点列表，偶数个，至少两组
- `size: (w0, h0, w1, h1)`：语义完全等同 `controlSize` 的两组宽高
- 两项**至少给一项**；只写 `size:` 就是"只改尺寸"，只写 `position:` 就是"只改位置"
- 生成出来的仍然是一段 move 和一段 size，所以 `--check` 的 `moves` / `sizes` 计数各 +1，段表里也是两行
- 组标记照写：`=[group:N]` 或 `=[group:N, t1, t2]`，两段都进这个组，`tangent` 一次就同时管住位置和尺寸
- 不认识的关键字（比如 `rotation:`）会报错，目前只有 `position` / `size`（别名 `pos` / `move`、`controlsize`）

---

## 4.2 通用参数动画：`animateParameter`

一个入口管所有可动的参数：**时间区间 + 操控对象 + 参数名 + 初末值**。

```
animateParameter(0, 800, object: window(0), parameter: x, value: (0.20, 0.80))
animateParameter(800, 1600, object: window(0), parameter: y, value: (0.20, 0.70))
animateParameter(0, 2000, object: window(2), parameter: width, value: (0.25, 0.10))
animateParameter(0, 2000, object: window(1, 3), parameter: height, value: (0.20, 0.30))
animateParameter(0, 2000, object: clock(2), parameter: bpm, value: (120, 300))
animateParameter(0, 2000, object: obj(5), parameter: x, value: (0.10, 0.60))    显示对象的 x
```

**点路径写法**：编号像数组一样写进方括号，路径里的最后一段是参数名。

```
parameter: window[0].x
parameter: window[2].width
parameter: object[1].x
parameter: object[1].scale
parameter: object[1].degree
parameter: object[1].transparent
parameter: object[1].shape.width
parameter: object.shape.radius                 配合 object: object[1] / obj(1)
parameter: clock[2].bpm
```

| 键 | 别名 | 说明 |
| --- | --- | --- |
| 第 1、2 个位置参数 | — | 时间区间 `t1, t2`，`t2 > t1`，相对所在计时器 |
| `object` | `obj` | **操控对象**：`window(N)`（也可以 `window(1, 2)` 一次给多个）、`clock(N)`、`obj(N)`（`createObject` 的对象），三选一；也接受数组写法 `window[0]` / `object[1]` / `clock[2]` |
| `parameter` | `param` / `prop` | **被控参数**：简单名 `x` / `y` / `width` / `height` / `bpm`（别名 `left` / `top` / `w` / `h` / `speed`），或带编号的点路径 `window[0].x` / `object[1].shape.radius` |
| `value` | — | 初末值 `(初值, 末值)`；也可以拆成 `from: a, to: b` |

规则：

- `object: window(N)` 的 `N` 是 `createWindow` 声明的编号；**主窗口就是 0 号**，同样要先声明初始状态
- `object: clock(N)` 只能配 `parameter: bpm`，并且要写在顶层（不能挂在 `<clock=N>` 里）；主计时器 0 是基准，不能改
- `object: obj(N)` 改对象，值默认按对象该字段的单位（percent 就写比例），也能带 `px` / `pt` 覆盖；不能配 `bpm`；详见 5.6
- 路径里写了 `[N]` 就已经指定了目标，此时不能再写 `object:` / `window:` / `clock:`；路径只写 `object.shape.radius` 这类不带编号的形式时，才靠 `object: object[N]` / `obj(N)` 选对象
- 窗口参数里 `x` / `y` 是**窗口中心**（按 `CoordUnits`），`width` / `height` 是尺寸，都要大于 0
- **x 和 y 各自独立**：只动 x 时 y 保持窗口当前位置，只动 y 时 x 保持不变
- 参数只在区间内生效，区间外「不说话」——窗口停在那儿，交给别的语句（`movePosition` 等）接管
- 可以带 `=[group:N]`：这个参数动画作为操作组成员，和其他成员共用组的时间轴与缓动
- 同一个窗口（或同一个对象）的同一个参数，在同一计时器里**不能有重叠的区间**（会报错并指出行号）
- 采样按窗口分开进行：每条语句只对 `window=(…)` 里点到的窗口说话，所以不同窗口可以有各自的时间轴
- 颜色编号、文字颜色、`shape.kind` 这类枚举或资源引用不能插值；`text` 也不是连续数值

**简写**（`object` / `parameter` 都省略时，用参数名直接带初末值）：

```
animateParameter(0, 500, x: (0.2, 0.8))                      等价于 window(0) 的 x
animateParameter(0, 500, window: (2), width: (0.2, 0.6))      旧写法，仍然支持
animateParameter(0, 500, clock: 2, bpm: (120, 360))          旧写法，仍然支持
```

简写里的 `window` / `clock` 与 `object` 不能混用；`parameter: x` 与 `x: (…)` 也不能混用（两者同时出现会报错）。

**多参数**：`parameter:` 写成多元组，`value:` 写成两段多元组，一条语句驱动好几条通道：

```
animateParameter(0, 900, object: obj(1),
                 parameter: (object.x, object.y, object.scale, object.transparent),
                 value: ((0.10, 0.10, 0.50, 0.00), (0.60, 0.45, 1.40, 1.00)))
```

- 它和「一条通道一行」**完全等价**：内核在派发前就把它拆成每条通道一条普通语句，时间、目标、作用域、单位逐字沿用，所以后面的重叠检查、缓动、编译、`.wmb` 都不知道有元组这回事
- 通道数必须和两段值的个数一一对应；`value:` 必须正好两段
- 每条通道保留自己写的单位后缀（`10px`、`20%`），但字段仍然只接受对象/窗口声明时用的那套单位
- `object.shape`（整体轮廓变形）不能进多元组：它要两端轮廓而不是两个数字，请单独写一条
- 单通道写法（`parameter: object.x, value: (0.1, 0.5)`）继续有效；元组里的通道本身不受限，`window[0].x`、`object[1].shape.width` 这类点路径照样能写
- 元组跨越换行也没问题，和普通语句一样可以换行续写

---

## 5. 窗口声明：`createWindow(index: N, x: …, y: …, width: …, height: …, layer: …, anchor: …)`

一个谱面现在是「一组窗口」而不是单个窗口。用 `createWindow` 声明它要驱动的窗口，每条声明给一个编号、一组初始位置/尺寸，以及必填的图层：

```
createWindow(index: 1, x: 0.10, y: 0.10, width: 0.30, height: 0.20, layer: 1.0)
createWindow(index: 2, x: 0.55, y: 0.60, width: 0.20, height: 0.15, layer: 1.0)
createWindow(index: 3, x: 0.20, y: 0.45, width: 0.25, height: 0.25, layer: 0.5)
```

- `index` 取 0~255，谱面内唯一
- **`0` 号就是 `Target:` 那个主窗口**，它被当成一条普通的 `createWindow`：写 `createWindow(index: 0, …)` 就表态了它的初始位置/尺寸/图层，播放开始时窗口会先被摆到这个状态；不写则沿用窗口当前的状态（但用 `animateParameter` 驱动它时必须写）
- `x` / `y` 是初始左上角（按 `CoordUnits` 解释，百分比就是虚拟桌面的 0~1）
- `width` / `height` 是初始尺寸（同样按 `CoordUnits`），必须大于 0
- `anchor` 可选，是这个窗口被 `reference=N` / `(window,N)` 参考时的**锚点**：默认 `center`（窗口中心，老行为），可写 `top-left`、`top`、`bottom`、`left`、`right`、`top-right`、`bottom-left`、`bottom-right`，或比例对 `(0.25, 0.75)`
- `anchor` 只改「参考原点」，不改 `x` / `y` 的初始左上角含义，也不改 `movePosition` 曲线点的中心含义；`screen` / `window(-1)` 永远固定左上角，没有 `anchor`
- `layer` **必须写**，是浮点数，相当于 z 轴：**layer 大的画在上面；layer 相同的，index 小的在上面**
- `layer` 可以负数、可以小数（例如 `1.5` 插在 1 和 2 之间）
- **播放时这套层级会真的作用到桌面上**：每次开始播放（以及绑定的窗口集合变化时）程序把这一批真实窗口按 `(layer 升序, 同层 index 降序)` 从下往上排好，靠 `SetWindowPos` 串成一条链，于是 layer 高的盖住 layer 低的、同层里编号小的盖住编号大的
- 操作面板始终留在这条链的**上方**（程序把链的顶端插在面板窗口之下），所以窗口动画再大也不会把面板盖住
- 别扭的是窗口本身的 `WS_EX_TOPMOST`：置顶窗口单独排一条链（保持置顶带内的顺序），所以它一定在所有普通窗口之上，`layer` 管不到它。想让分层生效就别把参与动画的窗口设成置顶
- 顺序只在开始播放和窗口集合变化时重排：期间如果用户点了别的窗口把它提到最前，程序不会每帧去抢，直到下次播放/重绑
- `createWindow` 只做声明＋登记，不指定真实窗口；真实窗口用 `bindWindow` 绑定（见 5.2），没绑上的窗口就是**空窗口**
- 给 `index: 0` 声明一次也可以，用来给主窗口定初值/图层；不声明就当作「本来就是那个 `Target:` 窗口」
- 不能挂在 `<clock=N>` / `<window=(…)>` 上，也不能带 `=[group:N]`
- 同一个 `index` 声明两次会报错，并指出前一次的行号

---

## 5.1 动作打向哪些窗口：`<clock=N, window=(A, B, …)>`

`<clock=N>` 原本只管计时器。现在尖括号里可以再加一个 `window=(…)`，表示「接下来的操作针对这些窗口」：

```
<clock=0, window=(1, 2)>
movePosition(0, 2000, 0.1, 0.1, 0.5, 0.5)     // 1 号和 2 号窗口一起动

<window=(2)>{                                 // 只写 window 也可以，时钟默认为 0
movePosition(0, 1000, 0.2, 0.2, 0.6, 0.6)
controlSize(0, 1000, 0.2, 0.2, 0.3, 0.3)
}

<window=(1)>{                                 // 块可以嵌套，内侧继承外侧
movePosition(0, 500, 0.1, 0.1, 0.4, 0.4)
<window=(2)>{                             // 内侧写了 window，就只打 2 号
controlSize(500, 1000, 0.2, 0.2, 0.4, 0.3)
}
}

controlSize(0, 500, 0.3, 0.3, 0.5, 0.5)       // 什么都不写 → 默认窗口 0
```

规则：

- 尖括号里用逗号分隔多个键，键名和值之间用 `=` 或 `:` 都行；
  尖括号里还可以写 `transform` / `overlay` / `offset` / `group`（见 5.3.1、5.7）。`reference`（别名 `ref`）的值可以是 0~255 的窗口编号，也可以是 `screen` / `-1`（见 5.3）
- `window=(…)` 里写 `index`，逗号分隔；每一项是 0~255 的整数，`0` 是主窗口，其余必须声明过（0 号被 `animateParameter` 直接点名时要先声明它的初始状态）
- **作用域只到「下一条语句」或「下一个块」**：单条语句写法管下一行语句，`<…>{` 写法管到配对的 `}`
- 优先级：语句自己那行的标记 > 所在块的标记 > 更外层块的标记 > 默认窗口 `0`
- **不给 `window` 就等于对 `index` 为 `0` 的默认窗口操作**
- 块可以嵌套：内层不写 `clock` / `window` 就继承外层，写了就以内侧为准
- 块里也允许再写一个标记覆盖某几行，例如块头是 `(1, 2)`，块内某行前写 `<window=(2)>` 就只打 2 号
- 句法糖 `controlState` 展开出来的两条动作，共享同一个窗口列表
- `createWindow` / `createClock` / `adjustClock` / `tangent` 这些声明类语句不能用 `<window=(…)>`，会报错
- 编号必须是已经声明过的窗口（`0` 除外），否则报错并带行号

---

## 5.2 绑定真实窗口：`bindWindow(index: N, target: "标题", match: …)`

`createWindow` 只说「谱面里有这个窗口」，`bindWindow` 才把它接到桌面上真实存在的窗口。程序完整读完 txt 后会先算出**需要几个窗口**（`createWindow` 声明过的、`bindWindow` 绑过的、以及所有排动作里点到的窗口取并集），再逐个找真实窗口：

```
createWindow(index: 0, x: 0.10, y: 0.15, width: 0.20, height: 0.15, layer: 0)
createWindow(index: 1, x: 0.60, y: 0.15, width: 0.20, height: 0.15, layer: 1)

bindWindow(index: 0, target: "无标题 - 记事本")            // 默认「包含」匹配
bindWindow(index: 1, target: "记事本", match: fuzzy)
bindWindow(index: 2, target: "Visual Studio Code", match: exact)   // 标题必须完全一致
```

| 参数 | 别名 | 说明 |
| --- | --- | --- |
| `index:` | `n` / `id` / `number` | 要绑的是哪个谱面窗口，0~255 |
| `target:` | `title` / `name` / `window` | 真实窗口标题，会自动去掉首尾引号和空格；写 `self` 表示**自行生成** |
| `match:` | — | `fuzzy`（默认，标题**包含**这个串即可）/ `exact`（标题必须一字不差） |

### 三种窗口来源：绑定 / 自行生成 / 空

一个 `index` 最终有且只有三种状态：

| 状态 | 怎么得到 | 播放时 |
| --- | --- | --- |
| **绑定** | `bindWindow(index: N, target: "标题")`，或面板「绑定选中…」 | 驱动桌面上那个真实窗口 |
| **自行生成** | `bindWindow(index: N, target: self)`，或面板「自行生成」 | 程序自己开一个深色小窗（标题 `WindowsMove #N`，窗口里画着编号），播放结束自动销毁 |
| **空** | 什么都没写，或面板「解绑选中」 | 动作照常解析、`--check` 通过，但不显示 |

`target: self` 是**无边框、不抢焦点、不进任务栏**的舞台窗，初始位置和大小取 `createWindow` 的声明；它和真窗口一样受 `layer` 层级、倍速、进度条、暂停/继续控制。写 `self`、`own`、`generated`、`自行生成`、`自绘` 都等价，不用加引号（加了也认）。

舞台窗不是一块死板的灰方块：每个编号有自己的主题色（0 青、1 粉、2 琥珀、3 薄荷、4 紫、5 珊瑚、6 蓝、7 黄绿，循环使用），底子是上浅下深的竖向渐变，顶部有一道很淡的主题色辉光、四周一圈主题色描边和四个内嵌角标，中间是**和窗口短边成比例的超大编号**，编号下面一条主题色短横线。窗口被拉大拉小时字号会自己缩放（短边 2/5，限制在 22–160 px），所以缩到 100 px 高也认得出是几号。

```
createWindow(index: 0, x: 0.30, y: 0.35, width: 0.20, height: 0.16, layer: 0)
createWindow(index: 1, x: 0.55, y: 0.35, width: 0.14, height: 0.12, layer: 1)
bindWindow(index: 0, target: self)
bindWindow(index: 1, target: self)
```

好处是不用先开窗口、也不怕窗口标题重名；整份谱面可以「点播放就演」。

规则：

- **一条 `index` 只能绑一次**，重复写会报错并指出前一次的行号
- `index` 越界（不在 0~255）报错
- 只能写在**顶层**：不能挂在 `<clock=N>` / `<window=(…)>` 里，也不能带 `=[group:N]`——绑定和谱面时间轴无关
- 不支持按窗口句柄绑：写 `hwnd:` / `handle:` 会报「只按标题绑定，hwnd 请在操作面板里手动绑」
- 标题匹配到多个窗口时取**第一个**（按标题顺序枚举，通常是最早创建的那个）；想指定具体窗口就用 `match: exact` 或改标题再用面板绑
- 没被绑上的窗口就是**空窗口**：它的 `movePosition` / `controlSize` / `animateParameter` 照常解析、照常用 `--check` 通过，但播放时**完全不动**（不会报错，也不会拿别的窗口顶替）
- 也可以在面板里把某个 `index` **显式解绑**成空窗口（哪怕谱面里写了 `bindWindow`），见 5.2.1
- `match: exact` 时标题要跟窗口标题**完全一致**（含引号内的空格），`fuzzy` 只要包含即可

### 5.2.1 在操作面板里手动绑定 / 自行生成

不想在谱面里写标题（例如窗口标题带变量、或者临时换窗口），或者想**指定哪个编号**去绑时，直接在面板上操作。

面板里有一个下拉列表，逐条列出谱面需要的编号和它当前接到的窗口：

```
0 → MoveTarget
1 → (自行生成)
2 → (空)
```

**绑定**：在下拉列表里选中一行，点「绑定选中…」，屏幕会蒙一层半透明遮罩，用鼠标点一下目标窗口松手，这个编号就接到它了。右键或 Esc 取消。

**自行生成**：选中一行，点「自行生成」，这个编号改由播放器自己开窗来演；列表里显示 `(自行生成)`，点「播放」就出现一个带编号的深色小窗。适合演示、录屏，或者手上没有合适的窗口可绑的时候。

**解绑**：选中一行，点「解绑选中」，这个编号立刻变成 `(空)`——也就是**空窗口**。空窗口的 `movePosition` / `controlSize` / `animateParameter` 仍然会被正常解析（`--check` 一样通过），只是播放时不会作用到任何真实窗口。解绑会覆盖谱面里的 `bindWindow`，想接回来就再绑一次。

优先级：**面板上的解绑 > 面板上的自行生成 > 面板上的手动绑定 > 谱面里的 `bindWindow`（含 `target: self`）> `Target:` 头（只对 0 号生效）> 空窗口**。面板上的设置（绑定、自行生成、解绑）在重新载入谱面时会清空（回归谱面自己写的绑定），需要重新点一次。

信息区还会再显示一行 `绑定：0→MoveTarget 1→(自行生成)`，用于一眼确认整体状态。

开始播放要求**至少有一个窗口可播**（绑上的或自行生成的都算）；一个都没有时会提示「没有任何窗口可播」，绑了但窗口已经关掉会提示「绑定的窗口已经不在」。

---

## 5.3 相对坐标：`<reference=N>` / `<reference=screen>`

尖括号里还可以写 `reference=N`，表示**接下来的坐标都写成「第 N 号窗口的位置 + 一个偏移」**：

```
<window=(1), reference=0>{
    movePosition(0, 4000, -0.10, -0.05, 0.10, 0.05)
    controlSize(0, 4000, 0.12, 0.08, 0.08, 0.06)
}
```

`reference=0` 时，1 号的坐标不再是屏幕上的绝对位置，而是**相对 0 号窗口锚点的偏移**：默认锚点是中心，`(0, 0)` 正好落在 0 号中心，`(0.01, 0)` 就是往右挪 1% 屏宽。0 号自己移动或缩放时，1 号跟着它跑。窗口声明时可以写 `anchor: top-left`，把参考原点改成左上角（见第 5 章）。

`reference=screen` 和 `reference=-1` 完全等价，表示**虚拟屏幕左上角**，不加任何窗口偏移；这就是原来的绝对坐标，可以拿来在一堆相对语句里显式回到屏幕。

**怎么算**：

| 写法 | 含义 |
| --- | --- |
| `reference=0` 的 `(0, 0)` | 参考窗口此刻的锚点（默认中心） |
| `reference=screen` / `-1` 的 `(0, 0)` | 虚拟屏幕左上角，和绝对坐标一致 |
| `percent` 的 `(0.1, -0.05)` | 往右 10% 屏宽、往上 5% 屏高的偏移 |
| `px` 的 `(100, 50)` | 往右下 100 / 50 像素的偏移 |
| 偏移可以正负任意 | 超出屏幕或被参考窗口挡住都无所谓，只是位置 |

- 偏移量的单位**默认跟 `CoordUnits` 一致**：percent 就是屏幕宽高的比例（不是参考窗口的比例），px 就是像素；单个数字可以写 `100px` / `0.5pt` 覆盖全局（见 2.1）
- 参考的是参考窗口的**锚点**：默认是中心（`movePosition` / `animateParameter` 的 x/y 本来就是中心坐标）；`createWindow(..., anchor: top-left)` 后改成左上角
- `reference=screen` / `-1` 没有窗口偏移，锚点固定是虚拟屏左上角
- **尺寸不受参考影响**：`controlSize`、`animateParameter` 的 width / height 仍然是绝对值，参考只改位置
- 参考窗口的位置是**按当前时刻实时取的**：参考窗口自己在动、在缩放，被参考的窗口就跟着动；参考链最多 8 层，可以 A 参考 B、B 参考 C
- `createWindow` 的初始状态与 `reference` 无关，永远是绝对坐标
- 组（`=[group:N]`）与缓动照常作用在偏移曲线上

规则：

- 键名 `reference` 的别名是 `ref`
- 作用域和 `clock` / `window` 完全一样：单条语句形式管下一行，`<…>{` 形式管整块，块可以嵌套，内层写了就覆盖外层，不写就继承
- `reference` 只能给**排动作**的语句用（`movePosition` / `controlSize` / `controlState` / `animateParameter`）；写在 `createWindow` / `createClock` / `adjustClock` / `tangent` / `bindWindow` 上会报错
- 被参考的窗口要存在（`0` 号可以直接用，其余要先 `createWindow` 声明）；`screen` / `-1` 不需要声明
- 不能参考自己：`reference=N` 的 N 不能出现在同一条语句的 `window=(…)` 里；只写 `<reference=0>` 又不写 window（默认就是 0 号）也会被拦下。`reference=screen` / `-1` 不受这条限制，它本来就不是某个窗口

坐标偏移本身取负值完全合法，正好用来做环绕：`charts\orbit-demo.txt` 里小窗口绕着大窗口公转、大窗口本身又绕 0 号公转（偏移一路取正负）。普通示例见 `charts\window\reference-demo.txt`：0 号当母窗口慢慢漂，1 号以它的中心为原点在它附近游走，2 号始终待在它右侧 14% 屏宽的位置上下滑。注意 `reference=-1` 不是负号的窗口编号，而是 `screen` 的别名。

### 5.3.1 坐标系：`<transform:(起点, 终点)>`

`reference` 解决的是「相对谁的窗口」，但它和绝对坐标是两套写法，换着用很别扭。尖括号里还可以写 `transform:(A, B)`，把「这段轨迹在哪个坐标系里」直接写清楚：

```
<transform:(screen, screen)>{
    movePosition(0, 4000, 360, 320, 780, 320)
}
<transform:((window,1), (window,1))>{
    movePosition(0, 4000, -120, -40, 0, 0)
}
```

| 坐标系 | 写法 | 原点 |
| --- | --- | --- |
| 屏幕 | `screen` / `window(-1)` | 虚拟屏幕左上角（和原来的绝对坐标一致，锚点固定） |
| 某窗口 | `(window, N)` 或 `window(N)` | 第 N 号窗口此刻的锚点（默认中心，可用 `anchor` 改） |
| 某对象 | `(object, N)` | 第 N 号对象的中心（对象要先 `createObject` 声明） |

- `screen` 和 `window(-1)` 是同一个坐标系，写哪个都一样；它就是 5.1 里 `reference=screen` / `reference=-1` 的 transform 写法。
- **尖括号一律写在行首**，单独一行管下面那条语句，或者接 `{` 管整块：
  ```
  <transform:(screen, window(1))>
  movePosition(0, 1000, 0, 0, 100, 100)
  ```
  写在语句**后面**（`movePosition(...)<transform:(…)>`）已经废弃，会直接报「尖括号要写在行首」——同一个作用域留两种写法，读的人和报错的话都得记两套。
- 括号里的坐标就是**相对这个原点**的偏移；`percent` 谱里偏移是屏幕宽高的比例，`px` 谱里是像素。
- `A` 和 `B` 可以不同：这时原点随时间从 A 的坐标系滑到 B 的坐标系，一条语句就能「从屏幕上飞进某个窗口」。想要固定坐标系就写同一个（`(screen, screen)`）。
- `transform` 和 `reference` **互斥**，一条语句只能选一种。`reference=N` 等价于 `transform:((window,N), (window,N))`，老谱子不用改。
- 只能修饰位置（`movePosition` 的 x/y、`animateParameter` 的 x/y）；尺寸、`controlState`、`adjustClock` 不能带。
- 如果这个块后面用 `}~>{` 再接一块，同样的 `transform=(A,B)` 就变成 5.7 的成对过渡：左块固定用 A、右块固定用 B，不再滑动原点。

---

## 5.4 显示对象：`createObject(...)`

对象像 PowerPoint 里的一个物件：它属于屏幕，不属于任何窗口。`createObject` 只声明它长什么样、放在哪，**什么时候、在哪个窗口露面由 `showObject` 决定**（5.5）；不写 `window` 就不会和某个窗口绑定。

对象的全部参数只有六组，外加 `index` / `window` / `space` 三个顶层键：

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

`index` 必填，全谱唯一（0~65535）。`window` 是可选的老式“默认取景窗”：省略时对象不绑窗口，默认在每个舞台窗里都出现；写了就必须先 `createWindow` 声明。`space` 取 `screen`（默认，屏幕绝对坐标）或 `view`（按正在显示它的窗口客户区排版，需要 `window`）；和 `<transform:(…)>` 二选一。

| 组 | 字段 | 说明 |
| --- | --- | --- |
| `size` | `width`、`height`、`degree`、`scale`、`fixed` | 盒子大小、旋转、缩放；`fixed: true` 时只写一个尺寸就复制给另一个 |
| `position` | `x`、`y`、`layer`、`anchor`、`center` | `x/y` 必填；`layer` 默认 `-1`，和窗口共用层级；`anchor` 默认 `(0, 0)`，`center` 默认 `(0.5, 0.5)` |
| `fill` | `type`、`color`、`path` | `type: none / color / img`；`color` 引用 `createColor` 编号；`img` 用 `path` |
| `border` | `type`、`lineType`、`color`、`thick` | `type: none / line`；`line` 时 `color` 必填；`thick` 默认 `1px`，可写 `px` / `pt` |
| `text` | `content`、`align`、`margin`、`direction`、`font`、`color` | 纯文字对象 `content` 必填 |
| `shape` | `type`、`radius`、`width`、`height` | 填充形状；`width` / `height` 只改形状盒子，在对象框里居中 |

各组的约定：

* **`anchor` 与 `center` 是两件事**。`center` 只是 `scale` / `degree` 的支点（相对对象框，`(0.5,0.5)` 就是正中心）；`anchor` 是对象对外的那一点——`position.x/y` 指的是 **anchor 落在哪**。所以缩放、旋转之后对象会被平移补偿，让 anchor 一直钉在 `position.x/y` 上。
* **`layer`** 决定叠放：数值小的先画、被压在下面；与窗口层级是同一套数。对象通常比窗口低（负数），`window` 本身相当于一个特殊对象，不需要额外说明。同 layer 时按编号升序画，后写的盖在上面。
* `fill: (type: img, path: "images/bg.png")`：相对路径相对**谱面文件所在目录**解析；绝对路径也能用，只是换个机器容易失效。找不到图不会报错——打一行 `[WARN] 图片不存在: <绝对路径>`，这个对象的填充当作空，边框、文字、轮廓照画；`.wmb` 里路径失效同样降级。同一路径只警告一次。
* `border` 的线型：`solid`（实线）、`dashed`（虚线）、`dotted`（点线）、`dash_dot`（点划线）、`dash_dot_dot`（双点划线）。边框沿 `shape` 的轮廓描边，和填充可以同时存在。
* `text.font` 可以简写成字符串 `font: "Microsoft YaHei UI"`，也可以写对象 `font: (family: …, size: …, weight: normal|bold, italic: false)`。`size` 不写就自动适配；`px` 是绝对像素，`pt` 按对象框高度取比例。
* `text.color` 引用 `createColor`；不写时若对象有填充就继承填充色，纯文字默认近白色。`align: left|center|right` 默认 `center`；`margin` 可写 `0`、`(上下, 左右)`、`(上, 右, 下, 左)`；`direction: horizontal|vertical` 默认横排。
* **形状规则**：`rect`（矩形）不接受 `radius`；`round`（圆 / 椭圆）只接受 `radius`，`radius > 0` 时按半径画正圆，没写半径时填满对象框的内接椭圆；`rounded` 的 `radius` 是圆角半径，clamp 到短边一半。`shape.width` / `shape.height` 只对 `rect`、`rounded` 与任意轮廓有效。形状只有填充，没有描边（要描边用 `border`）。任意轮廓（`polygon` / `path` / 生成函数）见 5.4.3。
* `transparent` 已经并进颜色资源（`createColor` 的 `transparent`）与 `border` / `text` 的 `color`，对象上不再单独出现。

几个空间约定：

* 默认是**屏幕绝对坐标**：`percent` 按虚拟屏幕宽高算（`0.5` 就是半屏），`px` 从屏幕左上角起。对象只有一份几何，本身不依赖任何窗口。
* `space: view` 回到「挂在窗口上」的行为：按正在显示它的窗口客户区排版，`percent` 按客户区宽高算；窗口移动、缩放会带着文字走，同一个对象在大窗和小窗里各按自己的比例摆。
* `space: view` 下四个几何字段可以各自带单位，例如 `position: (x: 32px, y: 0.1pt), size: (width: 480px, height: 0.12pt)`：`px` 是客户区像素，`pt` 是客户区比例。它的参数动画必须沿用该字段的单位，不能从 `pt` 插值到 `px`；屏幕坐标对象则允许 `px/pt` 混写，解析时统一折成屏幕坐标。
* 跨窗口渲染：默认屏幕坐标下，`showObject` 列出的每个窗口只是**取景框**，各自裁出屏幕几何里落在自己客户区的那一块。对象比窗口大时，不同窗口会看到同一长句的不同片段；窗口移动不会带着对象走，只有对象自己动才会动。
* 文字在对象框里居中、单行；太长会先缩字号、再省略。有 `shape` 时形状先铺底、文字后画。
* `scale` 是**统一缩放**：宽高按比例乘，锚点与支点按上面的规则补偿；文字字号跟着对象框一起缩放。动画可以把它当 `object[1].scale` 驱动。
* **只有「自行生成」的舞台窗能显示对象**：绑定来的真实窗口属于别的进程，没法往里画，落在它身上的对象会被安静忽略（和空窗口一个待遇）。
* **不写 `showObject` 的对象默认出现在每个舞台窗里**；如果 `createObject` 里写了 `window`，就只待在那个默认取景窗。`window` 只影响默认可见性，不改变屏幕坐标。

窗口里有对象在显示时，舞台窗不再画那个占位的大编号；这一帧没有对象可画时才回到「编号 + 角标」的样子。

### 5.4.1 对象模板

`template` 只允许写模板的扁平参数（`x` / `y` / `width` / `height` / `degree` / `scale` / `content` / `radius` / `color`）；要写六组就放进 `override`：

```
createObject(index: 0, template: rect, x: 0.15, y: 0.15, width: 0.35, height: 0.3, color: 0)
createObject(index: 2, template: round, x: 0.8, y: 0.3, width: 0.1, height: 0.1, color: 1,
          override: (position: (x: 0.7, y: 0.3), size: (width: 0.12, height: 0.12)))
```

内置模板：`rect`（矩形）、`round`（圆 / 椭圆）、`rounded`（圆角矩形，半径 0.1）、`text`（纯文字）。`override` 里用六组写法覆盖模板字段，浅层合并，**override 优先于模板参数**；同一个键既写在模板参数里又写在 `override` 的同一组里，以 `override` 为准。

### 5.4.2 颜色资源：纯色、渐变与 `colorTemplate`

颜色是独立资源，`createColor` 声明，`fill` / `border` / `text` 用编号引用。这样多个对象能共用一套样式。完整示例 `charts\window\object-grouped.txt`。

```
createColor(index: 0, type: pure, rgb: "#1F6FEB", transparent: 0)
createColor(index: 1, type: gradient, gradientType: linear, direction: 90,
         colorGroup((0.0, "#1F1E33", 0), (0.4, "#C2410C", 0), (1.0, "#FFE8A3", 0)))
createColor(index: 2, type: gradient, gradientType: radial, controlPoint: (0.35, 0.35),
         colorGroup((0.0, "#FFFFFF", 0), (1.0, "#1F6FEB", 0.2)))
```

* `index`：颜色编号，全谱唯一（0~65535）。
* `type`：`pure`（纯色）或 `gradient`（渐变）。
* `pure`：`rgb` 写传统十六进制 `"#RRGGBB"`，`transparent` 是十进制 0~1（`0` 不透明、`1` 全透明）。
* `gradient`：`gradientType` 取 `linear` / `radial` / `surround`。
  * `linear` 需要 `direction`（度）：`0` 是从左到右，顺时针为正。
  * `radial` 与 `surround` 用 `controlPoint: (x, y)`，默认 `(0.5, 0.5)`；它相对**被填充形状自己的包围盒**，和对象的 `position.center` 没有关系。`radial` 从中心点向外到最远边界；`surround` 是绕中心一圈的环绕（锥形）渐变。
  * `colorGroup((比例, "#RRGGBB", transparent), …)`：至少两个节点，顺序固定、比例 0~1 严格递增；相邻节点之间按 sRGB 三个通道和 alpha 线性插值。`surround` 首尾建议同色，否则接缝会有一道硬边。
* `transparent` 沿用项目语义：`0` 不透明、`1` 全透明；内部 alpha 是 `round(255 × (1 - transparent))`。它和对象里引用它的 `fill` / `border` / `text` 共用同一个颜色，改一处三处都变。

**`colorTemplate`** 是一组预制颜色，写法和对象模板一样，只允许模板参数，改默认用 `override`：

```
createColor(index: 3, colorTemplate: sunset)
createColor(index: 4, colorTemplate: pure_red, override: (transparent: 0.2))
```

| 预设 | 内容 |
| --- | --- |
| `pure_white` / `pure_black` / `pure_gray` | `#FFFFFF` / `#000000` / `#808080`，transparent 0 |
| `pure_blue` / `pure_red` | `#1F6FEB` / `#E5484D`，transparent 0 |
| `sunset` | linear 90°，`#1F1E33` → `#C2410C` → `#F59E0B` → `#FFE8A3` |
| `ocean` | linear 90°，`#031E49` → `#0B6E99` → `#4CC9F0` → `#D6F7FF` |
| `mono` | linear 90°，`#111111` → `#777777` → `#FFFFFF` |
| `rainbow` | surround，红橙黄绿蓝紫各 1/6，首尾都是 `#FF3B30` |

### 5.4.3 任意形状：顶点表、路径命令、生成函数

`rect` / `round` / `rounded` 之外的形状都叫「任意轮廓」。写法和 `rect` 一样可以出现在三个地方：`createShape` 声明、库里的 `#define`、对象里行内的 `shape: (…)`。

```
# 1) 顶点表：闭合多边形
createShape(index: 0, type: polygon, points: ((0.08, 0.96), (0.5, 0.06), (0.92, 0.96)))

# 2) 路径命令流：第二个 M 开一个子路径，就是挖洞
createShape(index: 1, type: path,
    path: "M0.5,0.04 L0.96,0.5 L0.5,0.96 L0.04,0.5 Z M0.5,0.32 L0.68,0.5 L0.5,0.68 L0.32,0.5 Z")

# 3) 生成函数：参数由谱面写，几何由插件算
createShape(index: 2, type: star, points: 5, inner: 0.42)
createShape(index: 3, type: ngon, sides: 6)
```

坐标一律是**形状盒子的比例**：`(0, 0)` 是盒子左上角、`(1, 1)` 是右下角。所以同一个形状换个尺寸、或者对 `size` / `object[1].scale` 做动画，轮廓会跟着一起伸缩，不用改形状本身。

`points` 写成 `((x,y), (x,y), …)`，至少 3 个点，自动闭合。`path` 写 SVG 风格的命令串：

| 命令 | 参数 | 含义 |
| --- | --- | --- |
| `M` / `m` | `x y` | 移动到（`m` 是相对上一个点的增量） |
| `L` / `l` | `x y` | 直线到 |
| `H` / `h`、`V` / `v` | `x` / `y` | 水平 / 垂直直线到 |
| `Q` / `q` | `cx cy x y` | 二次贝塞尔 |
| `C` / `c` | `c1x c1y c2x c2y x y` | 三次贝塞尔 |
| `Z` / `z` | — | 闭合当前子路径 |

* 必须从 `M` 开始；数字之间用空格或逗号都行，命令可以省略重复（`M0,0 1,0 1,1` 等于 `M0,0 L1,0 L1,1`）。
* 多个 `M` 就是多个子路径。首个子路径是外形，后面的子路径默认**挖洞**（填充规则是 GDI+ 的 alternate），所以「圆环」「字母 O」这类空心形状直接写两条子路径即可。
* 贝塞尔是原生支持的，不会被折线近似。
* 报错会指到具体字符位置，例如 `path 必须以 M 开头（第 1 个字符）`。

**生成函数**把参数换成几何。下面四个由外置插件 `basic-shapes` 提供，谱面最前面要写 `#plugin basic-shapes(1.0+)`：

| 类型 | 参数 | 形状 |
| --- | --- | --- |
| `star` | `points`（尖角数，默认 5）、`inner`（内半径比例，默认 0.38）、`start`（起始转角，0 = 尖角朝上） | 星形 |
| `ngon` | `sides`（边数，默认 6）、`rotate` | 正多边形 |
| `arrow` | `shaft`（杆高比例，默认 0.45）、`head`（箭头长比例，默认 0.36） | 朝右的箭头 |
| `cross` | `arm`（臂宽比例，默认 0.34） | 十字 |

生成函数是**插件**：`src\shapegen.cpp` 只有注册与调用，这四个名字本身在 `plugins\basic-shapes\basic_shapes.cpp` 里。写一个新的形状只要在自己的插件里加一条 `WM_ENTRY_SHAPE` 并导出 `wmove_plugin_register`，内核一行都不用改：

```cpp
// plugins\my-shapes\my_shapes.cpp
int Gear(void*, const WmRequest* req, const WmSink* sink, WmError* err) {
    /* 读参数，算几何，sink->move_to / line_to / close_path */
    return 1;
}
const WmEntry kEntries[] = { { L"gear", WM_ENTRY_SHAPE, nullptr, &Gear, nullptr } };
```

参数名和取值范围由插件自己决定（`wmove_plugin_util.h` 提供 `TryCount` / `TryFraction` / `Polygon` 这些便利）；谱面用了没声明的插件形状，报错会点名是哪个插件提供的。把 `basic-shapes` 从安装单里删掉，`star` 等形状就从这个语言的词表里消失。

**内部只有一种表示**：三种写法都编译成同一张路径表（`M/L/Q/C/Z` + 三点坐标），`.wmb` 里也只存这一份；同一个 `createShape` 被多个对象引用时，对象只记形状编号。所以填充、渐变、`border` 描边、`fill.type: img` 的裁剪、缩放动画对三种写法是完全一致的。

**生成函数的参数可以动画（v12）**：几何是参数的函数，那就让参数动起来。

```
createShape(index: 2, type: star, points: 5, inner: 0.42)
createObject(index: 1, shape: 2, size: (width: 0.22, height: 0.22),
          position: (x: 0.06, y: 0.1), fill: (color: 1))

animateParameter(0, 1200, object: obj(1), parameter: object.shape.inner, value: (0.42, 0.10))
```

* 参数名就是生成函数自己的名字（`inner` / `shaft` / `head` / `arm` / `points` / `sides` / `start` / `rotate`）。写错会被挡下来：`生成函数 star 没用到参数 “innr”`——编译器拿一个试探值重建一次轮廓，轮廓没变就说明这个名字生成函数根本没读过。
* **小数 = 连续参数，整数 = 离散参数**：`inner: 0.42` 这类小数在动画里连续插值；`points: 5`、`sides: 6` 这种写成整数的按整数取整，动画时一档一档跳——半个五角星不是形状。两类参数在 `.wmb` 里都变成轨道关键帧。
* 只对**生成函数**形状有效：`path` / `points` 的顶点是手写坐标，没有可插值的参数；而且这个形状必须只被一个对象引用（共用一份 `createShape` 时改参数会连累别的对象，编译器会让你另开一份）。
* 参数只在区间内生效，区间结束时回到谱面写的值，所以起止值最好接得上，否则会看到一下回弹——这是谱面语义，两种播放模式回弹的时机完全一致。
* 播放：program 档每帧重新调一次生成函数；table 档读编译期烘好的轨道（同拓扑的关键帧之间逐点插值，拓扑变了就停在上一档，起止边界按精确时间阶跃），播放期不碰插件。`--diff` 现在连轮廓一起比对，`--selftest` 有一条 `shape track` 守着它。
* 完整示例 `charts\demo\shape-morph.wmc`：六种形状同时变形，含离散的边数与尖数。

### 5.4.4 整个形状当作一个参数：`object.shape`（v14）

`parameter: object.shape` 是「整个形状」这一组参数，`value:` 的两端各写一个形状，中间就是两者之间的变形。`identity` 表示**执行到这一句那一刻对象的形状**：这一句之前有变形、且正好走到它的起点，就接住那一段的终点；之前没有变形在跑，才回落到 `createObject` 里 `shape: N` 那一份。

```
createShape(index: 0, type: star, points: 5, inner: 0.42)
createObject(index: 1, shape: 0, size: (width: 0.24, height: 0.683),
          position: (x: 0.08, y: 0.15), fill: (color: 0))

# 星 → 七边形 → 回到星；1.6 s 那一刻两端接得上，中间不回弹
animateParameter(0, 1600, object: obj(1), parameter: object.shape,
                 value: (identity, ngon(sides: 7)))
animateParameter(1600, 3600, object: obj(1), parameter: object.shape,
                 value: (ngon(sides: 7), shape[0]))
```

两端状态的三种写法：

| 写法 | 含义 |
| --- | --- |
| `identity` | 此刻对象的形状（也可写 `self` / `current` / `原样`）：接住紧邻的前一段的终点，没有前一段就是 `createObject` 里那份 |
| `shape[5]` | 另一个 `createShape` 声明的形状，必须已经声明过 |
| `ngon(sides: 7)` | 内联写一个；没写的参数在类型与对象自己的形状相同时沿用它的值，类型不同时用该类型的默认值 |

* 两端都必须是能落成路径轮廓的形状（`path` / `points` / 生成函数）。基本形状 `rect` / `round` 不是轮廓，写不出来——`identity` 也就要求对象本身借的是一份 `createShape`。
* 两端一样没有意义，直接报错；`identity` 只用一次也可以，例如 `(identity, cross)` 或 `(cross, shape[1])`，不必两头都写全。
* **回程要写显式的形状**：上一段刚把对象变成七边形，这一刻的 `identity` 就是七边形，再写 `(ngon(sides: 7), identity)` 会撞上「两端是同一个形状」。想变回原样就写 `shape[0]`。
* `identity` 要求前一段已经走完：前一段结束时间晚于这一段的起点时，报「前一段变形到这时还没走完」，把两段的接缝对齐即可。
* **一个形状只能被一个对象变形**：形状轨道按形状存，共用一份 `createShape` 的两个对象各变各的会撞车，编译器会让你给其中一个另开一份。
* 区间语义与 5.4.3 一致：只在区间内有效，区间结束回到 `createObject` 的形状；要停在新形状上，就让后一段用 `identity` 接下去。
* `identity` 也能用在位置与尺寸上：`animateParameter(0, 600, object: obj(1), parameter: object.y, value: (identity, 0.7))`。它同样取执行到这一刻的值（前一段还在跑就是它的终点值，没有前一段才是声明值）。
* 单位不用操心：`identity` 报的就是这个字段在 `createObject` 里的单位，而 `space:view` 下一个字段的单位终身不变（`px` 与 `pt` 按客户区换算，不能互插），所以两端天然同单位。字段声明成 `pt` 却写 `px` 会直接报错并指出两种单位。

**变换方式**用 `type:` 写在 `animateParameter` 上，可以省略：

| `type` | 别名 | 做法 | 特点 |
| --- | --- | --- | --- |
| `align` | `linear` / `vertex` | 两边各自按弧长重采样，**尖角单独占点**，角点之间用单调 DP（needleman-wunsch 式，允许跳过）配成一条保持顺序的对应，再逐点插值 | 尖角保持尖，对 `blend` 是线性的（`.wmb` 只要几个关键帧）；要求两边子路径数相同 |
| `field` | `sdf` / `distance` / `blob` | 两边各算一张有符号距离场，混合距离场再用 marching squares 抽零等值线 | 不需要建立对应：洞可以张开、裂开、消失；代价是尖角被磨圆、每个环固定 48 点、轨道要烘得密（体积大一个量级） |
| 省略 | — | 能 `align` 就 `align`，不能就退到 `field` | 想省体积就省略，想固定观感就写明 |

* `type:` 只能出现在 `object.shape` 上：写到 `object.shape.inner` 这种普通参数上会报错。
* 体积参考：`charts\demo\shape-blend.wmc` 里两段 align 合计约 45 KB，一段 4 秒的 field 变形 400 KB 上下。field 的步长按 16 ms 布点、弯曲得厉害的地方再补帧（容差 5e-4），`--diff` 上 align 是 0.00000、field 是 0.00056。
* 完整示例 `charts\demo\shape-blend.wmc`：星 → 七边形（省 `type`）、十字 → 箭头（显式 `align`）、带洞方块 → 六边形（自动退到 `field`）。

**v13 的 `createShape(type: morph, from:, to:)` 已移除**，`object.shape.blend` 也随之消失：形状本身不再是参数，一段区间直接说清从哪个形状到哪个形状。旧谱面会报 `createShape 不再有 type: morph`。

## 5.5 出场时间与窗口：`showObject(...)`

```
showObject(0, 3000, object: 1, window: 0)
showObject(3000, 7000, object: 1, window: 1)
showObject(4000, 9000, object: 2, window: (0, 2))
```

| 参数 | 必填 | 说明 |
| --- | --- | --- |
| 第 1、2 个位置参数 | 是 | 出现区间 `t1, t2)`，`t2 > t1`，相对所在计时器 |
| `object` | 是 | 对象编号（`createObject` 的 `index`） |
| `window` | 否 | 在哪些窗口露面：单个编号或 `(A, B, …)`；缺省用对象自己的 `window`，对象也没写 `window` 就是所有舞台窗 |

规则：

* 区间是**左闭右开**：到 `t2` 那一刻就消失。同一个对象可以写多条 `showObject`，同一时刻的可见窗口取**并集**——所以「4~9 秒同时在 0 号和 2 号窗」只需要一条 `window: (0, 2)`，也可以写成两条重叠的。
* 区间之间留空隙 = 这段时间它不存在（舞台窗回到占位编号）。想让一个对象「0~3 秒在 0 号、3~7 秒在 1 号」，就写两段（示例 `charts\window\object-show.txt`）。
* `showObject` 是**排时间的语句**：写在 `<clock=N>` 里就用那个计时器的本地时间，可以带 `<window=(…)>` 默认目标；不能打 `=[group:N]`，也不接受 `<reference=N>`（对象出现在哪些窗口由这里决定，坐标由对象自己的坐标模式决定）。
* 对象的几何只存一份：无论同时在几个窗口露面，位置/尺寸都是同一套值。默认屏幕坐标的对象不做换算，每个窗口只裁出屏幕几何里落在自己客户区的那一块；只有 `space: view` 的老模式才按各窗口客户区换算。

## 5.6 对象的参数动画：`animateParameter(..., object: obj(N), ...)`

`animateParameter` 是通用参数控制器，对象也接进来了。编号统一写成数组形式：`object[1]`、`window[0]`、`clock[2]`。

```
animateParameter(1000, 11000, object: obj(4), parameter: x, value: (0.10, 0.66))
animateParameter(1000, 6000,  object: obj(4), parameter: width, value: (0.16, 0.30))

animateParameter(0, 2000, parameter: object[4].scale, value: (1.0, 1.4))
animateParameter(0, 2000, parameter: object[4].degree, value: (0, 45))
animateParameter(0, 2000, parameter: object[4].transparent, value: (0, 0.5))
animateParameter(0, 2000, object: obj(4), parameter: object.shape.radius, value: (0.1, 0.24))
animateParameter(0, 2000, parameter: object[5].shape.width, value: (0.2, 0.08))
```

对象上能驱动的数值属性：

| 路径 | 单位 / 范围 |
| --- | --- |
| `object[N].x` / `y` / `width` / `height` | 按对象该字段的单位；屏幕对象可混写 `px` / `pt`，`space: view` 对象同一字段不能混单位 |
| `object[N].scale` | 无单位，`0~1000`；统一缩放，围绕对象框中心 |
| `object[N].degree` | 度，无单位；正值为顺时针 |
| `object[N].transparent` | `0~1`；`opacity` 会按反义换算 |
| `object[N].shape.width` / `shape.height` | 只对 `rectangle` / `rounded` 有效；大于 0、不超过 20000 |
| `object[N].shape.radius` | 只对 `round` / `rounded` 有效；`px` 绝对像素，`pt` / 裸比例按短边比例 |
| `object[N].shape.<参数名>` | 只对生成函数形状有效；值按生成函数自己的含义解释（比例 / 个数），小数连续、整数阶跃 |

* `object.scale`、`object.shape.radius`、`shape.width` 这类不带 `object[编号]` 的路径，要先用 `object: object[N]` / `obj(N)` 指定对象；带了 `[N]` 就不用再写 `object:`。
* 值默认**按对象该字段的单位**解释；也能写 `px` / `pt` 覆盖。屏幕坐标对象会把混写单位折成屏幕坐标；`space: view` 对象只允许沿用该字段的单位（`pt` 与 `px` 不能互相插值）。
* 和窗口参数一样只在区间内生效、可以打组（`=[group:N]`）、同一对象的同一参数不能有重叠区间；`bpm` 不适用。
* 颜色引用（`fill.color` / `border.color` / `text.color`）、`shape.type`、`text.content` 不能插值；写了会报错说明原因。
* `shape.<参数名>` 走的是生成函数（见 5.4.3）：`object[N].shape.width` / `shape.radius` 是本语言自己的两个量，其余名字一律交给形状的生成函数判断，因此 `object.shape.inner`、`object.shape.sides` 这种写法只在 `type: star` / `ngon` 上成立。同一个对象的两个不同参数可以各自重叠着跑（`shaft` 与 `head` 互不干扰）。
* 对象动画和 `showObject` 互不干扰：动画改几何/样式，出场段决定这一帧画不画、画在哪些窗口。所以可以让对象「一边走一边换窗、一边缩放」。完整示例 `charts\window\object-path.txt`。

## 5.7 两条轨迹的过渡：`<… transform=(A, B) …>{ … }~>{ … }`

一个物件换坐标系时，直接改写法会「跳」一下。`transform` 的作用是**连接两条针对同一个物件、同一条坐标参数的轨迹**：左块写在坐标系 A，右块写在坐标系 B，播放时从 A 平滑地进入 B。两块之间用 `}~>{` 连接。

```
tangent(group: 2, mod: transform)

<window=(1), transform=(screen, window(0)), overlay: 0.4, offset: 0.5, group: 2>{
    movePosition(0, 4000, 360, 320, 780, 320)
}~>{
    movePosition(0, 4000, -120, -40, 0, 0)
}
```

- `transform=(A, B)` 里的两个坐标系直接决定两块各自的读法：左块用 A，右块用 B；块内语句**不用再写** `<transform:(S,S)>`。
- `}~>{` 必须单独一行，左边 `}` 收掉第一块，右边 `{` 开第二块。
- 尖括号里的 `window=(…)` 指定这两条轨迹驱动哪些窗口；`clock=N` 照常可用。

| 参数 | 默认 | 说明 |
| --- | --- | --- |
| `overlay` | `0.25` | 交叠宽度，`0~1`。两条轨迹在这一段里同时有效、按比例混合；**越小切换越剧烈**（`0` 就是硬切），`1` 表示整个组区间都在渐变 |
| `offset` | `0.5` | 交叠区落在组时间段的哪里，`0~1`。越大越靠后：`0.2` 早早切过去，`0.8` 拖到最后 |
| `group` | 无 | 绑到操作组，用 `tangent(group:N, mod: transform)` 调切换的缓急；不写就是线性混合 |

`overlay` / `offset` / `group` 也可以写成 `overlay=0.4` 这种等号形式，和 `transform=(…)` 一起放在同一个尖括号里。

**怎么混**：

- 组区间 `[start, end]` 上取进度 `p`，交叠区是 `p ∈ [offset - overlay/2, offset + overlay/2]`；区外取 `w = 0`（纯 A）或 `w = 1`（纯 B）。
- 两条轨迹各自按当前时刻求值（左块用 A 的坐标系，右块用 B 的坐标系），结果按 `w` 线性插值。
- `overlay = 0` 时在 `offset` 处瞬切；`overlay = 1` 时整个组区间都在混。
- 切换曲线默认线性，`tangent(..., mod: transform)` 是平滑的 S 形；也可以写 `transform-in` / `transform-out` 只缓一侧。`transform` 家族是给混合权重量身做的，但别的曲线也能用：组上挂了什么曲线，混合权重就按什么走（挂 `back-out` 就会先过冲再落定）。老版本只认 `transform` 家族，这一版放开了。

**约束**：

- 两个 `{}` 块里**各一条 `movePosition`**，而且必须是同一批窗口、同一时间段。
- 第一块一律按 `transform` 的第一个坐标系读，第二块按第二个；不要再给成员语句单独写 `<transform:(…)>`。
- 组号写在尖括号的 `group=` 里，块内语句不要再打 `=[group:N]`。
- 成对的轨迹**不再作为独立的移动段**播放，只由 `transform` 这一条轨道统一输出，所以不会出现「后一条覆盖前一条」。
- 不写 `group` 时也合法：区间取两条轨迹的并集，线性混合，无法用 `tangent` 调。
- `transform` 目前连接的是**窗口的位置轨迹**；对象的位置轨迹（`animateParameter(object: obj(N), parameter: x/y)`）还不支持成对过渡。
- 旧的 `transform(overlay:…, offset:…, group:…)` 头 + 两个 `{}` 的写法仍能读（成员用 `<transform:(S,S)>` 声明各自坐标系），但新谱面统一用上面的尖括号 + `}~>{` 写法。

## 6. 计时器

### 6.1 主计时器与子计时器

主计时器固定叫 `clock=0`：

- 起点 `0`，跑满整个谱面
- 它的参数是所有子计时器的**基准**
- 它的参数不能改（`adjustClock` 动它会报错）

子计时器用 `createClock` 引入：

```
createClock(number: 1)                                  // 从 0 开始，活到谱面结束，bpm 继承主
createClock(number: 2, start: 1000)                     // 1000 ms 才出生
createClock(number: 3, start: 2000, duration: 1500)     // 存在 2000~3500 ms
createClock(number: 4, bpm: 240)                        // 自己的 bpm，比主快一倍
createClock(number: 5, start: 800, priority: 3)         // 和别的计时器抢同一时刻时，它最优先
```

| 参数 | 别名 | 默认 | 说明 |
| --- | --- | --- | --- |
| `number` | `n` / `id` / `index` | 必填 | 1~64；`0` 是主计时器，不能再定义 |
| `start` | `begin` / `from` | `0` | 出生时间（主计时器时间轴） |
| `duration` | `life` / `length` | 到谱面结束 | 寿命；`[start, start+duration)` 之外不贡献 |
| `bpm` | `speed` | 继承主 | 本地时间按 `bpm / 基准 bpm` 推进 |
| `priority` | `prio` / `p` | `0` | 优先级，数字（可为负、可为小数）；两个计时器覆盖同一时刻时，高优先级的盖住低优先级的 |

### 6.2 把语句挂到计时器上

```
<clock=1>movePosition(0, 500, 0.1, 0.1, 0.3, 0.3)

<clock=2>{
    movePosition(0, 800, 0.3, 0.3, 0.6, 0.3)
    controlSize(0, 800, 0.2, 0.2, 0.35, 0.35)
}
```

- `<clock=N>` 只管**紧跟的一条语句**；后面接 `{…}` 就管整块
- 块可以嵌套：内侧没写的参数从外侧继承（计时器与窗口都如此），内外都写时以**内侧**为准；`Key:Value` 只能写在顶层
- 块内的时间是**相对该计时器起点**的本地时间
- 语句超出计时器寿命的部分**只截断，不报错**（没走到的地方就停在那儿）
- 多个计时器同时有效时，按 `priority` 从低到高依次作用：**priority 高的盖住低的**
- `priority` 相同时沿用「后声明的覆盖先声明的」；主计时器 `clock=0` 的 `priority` 固定为 `0`（不能改）
- 想让某个子计时器压住主计时器，写 `priority: 1`（或任何大于 0 的数）即可

### 6.3 改参数：`adjustClock(t1, t2, number: N, bpm: (初值, 末值))`

```
adjustClock(2000, 4000, number: 1, bpm: (120, 60))
```

- 在 `t1~t2` 之间把计时器 N 的 bpm 从初值线性推到末值，`t1` 之前保持初值
- 只能改 `bpm`：`start` / `duration` 是计时器的身份，不该随时间变，写了会报错
- 改主计时器（`number: 0`）报错
- 同一计时器的调整段不能重叠
- `ms` 谱面里主计时器没有 bpm，此时基准取该计时器自己声明的 bpm，所以 `ms` 谱面也能用 `adjustClock` 做变速

---

### 6.4 转速交给计时器

既然计时器会缩放本地时间，**周期性的运动就该按拍写，速度交给计时器**，不要靠「多切几段」来调快慢。

以公转为例（完整版见 `charts\orbit-demo.txt`）：一圈写 8 拍，塞进一个计时器里，计时器的 bpm 就是转速。

```
Units:beat
BPM:120
Duration:16
Loop:on

createClock(number: 1, bpm: 120)     // 大窗口：8 拍 / 圈，跟基准一样快
createClock(number: 2, bpm: 360)     // 小窗口：8 拍 / 圈，但本地时间快 3 倍 → 快 3 倍

<clock=1, window=(1), reference=0>{
    movePosition(0, 0.333, 0.2000, 0.0000, 0.1950, 0.0550)   // 一圈拆 24 段，每段 1/3 拍
    ...
}

<clock=2, window=(2), reference=1>{
    movePosition(0, 0.333, 0.2450, 0.0000, 0.2430, 0.0316)
    ...
}

adjustClock(4, 12, number: 1, bpm: (120, 240))   // 第 4~12 拍转速翻倍
```

要点：

- 谱面里写的是**本地时间**（拍），所以「一圈 = 8 拍」是写死的节拍关系，跟真实秒数无关
- 真实速度 = `bpm / 基准 bpm × 8 拍/圈`：改 `createClock` 的 bpm 就改转速，改 `adjustClock` 就现场变速
- 一圈仍要切成多段直线来画圆（`movePosition` 的点列表是贝塞尔，多控制点画不出圆），但段数只影响圆滑程度，**不影响转速**
- 两个公转用不同 bpm 的计时器，角速度比就固定了；被参考的窗口转快了，绕它的窗口也跟着绕得更急
- 用 `beat` 谱面时 `Duration:` 也按拍写，程序按 BPM 换成毫秒

---

## 7. 操作组：`=[group:N]` / `=[group:N, t1, t2]`

给语句（或整块语句）打上组号，之后好整体调整。组标记用方括号：

```
movePosition(0, 1000, 0.2, 0.5, 0.4, 0.5)=[group:1]
controlSize(0, 1600, 0.3, 0.3, 0.36, 0.36)=[group:1]

<clock=1>{
    movePosition(0, 900, 0.4, 0.5, 0.6, 0.5)
    controlSize(0, 900, 0.36, 0.36, 0.40, 0.40)
}=[group:2, 0, 900]
```

- 标记写在单条语句**末尾**，或写在块的收尾 `}` **后面**
- 组号 1~64
- 只能挂在 `movePosition` / `controlSize` 上；`createClock` / `adjustClock` 带标记会报错
- 块标记只给块内**没打标记**的语句补上；语句自带的标记优先
- 只有标记没有语句也报错

### 7.1 组的时间区间

在方括号里再写两个数，就是这一组的时间区间（**主时间轴**，跟 `Duration` 同一套单位；也可写 `0ms` / `2s` / `4bt`，见 2.1）：

```
movePosition(0, 1000, 0.2, 0.5, 0.5, 0.5)=[group:1, 0, 2000]
controlSize(0, 1600, 0.3, 0.3, 0.5, 0.5)=[group:1, 0, 2000]
tangent(group: 1, mod: sine)
```

- 区间写完，组内**所有成员共用一条时间轴**：`tangent` 缓动的是「组进度」而不是每段各自的进度，所以两段时长不同（1000 ms / 1600 ms）也会一起走、一起收尾
- 没写区间时，组的区间自动取全体成员在主时间轴上的并集
- 同一个组在两处写了**不同**区间会报错，并指出前一次的行号；后来只写 `=[group:N]` 的成员沿用已声明的区间
- 组区间比成员长：成员走完就停在端点，不会按组进度外推
- 组区间恰好等于某段自己的区间时，该段允许 `back` / `elastic` 这类过冲跑出 `0..1`
- `t2 <= t1` 报错


---

## 8. 动画切线：`tangent(group: N, mod: …)`

`tangent` 换掉整组的动画节奏——也就是"进度怎么走"。曲线/起终点都不变，变的只是快慢分布。

```
tangent(group: 1, mod: sine)        // 两头慢、中间快
tangent(group: 2, mod: cubic-out)   // 起步慢、收尾急停
tangent(group: 3, mod: bounce-out)  // 撞到终点后弹几下
```

规则：

- 只能写在顶层；不能自带 `=[group:N]`；必须在组已经存在之后引用它
- 同一个组只能调一次
- 不写 `tangent` 的组默认 `linear`（匀速）
- 除了 `linear`，所有 `mod` 都由插件提供，所以谱面开头要写 `#plugin easings(1.0)`（见第 1 节的 `function.*`）

### 8.1 可用的 mod

下表全是外置插件 `easings` 提供的名字。**内核自己只认 `linear` / `none`**——这一版刻意把整族缓动从内核里搬了出去，理由和形状、轨迹一样：内核提供机制（组、时间轴、采样），具体的快慢分布交给插件。

每个家族都有三种方向：`-in`（慢起）、`-out`（慢收）、`inout`（两头都慢）。**只写家族名 = inout**。

| 家族 | 裸写（inout） | `-in` | `-out` | 手感 |
| --- | --- | --- | --- | --- |
| `linear` / `none` | 匀速 | — | — | 默认，机械感 |
| `sine` | `sine` | `sine-in` | `sine-out` | 正弦，最柔和的缓入缓出 |
| `quad` | `quad` | `quad-in` | `quad-out` | 二次，轻微 |
| `cubic` | `cubic` | `cubic-in` | `cubic-out` | 三次，日常首选 |
| `quart` | `quart` | `quart-in` | `quart-out` | 四次，更重 |
| `quint` | `quint` | `quint-in` | `quint-out` | 五次，极重 |
| `expo` | `expo` | `expo-in` | `expo-out` | 指数，起步/收尾几乎不动 |
| `circ` | `circ` | `circ-in` | `circ-out` | 圆弧，速度变化干脆 |
| `back` | `back` | `back-in` | `back-out` | 先往回抽一下再冲过终点，然后回落（过冲） |
| `elastic` | `elastic` | `elastic-in` | `elastic-out` | 弹簧，终点附近抖几下（过冲，幅度最大） |
| `bounce` | `bounce` | `bounce-in` | `bounce-out` | 皮球落地，撞终点后小弹几次 |

别名：`sin` = `sine`，`ease` / `easein` / `easeout` / `easeinout` = 对应的 sine 方向，`quadratic` = `quad`，`quartic` = `quart`，`quintic` = `quint`，`exponential` = `expo`，`circle` = `circ`。大小写、空格、下划线、连字符都不影响：`Cubic Out`、`cubic_out`、`cubic-out` 完全等价。

### 8.2 数学形式

记 `u` 为区间内的时间进度（0→1），`u'` 为输出的动画进度：

| mod | 公式 |
| --- | --- |
| `sine` | `u' = 0.5 − 0.5 cos(πu)` |
| `sine-in` | `u' = 1 − cos(πu/2)` |
| `sine-out` | `u' = sin(πu/2)` |
| `quad-in` / `-out` | `u²` / `1 − (1−u)²` |
| `cubic-in` / `-out` | `u³` / `1 − (1−u)³` |
| `quart-in` / `-out` | `u⁴` / `1 − (1−u)⁴` |
| `quint-in` / `-out` | `u⁵` / `1 − (1−u)⁵` |
| `expo-in` / `-out` | `2^(10u−10)` / `1 − 2^(−10u)`（端点取 0/1） |
| `circ-in` / `-out` | `1 − √(1−u²)` / `√(1−(u−1)²)` |
| `back-in` | `2.70158 u³ − 1.70158 u²` |
| `back-out` | `1 + 2.70158 (u−1)³ + 1.70158 (u−1)²` |
| `elastic-out` | `2^(−10u) sin((10u − 0.75)·2π/3) + 1` |
| `bounce-out` | 分段抛物线，落点为 `7.5625 u²` 的四段 |

`-inout` 是标准做法：前半段用 `-in` 加速一倍跑完，后半段用 `-out` 反向拼回去。`back` / `elastic` / `bounce` 的 `inout` 用各自的对称形式，保证两端都停得稳。

这些公式就是 `plugins\easings\easings.cpp` 里的实现，逐字保真——从内核搬到插件时一个字符都没改，所以同一份谱面迁移前后的采样点完全一致（50 条曲线名逐个比对过）。

### 8.3 过冲是故意的

`back-*` 和 `elastic-*` 的 `u'` 会短暂跑出 `[0,1]`：

- 对 `movePosition`：`u'<0` 表示沿曲线**倒退**到起点之外，`u'>1` 表示冲过终点再回来
- 对 `controlSize`：`u'>1` 表示窗口比目标尺寸**更大**再收回来，`u'<0` 表示比起始尺寸更小
- 采样器只在段内推进，所以过冲是平滑的，不会跳帧

想避免窗口闪得太夸张，就别在很短的区间上用 `elastic` / `back`；或者把它用在位置而不是尺寸上。

---

## 9. 报错规则一览

解析失败时会在谱面旁边生成 `<谱名>.error.txt`（UTF-8 BOM），里面带行号和原因；解析成功会删掉旧的报错文件。面板上也会高亮显示。

| 情况 | 结果 |
| --- | --- |
| 同一轨道（位置/尺寸）时间段重叠，且打给了**同一个窗口** | 报错，指出前一段的行号；不同窗口同时各动各的没问题 |
| `controlSize` 参数不是 6 个 | 报错 |
| 括号没闭合 | 报错，指出从哪行开始 |
| `t2 <= t1` | 报错 |
| 数字后缀不认识（如 `10fps`） | 报错 |
| 时间槽写 `px/pt`，或坐标槽写 `ms/s/m/bt` | 报错，提示该位置允许的单位 |
| `bt` 但谱面没有 BPM | 报错 |
| 无量纲参数（`overlay` / `offset` / `layer` / `bpm` / `index`）带时间或坐标单位 | 报错 |
| 不认识的函数 | 报错并给出正确写法提示 |
| 无法解析的行 | 报错 |
| `createClock` 的 `number` 不是 1~64 | 报错 |
| `createClock` 用了 `number: 0` | 报错："0 是主计时器" |
| `adjustClock` 改主计时器 | 报错："主计时器是基准" |
| `adjustClock` 改 `start` / `duration` | 报错："存在时长和起始时间是身份" |
| 同一计时器调整段重叠 | 报错 |
| `<clock=N>` 指向未定义的计时器 | 报错 |
| 块内有 `Key:Value` | 报错（块本身可以嵌套） |
| 语句超出计时器寿命 | **不报错**，截断 |
| `=[group:N]` 组号超范围、NULL 语句 | 报错 |
| 组标记挂在 `createClock` / `adjustClock` 上 | 报错 |
| 组标记写在块的 `{` 后面 | 报错："要写在 `}` 后面" |
| `tangent` 指向不存在的组 / 同一组调两次 | 报错 |
| `tangent` 写在 `<clock=N>` 里面 | 报错 |
| `tangent` 的 `mod` 不认识 | 报错；内核只有 `linear` 时会这么说，曲线由插件提供时会点名插件和 `#plugin` |
| `createClock` 的 `priority` 不是数字或超出 ±100000 | 报错 |
| 组区间写成 `=[group:N, t1, t2]` 但 `t2 <= t1` | 报错 |
| 同一个组两处写了不同区间 | 报错，指出前一次的行号 |
| `controlState` 既没 `position:` 也没 `size:` | 报错 |
| `controlState` 的 `size:` 不是 4 个数 | 报错 |
| `controlState` 的 `position:` 数量不是偶数 / 少于两组 | 报错 |
| `controlState` 写了不认识的关键字 | 报错，只认 position / size |
| `createWindow` 的 `index` 不是 1~255 | 报错 |
| 同一个 `index` 声明两次 | 报错，指出前一次的行号 |
| `createWindow` 少了 `layer` | 报错："必须指定 layer" |
| `createWindow` 少了 `x` / `y` / `width` / `height` | 报错 |
| `createWindow` 的 `anchor` 写了不认识的名字 / 比例对越界 | 报错，列出可用锚点 |
| `createWindow` 带 `=[group:N]` 或挂 `<clock=N>` / `<window=(…)>` | 报错 |
| `createObject` 的 `index` 在全谱里重复 | 报错，指出前一次的行号 |
| `createObject` 写了 `window` 但没声明 / 既没有 `text.content` 也没有 `shape` / 宽高越界 | 报错 |
| `createObject` 的 `fill.color` / `border.color` / `text.color` 指向没声明的颜色 | 报错 |
| `createObject` 的 `size.scale` 不在 0~1000 / `shape.width`、`shape.height` 不是正数 | 报错 |
| 六组里出现不认识的组名或组内键名 | 报错，指出是哪个组的哪个键 |
| `rect` 写了 `radius`、`round` 写了 `shape.width` / `shape.height` | 报错 |
| `border.type: line` 没给 `color`、`fill.type: img` 没给 `path` | 报错 |
| `createColor` 的 `index` 重复、`pure` 缺 `rgb`、`gradient` 缺 `gradientType` / `colorGroup` 节点少于 2 或比例不递增 | 报错 |
| `createColor` / `createWindow` 挂计时器 / 窗口 / 组标记 | 报错 |
| `createObject` 的 `space` 不是 `screen` / `view`，或 `space: view` 和 `<transform:(…)>` / `<reference=N>` 同时写 | 报错 |
| `showObject` 指向没声明的对象 | 报错，带行号 |
| `showObject` 的 `window` 列表为空 / 编号没声明 | 报错 |
| `showObject` 的结束时间不大于开始时间 | 报错 |
| `showObject` 打 `=[group:N]` 或带 `<reference=N>` | 报错 |
| `animateParameter` 指向对象却写 `bpm`、或宽高 ≤ 0 | 报错 |
| `animateParameter` 指向对象却带 `<reference=N>` | 报错："对象不需要参考窗口" |
| `animateParameter` 对一个对象的同一参数时段重叠 | 报错，带行号 |
| `animateParameter` 的 `window` 与 `clock` 同时出现 | 报错："只能二选一" |
| `animateParameter` 的 `object` 与 `window` / `clock` 混写 | 报错："只能写一种" |
| `animateParameter` 的 `object` 不是 `window(…)` / `clock(…)` / `obj(…)` / `window[N]` / `object[N]` / `clock[N]` | 报错 |
| `animateParameter` 的 `parameter` 不认识，或路径缺对象编号又没有 `object:` | 报错，列出可用属性 |
| `animateParameter` 的 `shape.width` / `shape.height` 用在 `round` 上，或 `shape.radius` 用在 `rectangle` 上 | 报错 |
| `animateParameter` 插值 `color` / `textColor` / `shape.kind` / `text` | 报错："不能插值" |
| `animateParameter` 的 `scale` / `degree` / `transparent` 带单位 | 报错："不能带单位" |
| `animateParameter` 的 `parameter` 与 `x: (…)` 之类混写 | 报错"只能写一种" |
| `animateParameter` 用 `parameter: x` 却漏了 `value: (from, to)` | 报错"要给初末值" |
| `animateParameter` 驱动 0 号窗口但没写 `createWindow(index: 0, …)` | 报错，提示主窗口缺初始状态 |
| `animateParameter` 指向窗口却写了 `bpm` | 报错 |
| `animateParameter` 的 `bpm` 写成非数字/越界/改主计时器 | 报错 |
| `animateParameter` 的值不是恰好两个数 | 报错："要写成 (初值, 末值) 两个数" |
| `animateParameter` 的 `parameter:` 写成多元组，`value:` 却不是 `((初值…), (末值…))` | 报错，说明要两段多元组 |
| `animateParameter` 的多元组通道数与两段值的个数对不上 | 报错，报出三个数字 |
| `animateParameter` 的多元组里放 `object.shape` | 报错："要两端形状，不是两个数字" |
| `animateParameter` 同一参数时段重叠 | 报错，带行号 |
| `animateParameter` 写了不认识的参数（如 `rotation`） | 报错并列出可用参数 |
| `<window=(…)>` 写了没声明过的编号（`0` 除外） | 报错，带行号 |
| `<window=(…)>` 挂在 `createClock` / `adjustClock` / `tangent` 上 | 报错："只能给排动作的语句用" |
| 尖括号里写了不认识的键（如 `layers=`） | 报错："只有 clock / window / reference / transform / overlay / offset / group" |
| 尖括号写在语句**后面**，如 `movePosition(...)<transform:(…)>` | 报错："尖括号要写在行首"，并指出那一行该怎么放 |
| `<reference=N>` 的窗口没声明（`0` 之外，`screen` / `-1` 除外） | 报错，带行号 |
| `<reference=N>` 的 N 不是 0~255 / `screen` / `-1` | 报错，指出范围 |
| `<reference=N>` 的 N 同时出现在 `window=(…)` 里 | 报错："不能是这个语句自己动的窗口" |
| 只写 `<reference=0>` 动默认 0 号窗口 | 报错："自己参考自己" |
| `<reference=N>` 写在 `createWindow` / `createClock` / `adjustClock` / `tangent` / `bindWindow` 上 | 报错："只能给排动作的语句用" |
| `<transform:(…)>` 和 `<reference=N>` 写在一起 | 报错："只能二选一" |
| `<transform:(…)>` 的坐标系不是 `screen` / `(window,N)` / `(object,N)` | 报错，指出写法 |
| `<transform:(…)>` 里的窗口 / 对象没声明 | 报错，带行号 |
| `<transform:(…)>` 写在 `controlSize` / `controlState` / `adjustClock` 上 | 报错："只给位置轨迹用" |
| `<transform:(…)>` 让语句参考自己驱动的窗口 / 对象 | 报错："不能当坐标原点" |
| `}~>{` 前面没有以 `transform=(A,B)` 开头的块 | 报错："只能接在 transform 块后面" |
| `}~>{` 连接的两块里不是各一条语句 | 报错："每个块里要有且只有一条语句" |
| `}~>{` 用在普通块 / 旧 `transform(...)` 块后面 | 报错："只能接在 transform=(A,B) 块后面" |
| `transform` 的 `overlay` / `offset` 不在 0~1、`group` 不在 1~64 | 报错 |
| `transform` 的两条轨迹窗口 / 时间段不一致 | 报错"要一致" |
| `transform` 块里的语句又打了 `=[group:N]` | 报错"组号写在尖括号的 group= 里" |
| 旧 `transform(...)` 块里的语句两端坐标系不同（如 `(screen, (window,1))`） | 报错"要固定在一个坐标系里" |
| `window=(…)` 列表为空 / 有不是 1~255 的项 | 报错 |
| `bindWindow` 缺 `target` / 标题为空串 | 报错 |
| `bindWindow` 同一个 `index` 写两次 | 报错，指出前一次的行号 |
| `bindWindow` 的 `index` 不在 0~255 | 报错 |
| `bindWindow` 的 `match:` 不是 fuzzy/exact | 报错 |
| `bindWindow` 用 `hwnd:` / `handle:` 绑 | 报错："只按标题绑定" |
| `bindWindow` 挂在 `<window=(…)>` 或带 `=[group:N]` | 报错 |
| 播放时一个窗口都没绑上 | 不播放，面板提示"没有任何窗口被绑定" |
| 绑定的窗口已经关掉 | 不播放，面板提示"绑定的窗口已经不在" |
| 某 `index` 没绑窗口（空窗口） | 不报错，该窗口的动作不显示 |

---

## 10. 编译中间文件：`.wmc` → `.wmb`

谱面文本是给人写的，播放器要的是“某一毫秒，某个窗口在哪、多大”。这句话有两条实现路径，代码里是**同一种语言的两套时间表**：

* **program 模式**：文本只解析一次（得到 `Chart`），缓动、参考窗口解算、`animateParameter`、形状生成每帧现算。编辑期用它——改完文本点「重载」就生效，插件的改动也立刻可见，不需要中间编译一步；
* **table 模式**：编译阶段把所有需要算的东西**一次算完**，播放变成查表 + 线性插值。不解析、不求值、不碰插件，结果与机器无关，适合发布。

两个模式在代码里是两个 `FrameSource` 实现（`ChartSource` / `TableSource`，见 `src\framesource.h`），共用同一份对象装配逻辑，所以差别只在“数字从哪来”。**它们必须一致**：`--diff` 同时构造两个 source 逐点对撞，`--selftest` 里有一条 `modes` 专门守这个不变量。

中间文件后缀 `.wmb`，不是给人看的，只求播放器取得最快。

### 10.1 编译时被“烘平”的东西

| 文本里 | 编译后 |
| --- | --- |
| `1.2s`、`8 拍` | 绝对毫秒 |
| `CoordUnits:percent` 的 `0.5` | 屏幕像素 |
| `<clock=N>` 的本地时间 | 主时间轴上的绝对毫秒 |
| `=[group:N]` + `tangent` | 已缓动好的采样点 |
| `<reference=N>` | 参考窗口同一毫秒的中心，已解算 |
| `animateParameter` | 已叠加到目标参数的采样值 |
| 生成函数 `type: star` 这类 | 编译期算好的轮廓；参数有动画时再多一条关键帧轨道 |
| 段/计时器/组结构 | 丢弃，只留结果 |

一句话：**播放器读表时不再认识“段”“组”“缓动”“参考”，只认识“这一毫秒的矩形”**。

### 10.2 表格长什么样

* 每个窗口一条独立的采样行表，行间隔 `stepMs`（约定 4 ms，即每秒 250 行；可按谱面选 8 / 16 ms 换体积）；
* **采样频率与精度由内核单独决定**：插件不参与，也不能自报精度。插件交出来的是几何、文本或字节；交曲线的话，把它变成采样行的是内核，用的是这个 `stepMs`。理由很硬——同一个曲线若由各插件自带采样器，就会因生产者不同而精度不同，而播放期不该存在这种悄悄的不一致；
* 每行 1 个 32 位整数的 `flags` + 4 个 64 位浮点数的 `x` / `y` / `w` / `h`，`flags` 的位表示这一行到底有没有位置 / 尺寸（`1` 位置、`2` 尺寸、`4` 仅 x、`8` 仅 y）；中心与宽高保留亚像素，右边缘固定时不会因取整来回跳；
* 采样时取“最近的一行”，并对**同一个 flag** 的两行做线性插值，所以 4 ms 的表在 60 fps 下不会顿；
* 文件头是 `WMB1` 魔数 + 版本号 + 时长 / 步长 / 是否循环 / 单位 / 坐标 / 计数 / 默认标题 / 窗口数，后面每窗口记录 `index`、`layer`、初始矩形、`bindWindow` 的标题 / 匹配方式 / 是否自行生成，再跟它的采样行表；v7 的采样行是浮点，v3~v6 的整数行仍可读；
* v8 在窗口表之后增加了颜色表（编号 + RGBA）和形状表（编号 + 类型 + 半径），对象行再增加颜色编号 / 文字颜色编号 / 形状类型 / 半径 / 透明度 / 角度；旧 v3~v7 文件按缺省样式读入，仍可播放；
* v9 在对象行上再增加 `scale`、形状宽高与标志位；每行采样在原有 4 个几何浮点数后增加 `hasStyle` 和 `degree` / `transparent` / `shapeWidth` / `shapeHeight` / `shapeRadius`，样式参数动画因此也能查表播放。v3~v8 仍按旧布局读入；
* v10 给颜色表加了渐变字段（类型 / 方向 / 控制点 / 色标数 + 每个色标的比例与 RGBA），给对象行加了六组写法的样式块（`layer` / `anchor` / `center` / 填充类型与图片路径 / 边框线型 / 字体族与字号字重斜体 / 对齐 / 方向 / 内边距）。v10 的形状表按「编号 + 类型 + 半径」读入；v3~v9 的表仍按旧布局读入；
* v11 给形状表每条记录追加轮廓：`op 数` + 每条一条 32 位命令码 + 三个固定点（每个点两个 64 位浮点，未用到的点为 0）；对象行末尾追加 `shapeSlot`（该对象借用的形状编号，`-1` = 没有，普通矩形 / 圆 / 圆角矩形仍只存在对象自己的字段里）。所以同一份轮廓在文件里只存一份，引用它的对象各记一个编号。v3~v10 的文件照旧能读，路径为空；
* v12 给形状表再追加**轨道**：`关键帧数` + 每帧 `时间(ms)` / `拓扑哈希(64 位)` / `是否阶跃` / `op 数` + 该帧的完整路径。参数没有动画的形状这一项是 0，`.wmb` 与 v11 内容等价。v3~v11 的文件照旧能读，轨道为空；
* 各字段手工小端写入，读入时会校验魔数、版本、尺寸上限，坏文件直接报错，不会带着垃圾数据去动窗口。

体积换速度：`charts\basic\demo.txt` 1.3 KB 文本编译出约 35 KB 的表；`charts\orbit-demo.txt` 13.8 KB 编译出约 211 KB（3 个窗口 × 2000 行，浮点采样行）。这点体积对本地磁盘无所谓，换来的是播放阶段每帧零求值。

### 10.3 命令行

```
WindowsMove.exe --compile charts\orbit-demo.wmc            // 生成 charts\orbit-demo.wmb
WindowsMove.exe --compile charts\orbit-demo.wmc out\x.wmb  // 指定输出路径
WindowsMove.exe --check   charts\orbit-demo.wmb            // 只读编译文件并打印结构（--check 认后缀）
WindowsMove.exe --diff    charts\orbit-demo.wmc            // 两种模式逐 4 ms 对撞
WindowsMove.exe --play    charts\orbit-demo.wmb            // 直接播放编译文件（table 模式）
WindowsMove.exe --check   charts\window\object-grouped.wmc  // 六组对象谱面
```

`--diff` 是验收手段：不打开任何窗口，把 program 模式（解析一次、每帧求值）和 table 模式（查表）逐 4 ms 对撞，报位置、尺寸、对象几何三条最大偏差，外加时长 / 循环是否一致。`object-grouped.wmc` 是 0.00 px，`animate-demo` 最差 0.50 px（参数动画段的插值），都在 1 px 判定线以内。

`--compile` 输出会打印窗口数、行数、步长、时长、循环、以及“编译文件多大 / 原文本多大”。

面板上也有同样的入口：载入一份 `.wmc` 之后，点 **「编译为 .wmb」**（在「播放」下面那行），
它把当前这份谱面编译成同目录同名的 `.wmb`，状态栏会回报“几个窗口、多少行、多长”。
载入的是 `.wmb` 时这个按钮是灰的——编译文件不需要再编译，改文本后重新载入 `.wmc` 就行。

### 10.4 播放器与面板

* `.wmc` 和 `.wmb` 都能直接拖进面板或 `--play`；
* 载入 `.wmc` 走 **program 模式**：面板显示文本谱面的详情（段数、计时器、时长），播放每帧现算，改文本点「重载」即生效；
* 载入 `.wmb` 走 **table 模式**：面板显示编译文件信息（窗口数、步长、时长、是否循环），播放直接查表，不再碰解析器；
* 两种模式下窗口绑定、层级、倍速、暂停/继续行为完全一致；
* 面板的「编译为 .wmb」与命令行 `--compile` 走同一个编译函数，产物完全一样；
* 面板上没有语法开关：对象只认六组写法，载入旧写法谱面会直接报错并指出第几行的哪个参数不认识。

「播放」按钮有三种状态，别把它当成「暂停/停止」两件事混着用：

| 按钮 | 状态 | 含义 |
| --- | --- | --- |
| 播放 | 未开始 | 从 0 开始播当前谱面 |
| 暂停 | 正在播 | 把时间轴冻在当前毫秒，窗口停在当前位置，进度条不动 |
| 继续 | 已暂停 | 从冻结的那一毫秒接着走，不回开头、不跳帧 |

「停止」按钮已经撤掉了，换成播放按钮下面那条 **「进度」滑条**（`0–1000`，映射到编译表的 `durationMs`）。
它做的事就是 `.wmb` 的随机访问：跳到任意一毫秒，不需要从头播一遍。

| 何时拖动 | 行为 |
| --- | --- |
| 没在播放 | 先绑定窗口、停在那一帧（预览），按钮变「继续」；点「继续」就从这里播 |
| 正在播 | 直接跳过去，继续往后走 |
| 暂停中 | 跳到新位置，仍然暂停 |
| 拖回最左 | 等于回到开头，相当于原来「停止」的“重来” |

播放中滑条会自己跟着时间轴走；手指按住滑条拖动的过程中，界面不会抢着改位置（不然会被每 200 ms 的刷新拽回去）。
谱面自然播完就自动结束、按钮回到「播放」，不存在“停不下来”的状态；
真要中途放弃，把滑条拖回 0 即可。**暂停是可以反悔的，拖回 0 才是重来。**

进度滑条右边还有一个**输入框**，倍速区也是「输入框 + 滑条」的组合，想精确指定数值时不用去蹭滑条：

| 输入框 | 范围 | 怎么做 |
| --- | --- | --- |
| 进度（秒） | `0` ~ 谱面时长 | 填 `3.4` 回车，跳到第 3.4 秒，走的就是上面那套三态规则 |
| 倍速 | `0.25` ~ `4.00` | 填 `2.5` 回车，变成 2.50x，滑条同步跟到中间 |

* 回车提交，Esc 撤销；提交后输入框统一写成两位小数（`2.50`、`3.40`）
* 超范围会夹到边界，状态栏提示「已按 4.00x 播放」/「已跳到结尾」
* 填的不是数字 → 退回当前值，状态栏提示该填什么
* 输入框有焦点时，每 200 ms 的自动刷新**不会**覆盖正在打的字；点到别处则丢弃没提交的文本，重新显示实时值

### 10.5 什么时候要重新编译

编译把 `percent` 坐标和参考窗口的绝对中心都烘成了像素，所以：

* 改了谱面文本 → 重新 `--compile`；
* 换了显示器 / 改了分辨率 / 改了缩放 → 旧 `.wmb` 的像素坐标就“过期”了，要重新编译；
* 只想临时看效果 → 直接播放 `.txt`，面板每次载入都会现编一份新表，不存在过期问题。

---

## 11. 校验与调试

```
WindowsMove.exe --play  charts\basic\demo.txt       // 直接播放（载入时就编译成表）
WindowsMove.exe --check charts\basic\demo.txt       // 只解析 + 采样，不动窗口
WindowsMove.exe --compile charts\basic\demo.txt     // 编译成 charts\basic\demo.wmb
WindowsMove.exe --diff  charts\basic\demo.txt       // 对比直接采样与编译表的最大偏差
WindowsMove.exe --bench                       // 测帧节奏
WindowsMove.exe --info                        // 环境信息
```

`--check` 会打印摘要（段数、计时器、组、总时长）、按计时器分组的段表（带 `group=N`）、9 个时间点的采样值——写谱面时最有用的一步。

调试播放轨迹：

```
set WINDOWS_MOVE_TRACE=D:\trace.csv
WindowsMove.exe --play charts\basic\demo.txt
```

逐帧写入 `时间,index,x,y,w,h,是否带尺寸`（`index` 是谱面窗口编号），可以直接画曲线看运动是否顺滑；没绑窗口的 `index` 不会出现。**现在每一帧都会写**（包括站住不动的保持段），所以行数能直接对上帧率。

---

## 12. 完整示例

```txt
# 缓动曲线由插件提供，#plugin 必须写在最前面
#plugin easings(1.0)

# 开场居中，然后横移 + 放大，最后弹一下收尾
Target:  MoveTarget
Units:   ms
CoordUnits: percent
Duration: 6000
Loop:    1

# 0 号就是 Target 窗口，按标题把它绑上
createWindow(index: 0, x: 0.20, y: 0.50, width: 0.20, height: 0.20, layer: 0)
bindWindow(index: 0, target: "MoveTarget")

# 主计时器上的开场：从左侧滑到中间，缓入缓出
movePosition(0, 1200, 0.20, 0.50, 0.50, 0.50)=[group:1]
tangent(group: 1, mod: sine)

# 子计时器 1：比主慢一半（bpm 60），在 1000 ms 出生
createClock(number: 1, start: 1000, bpm: 60)
<clock=1>{
    controlSize(0, 800, 0.25, 0.25, 0.35, 0.35)
    movePosition(0, 800, 0.50, 0.50, 0.60, 0.50)
}

# 子计时器 2：从 3000 ms 起把主计时器的速度拉到 2 倍，再回到原速
createClock(number: 2, start: 3000)
adjustClock(0, 1000, number: 2, bpm: (120, 240))

# 收尾：从右边弹回中间，bounce 落地
movePosition(3200, 4200, 0.80, 0.50, 0.50, 0.50)=[group:3]
tangent(group: 3, mod: bounce-out)
```
