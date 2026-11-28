# WindowsMove

用「谱面」驱动窗口运动的 Win32 小工具：像音游读 `.aff` 一样读一个 `.txt`，按里面写好的时间轴把某个窗口一格一格地移动、缩放。纯 C++20 + Win32 API，无第三方依赖。

## 谱面语法

一个谱面就是若干函数调用加头部指令。大小写不敏感，`#` 和 `//` 到行尾是注释，空行忽略，调用可以跨行写。

```
AudioOffset:0
Target:MoveTarget
Units:ms
CoordUnits:percent
Loop:0
Duration:4000

movePosition(0, 1800, 0.2, 0.2, 0.8, 0.2, 0.8, 0.8)
controlSize(1800, 2600, 0.5, 0.5, 0.3, 0.3)
```

### `movePosition(t1, t2, x0, y0, x1, y1, ...)`

前两个参数是起止时间，后面每两个数是一个点，这些点构成贝塞尔曲线的控制多边形：

| 点数 | 曲线 |
|---|---|
| 2 | 直线 |
| 3 | 二次贝塞尔 |
| 4 | 三次贝塞尔 |
| 更多 | 任意阶，只是控制点越多手感越"拉" |

曲线参数 `u` 随时间线性推进（这就是当前的"匀速"），所以 `t1`、`t2` 上分别正好落在首、尾控制点上。在时间段外面，窗口保持已到达的最后一个点。

### `controlSize(t1, t2, w0, h0, w1, h1)`

前两个参数是起止时间，后面固定两组宽高：起始尺寸和结束尺寸，中间线性过渡（同样可以理解成匀速）。时间段结束后保持结束尺寸。

两条轨道相互独立：

- 只写 `movePosition`：窗口大小一个像素都不动
- 只写 `controlSize`：窗口原地缩放，左上角不动
- 两者时间可以重叠，互不干扰

### 头部指令

| 指令 | 含义 |
|---|---|
| `Target:记事本` | 目标窗口标题的一部分（不区分大小写）。省略则用面板里选的窗口 |
| `Units:ms` | 时间怎么写：`ms`（默认）/ `beat`（按拍子） |
| `CoordUnits:px` | 坐标和宽高怎么写：`px`（默认，物理像素）/ `percent`（0..1 的虚拟桌面比例） |
| `BPM:120` | `Units:beat` 时必须给（1 拍 = 60000/BPM ms） |
| `AudioOffset:0` | 开场延迟（毫秒），正数表示先等一会儿才开始动 |
| `Loop:0` | `0` 播一次；`1` 播完从头再来 |
| `Duration:4000` | 可选，谱面总时长；比最后一个片段还长就停在结尾等着 |

### 计时器：addClock + `<clock=N>`

主计时器永远是 `clock=0`：从 0 开始、跑完整份谱面、参数是基准。子计时器用 `addClock` 引入，用尖括号指定某条语句归谁：

```
# 声明：number 必填；start / duration / bpm 都可省，省略时继承主计时器
addClock(number: 1)
addClock(number: 2, start: 1000, duration: 1200, bpm: 240)

# 不写标记的语句归主计时器
movePosition(0, 4000, 0.18, 0.50, 0.50, 0.18, 0.82, 0.50)

# 只让下一条语句归 clock=2
<clock=2>
controlSize(0, 1200, 0.30, 0.30, 0.54, 0.54)

# 一整组语句归 clock=3
<clock=3>{
    movePosition(0, 1000, 0.82, 0.50, 0.82, 0.35)
}
```

规则：

- **`addClock(number: N, start: …, duration: …, bpm: …)`**：`number` 必填（1~64），`start` 默认 0，`duration` 默认一直到谱面结束，`bpm` 默认跟主计时器一样。
- **`<clock=N>`** 只管紧跟的一条语句；**`<clock=N>{ … }`** 管大括号里的全部语句。`<clock=N>{` 不能嵌套。`Key:Value` 指令只能写在顶层。
- 计时器块里的时间**相对它自己的起点**：clock=2 的 `0 ms` 就是它开始存在的那一刻，整段动作可以搬到别处复用。
- 子计时器的 `bpm` 决定它自己时间轴的速度（`bpm / 基准 bpm`）。beat 谱面的基准是主计时器 BPM；ms 谱面没有主 BPM，基准就是它自己声明的 `bpm`，所以只有 `adjustClock` 的升降速有意义。
- **`adjustClock(t1, t2, number: N, bpm: (初值, 末值))`**：在 `t1`~`t2`（主时间轴）里把某个子计时器的 bpm 线性地改过去。主计时器的参数是基准，`number: 0` 直接报错；`start` / `duration` 是计时器的身份，写进 `adjustClock` 也报错。
- 子计时器只在 `[start, start+duration)` 内存在，**语句写得比它活得长时超出部分不播**，不报错。
- 多个计时器同时生效时，**后声明的覆盖先声明的**；子计时器不在存在区间内时它什么都不贡献（窗口保持别的计时器留下的值）。
- 计时器的 `start` 不能超出主计时器总时长；`Duration:` 仍然只管主计时器。

### 操作组：`=<group:N>` / `=<group:N, t1, t2>`

在一条语句后面加 `=<group:N>`，就把这条语句打包进操作组 N：

```
movePosition(0, 1000, 0.20, 0.50, 0.40, 0.50)=<group:1>
```

也可以给一整个块打组 —— 标记写在收尾的 `}` 后面：

```
<clock=1>{
    movePosition(0, 900, 0.40, 0.50, 0.55, 0.50)
    controlSize(0, 900, 0.36, 0.36, 0.40, 0.40)
}=<group:2, 0, 900>
```

规则：

- `N` 取 1~64；块内语句如果自己又写了 `=<group:M>`，以自己写的为准，不会被整块的标记盖掉
- 组标记只能加在 `movePosition` / `controlSize` 上；`addClock` / `adjustClock` 带标记会报错
- 块标记只能写在收尾的 `}` 后面，写在开头的 `{` 后面会报错
- 尖括号里再写两个数就是**组自己的时间区间**（主时间轴，和 `Duration` 同单位）：`=<group:1, 0, 2000>`。写了区间后，组内成员共用一条时间轴，`tangent` 缓动的是组进度而不是每段自己的进度
- 不写区间时，组区间自动取全体成员在主时间轴上的并集；同一组两处写不同区间会报错
- 组区间比某个成员长，该成员走完就停在端点；组区间恰好等于某段区间时，`back` / `elastic` 的过冲才生效
- `--check` 的摘要里会列出所有组的成员数、切线名和区间（例如 `groups  : 1(2,sine, 0-1600 ms) 2(2, 0-900 ms)`），每条语句也会标出 `group=N`

### 动画切线：`tangent(group: N, mod: …)`

给一个操作组换掉动画节奏：

```
movePosition(0, 1000, 0.20, 0.50, 0.40, 0.50)=<group:1>
controlSize(0, 1600, 0.30, 0.30, 0.36, 0.36)=<group:1>
tangent(group: 1, mod: sine)
```

- 每个家族都有 `-in`（慢起）、`-out`（慢收）、`inout`（两头都慢）三种方向，**只写家族名 = inout**
- 十个家族：`sine` `quad` `cubic` `quart` `quint` `expo` `circ` `back` `elastic` `bounce`，加上 `linear` / `none` 回退匀速

| 想做什么 | 写什么 |
|---|---|
| 最柔和的缓入缓出 | `sine` |
| 日常首选、收尾利落 | `cubic-out` |
| 撞到终点回弹一下 | `back-out` |
| 像皮球落地弹几下 | `bounce-out` |
| 弹簧、抖幅最大 | `elastic-out` |
| 起步几乎不动，然后猛冲 | `expo-in` |

- 名字大小写、空格、下划线、连字符都不敏感：`Cubic Out`、`cubic_out`、`cubic-out` 等价；别名 `sin` / `ease` / `ease-in` / `quadratic` / `quartic` / `quintic` / `exponential` / `circle` 都能认
- 作用范围是组内每条动画的进度：`movePosition` 改的是贝塞尔参数 `u`，`controlSize` 改的是宽高插值比例；曲线形状本身不变，只是走得快慢不同
- `back` / `elastic` 的进度会短暂跑出 `0..1`，这正是过冲：窗口会冲过终点（或比起始点更靠后）再回来；尺寸同理，会先比目标更大再收
- 组里每条语句各自按自己的时间段做缓动，所以同一组里时长不同的两条动画不会错位
- `tangent` 只能写在顶层，组号必须已经由 `=<group:N>` 定义过；同一个组重复调整会报错
- 完整缓动表、公式和语法细节见 `SYNTAX.md`；示例谱面 `charts\easing-demo.txt`

### 报错文件

解析失败时，程序在谱面旁边写一份同名的 `.error.txt`（例如 `clock-demo.error.txt`），内容是时间、谱面路径、带行号的原因。改好以后重新载入，解析成功时会自动删掉这份文件。

`CoordUnits:percent` 时：`0.5, 0.5` 是虚拟桌面正中，`0.5, 0.5` 的宽高等于半个桌面；允许略大于 1 以便超出屏幕。多显示器时比例是相对**整块虚拟桌面**算的。

### 校验规则

- 时间必须 `t2 > t1`，且同一条轨道上**时间段不能重叠**（会报出是第几行）
- `movePosition` 至少要两组坐标，`controlSize` 必须正好两组宽高
- `addClock` 的 `number` 必须在 1~64 且不重复（0 是主计时器，不能定义）；参数只认 `number` / `start` / `duration` / `bpm`
- `adjustClock` 只能改 `bpm`，不能碰主计时器（`number: 0`），也不能改 `start` / `duration`（那是计时器的身份）
- `<clock=N>` 指向的计时器必须先用 `addClock` 定义；尖括号标记和 `Key:Value` 指令不能混用
- `=<group:N>` 只能挂在语句或块的收尾 `}` 上，N 取 1~64
- 陌生函数、括号没闭合、行不像 `Key:Value` 也不像调用，都会带行号报错

## 缓动

默认匀速（线性）。想要缓动，把语句打包成 `=<group:N>`，再用 `tangent(group: N, mod: …)` 换切线，可选 `sine` `quad` `cubic` `quart` `quint` `expo` `circ` `back` `elastic` `bounce`（各带 `-in` / `-out`），详见上面的切线小节和 `SYNTAX.md`。不想用切线时，也可以用贝塞尔控制点本身拧出速度变化，或者把一段动作拆成多段。

## 面板

启动 `bin\WindowsMove.exe`：

| 按钮 | 作用 |
|---|---|
| 载入谱面… | 选一个 `.txt`（也可以直接把文件拖进面板窗口） |
| 重新载入并播放 | 改完文本不用重启，点这个就重新解析再播 |
| 播放 / 暂停 | 从 0 开始按谱面走；再点一次停住 |
| 停止 | 停止并收掉当前播放 |
| 选择目标窗口 | 半透明十字准星，点哪个窗口就让哪个窗口动 |
| 倍速滑条 | 0.25x ~ 4.00x，实时改变时间轴推进速度 |

右侧信息区显示：谱面文件名、移动段/尺寸段数量、时长、时间与坐标单位、循环、目标窗口，以及实时进度和帧率。底部状态栏显示解析结果或出错原因（带行号）。

## 命令行

```
WindowsMove.exe                          打开面板
WindowsMove.exe --play charts\demo.txt   打开面板并立刻播放这个谱面
WindowsMove.exe --check charts\demo.txt  只解析并打印片段表和采样表，不开窗口
WindowsMove.exe --selftest               解析 + 采样 + 真实窗口播放自测
WindowsMove.exe --bench                  只测帧间隔（垂直同步是否稳在 60 fps）
WindowsMove.exe --info                   列出显示器与工作区
```

`--check` 会按计时器列出每条 `movePosition` / `controlSize` 的时间段和端点，再按 9 个时间点采样，用来确认谱面写对了没有：

```
  clock=0 (master, 5000 ms)
  movePosition  #0      0.0 -  4000.0 ms  3 pts  (346,540)  ..  (1574,540)

  clock=2 (1000 - 2200 ms, bpm 240)
    bpm ramp 1000 - 2200 ms: 240 -> 120
  controlSize   #0      0.0 -  1200.0 ms  576x324 -> 1037x583
```

采样表里 `-` 表示那一刻没有计时器在报告尺寸或位置。

`--bench` 连续等 200 次刷新，打印中位/平均/最差帧间隔和掉帧数：

```
composition: on, frames wait for vblank
frames: 195   median 16.65 ms (60.0 fps)   avg 16.65 ms
min 15.72   max 17.55   p95 17.20 ms   gaps >1.5x median: 0
```

## 快捷键

默认组合 `Ctrl+Alt+Shift`（`Ctrl+Alt` 常被显卡驱动占用，实测注册失败）。

| 快捷键 | 行为 |
|---|---|
| `+R` | 重新载入并播放 |
| `+P` | 播放 / 暂停 |
| `+S` | 停止 |
| `+Q` | 退出 |
| `+Left` / `+Right` | 吸附到左/右半屏 |
| `+Up` | 最大化 / 还原 |
| `+Down` | 居中到当前显示器工作区 |
| `+M` | 送到下一台显示器 |
| `+1..9` | 送到第 N 台显示器 |

## 构建

```
build.bat
```

产物 `bin\WindowsMove.exe`。脚本调用
`C:\Program Files\Microsoft Visual Studio\18\Community\VC\Auxiliary\Build\vcvars64.bat`，
参数 `/EHsc /std:c++20 /utf-8 /W4 /WX`（警告即错误），链接
`user32 gdi32 comctl32 comdlg32 shell32 winmm dwmapi`。
也可以用 `WindowsMove.sln`（MSBuild / VS 2026，PlatformToolset v145，SDK 10.0.26100.0）。

## 示例

- `charts\demo.txt`：毫秒 + 像素，直线段、三次贝塞尔段、两次缩放、收尾
- `charts\beat-demo.txt`：按 120 BPM 的拍子计时 + 比例坐标 + 循环
- `charts\percent-demo.txt`：毫秒计时 + 比例坐标和比例宽高
- `charts\clock-demo.txt`：三个计时器，子计时器带存在区间

## 源码结构

```
src/main.cpp            入口、参数解析、热键、垂直同步主循环、--check / --selftest / --bench
src/chart.h/.cpp        谱面解析（指令 + 函数调用）、贝塞尔求值、轨道采样
src/player.h/.cpp       播放器：QPC 时钟推进、倍速、循环，SetWindowPos 落地
src/ui.h/.cpp           面板：按钮、倍速滑条、目标选择器、拖放、状态栏
src/move_window.h/.cpp  显示器枚举、跨屏移动、半屏吸附、居中、最大化
src/legacy/             更早的版本（点击加路径点 / 鼠标录制 / 关键帧谱面），仅留档，不参与编译
```

## 自测做了什么

`--selftest` 的断言（失败会打印原因并以非 0 退出）：

1. `movePosition` 两点 = 直线，`500 ms` 处正好是中点，段外保持终点
2. 四点三次贝塞尔，`500 ms` 处必须是 `(150,225)`（对称控制点的理论值）
3. 第一段开始之前不能报告位置（窗口不会被提前挪走）
4. `controlSize`：中点 `600×450`、终点 `800×600`、之后保持
5. `CoordUnits:percent`：`0.75,0.75` 落在桌面 75% 处，`0.5,0.5` 宽高是半个桌面
6. `Units:beat` + `BPM:120`：4 拍 = 2000 ms
7. 时间段重叠、`controlSize` 参数个数不对、括号没闭合、结束时间早于开始、陌生函数、乱写的行 —— 全部要带行号拒绝
8. `addClock` + `<clock=2>`：子计时器只在 `1000~2000 ms` 内报尺寸，区间中点 `450×300`
9. 子计时器 `bpm: 240` 在主计时器 120 BPM 下 4 拍只用 1000 ms 走完
10. `adjustClock` 改主计时器、改 `start`/`duration`、改不存在的计时器 —— 全部拒绝且提示对得上
11. 子计时器语句超出它的寿命 —— 只截断，不报错
12. 操作组 `=<group:N>`：语句级标记、整块标记、只有标记没有语句 —— 组数和成员数要对得上，组号 0 与挂在 `addClock` 上要报错
13. `tangent(group: 1, mod: sine)`：`250 ms` 处走到 `x=159`（线性会是 200，正弦是 14.6%），中点仍是 300，没打组的轨道保持线性
14. 其它曲线在同一段 `100→500` 上的取值：`cubic-out` 到 331、`back-in` 到 74（退到起点之前，过冲生效）、`elastic-out` 到 465、`bounce-out` 到 289
15. `tangent` 写错的 `mod`、指向不存在的组、对同一组调整两次 —— 全部拒绝
16. 显式组区间 `=<group:1, 0, 2000>`：1000 ms 的位移和 1600 ms 的尺寸共用一条正弦时间轴，500 ms 处 `x=217`、`w=418`，到 2000 ms 一起停在 `500/500`
17. 隐藏探针窗口真跑一遍：终点中心 `(400,900)`、尺寸 `600×400`
18. 只有 `movePosition` 的谱面，窗口尺寸完全不改
19. 只有 `controlSize` 的谱面，窗口左上角不动、尺寸到位

实测输出：

```
[OK] movePosition parsed: 1 segment(s), 1000 ms
[OK] straight line: (100,100) -> (300,100) -> (500,100), holds after
[OK] cubic Bezier midpoint at 500 ms -> (150,225)
[OK] before the first movePosition nothing is reported
[OK] controlSize: 400x300 -> 600x450 -> 800x600, holds after
[OK] percent chart: (1440,810) 960x540 on a 1920x1080 desktop
[OK] beats: 4 beats at 120 BPM = 2000 ms
[OK] rejected (overlapping movePosition): 第 3 行：movePosition 的时间段和前一段重叠了
[OK] rejected (controlSize arity): 第 2 行：controlSize 需要写成 controlSize(t1, t2, w0, h0, w1, h1)，宽高固定两组
[OK] rejected (unclosed parenthesis): 第 2 行：“movePosition(” 没有闭合的“)”
[OK] rejected (end before start): 第 2 行：movePosition 的结束时间必须大于开始时间
[OK] rejected (unknown function): 第 2 行：不认识的函数 “flyTo”
[OK] rejected (garbage line): 第 2 行：无法识别，指令要写成 Key:Value，动作要写成 movePosition(...)
[OK] addClock + <clock=2>: size only inside 1000-2000 ms, midpoint 450x300
[OK] clock bpm 240 on a 120 bpm master: 4 beats done at 1000 ms
[OK] rejected: adjusting the master clock
[OK] rejected: changing a clock's identity
[OK] rejected: adjusting an undefined clock
[OK] statement longer than its clock is cut where the clock ends
[OK] groups: 1 has 2 statements, block tagged =<group:2>
[OK] rejected: group number 0
[OK] rejected: tag on addClock
[OK] rejected: tag on the opening brace
[OK] tangent sine: 250 ms -> x=159, midpoint 300, untagged track stays linear
[OK] easing cubic-out: 250 ms -> x=331
[OK] easing back-in overshoots backwards: 250 ms -> x=74
[OK] easing elastic-out: 250 ms -> x=465
[OK] easing bounce-out: 250 ms -> x=289
[OK] rejected: unsupported mod
[OK] rejected: group that does not exist
[OK] rejected: duplicate tangent
     probe starts at (200,150) 400x300
     after playback: (100,700) 600x400  centre (400,900)
[OK] window ended on the last control point at the last size
[OK] position-only playback kept the window at 600x400
[OK] size-only chart resized in place to 500x350

[PASS] (0 failure(s))
```

## 设计取舍

- **函数调用式语法**：位置和尺寸各是一条时间轨道，`movePosition` 天然表达"沿曲线走"，比一帧一帧写关键点更省字
- **贝塞尔而不是样条**：控制点直接决定形状，调整只动数字；代价是"经过某点"要靠拆分曲线实现
- **两条轨道分开**：缩放和移动互不影响，没写 `controlSize` 的谱面绝不会改窗口大小
- **计时器是一等角色**：`clock=0` 是基准，子计时器由 `addClock` 声明、用 `<clock=N>` 挂语句，各有自己的起点、寿命和 bpm；后声明的覆盖先声明的，同一段动作可以整块搬到另一个计时器上
- **每帧等一次屏幕刷新**：播放时主循环先把消息排空，推进一帧再 `DwmFlush()` 等下一个垂直同步；位置由 QPC 时钟算出，而不是由定时器累加
- **缓动烘进语句里**：`tangent` 在解析结束时把 mod 写进组内每条段的 `ease` 字段，播放时只做一次查字段，不在每帧里找组
- **位置没变就不动窗口**：`SetWindowPos` 是跨进程同步调用，停留段里的重复调用会被跳过
- **不给隐式的"动最前面的窗口"**：目标要么写在 `Target:` 里，要么用手点

## 已知限制

- 单屏实测（1920×1080），跨屏相关功能在单屏下只会回到同一块屏
- 帧节奏跟着显示器走（60 Hz 时 60 fps）；关掉 DWM 合成（极少数老系统）时退化为定时休眠推进，精度降到毫秒级
- 目标是窗口中心跟随谱面坐标，窗口被系统改动（如最大化）后中心会偏，播放前会自动还原最大化
- `CoordUnits:px` 是物理像素；目标窗口若自身 DPI 不感知，系统会跟它做虚拟化，看到的数值可能和它自报的客户区不一样
- 调试时可设环境变量 `WINDOWS_MOVE_TRACE=<文件路径>`，播放时逐帧写入 `时间,x,y,w,h,是否带尺寸`
