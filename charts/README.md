# 示例谱面

`charts\` 下只剩当前语法（六组对象）能跑的谱面。旧写法的 27 份示例连同旧源码一起收在
`archive\2026-12-04-pre-grouped\`，不参与构建，也不在 `--check` 的遍历范围内。

谱面文件的专用后缀是 **`.wmc`**（`WindowsMove Chart`）。`.txt` 仍然能读，属于过渡期的
兼容，不写进文档示例。

| 文件 | 内容 |
| --- | --- |
| `basic\hello.wmc` | 最小谱面：只有 `movePosition` + `controlSize`，没有对象 |
| `window\object-grouped.wmc` | 六组对象全要素：铺底、linear 90°、radial、surround、图片填充、旋转 + `center`、竖排双点划线、`template` + `override` |
| `demo\modules.wmc` | 模块玩法：`#include <core>` + `using namespace core`，颜色与形状都从库里借 |
| `demo\shapes-any.wmc` | 任意形状：顶点表、路径命令（带洞）、生成函数、行内写法与描边 |
| `demo\shape-morph.wmc` | 形状会动：生成函数的参数写进 `animateParameter`，连续参数滑、整数参数跳 |
| `demo\shape-blend.wmc` | 形状互变：`parameter: object.shape` + `value: (identity, …)`，align 与 field 两种做法并排 |
| `demo\plugin-star.wmc` | 插件形状：`pentagram` 来自内置插件 `star-pack`，尖数 5 → 9 → 5 |
| `demo\plugin-syntax.wmc` | 插件语法：一行 `basicRow(…)` 被插件 `basic-shapes` 展开成两排形状与对象，动画照常写 |
| `demo\param-tuple.wmc` | 多元组：一条 `animateParameter` 同时驱动 x / y / scale / transparent，和一行一通道完全等价 |
| `demo\plugin-path.wmc` | 插件写轨迹：`bezierMove(…)` 来自 `path-move`，交数字给内核，编译成 move 轨道，播放器零改动 |
| `demo\plugin-transform.wmc` | 插件轨迹 + 坐标系：单条 `<transform:(A,B)>` 随曲线滑过去，两块 `}~>{` 各读各的系统 |
| `demo\easing-curves.wmc` | 缓动是插件：六条同起同止的轨迹只有 `mod` 不同（linear / sine / cubic-out / back-out / elastic-out / bounce-out），外加一条尺寸轨道 |
| `window\images\bg.png` | `object-grouped.wmc` 里 `fill: (type: img, …)` 用的示例图 |

跑法：

```
bin\WindowsMove.exe --check charts\basic\hello.wmc
bin\WindowsMove.exe --check charts\window\object-grouped.wmc
bin\WindowsMove.exe --play  charts\window\object-grouped.wmc
```

`object-grouped.wmc` 用 `space: view` 挂在 0 号舞台窗上，所以坐标是窗口客户区比例；
想看得清楚就整屏播放。`basic\hello.wmc` 直接把 `Target:` 改成你要折腾的窗口标题。

## 模块与生成函数

谱面当编程语言用：编译器只负责编译，预制对象放在库里（`lib\`），用 `#include` 引进来。

```
#plugin glow(1.2+)                 这张谱面要用插件 glow，版本至少 1.2
#module core                       这个文件是模块 core
#include "util.wmc"                同级目录里的文件
#include <core>                     库搜索路径：<exe>\lib、<谱面>\lib、%WINDOWS_MOVE_PATH%
#define purple=createColor(type: pure, rgb: "#A78BFA")
using namespace core;              // 省掉 core:: 前缀
using core::purple;                // 只省掉这一个名字
using core as c;                   // 给模块起别名，作用范围同 C++（块内有效）
```

`#` 开头的都是预处理指令，必须排在所有语句前面；注释只有 C/C++ 两种，别再用 `#` 写注释——那会被当成未知指令直接报错。

`#define 名字=生成函数(参数…)` 定义的是**模块里的一个对象**，不是文本宏：
生成函数（`createColor` / `createWindow` / `createObject` …）决定它是什么。`color[0]`、`window[1]`
那套编号只属于谱面自己，库里不写 `index`。

被 `#include` 的文件只允许 `#module` / `#include` / `#define` / `using`，写谱面语句会报错。

## 形状也是对象

`shape` 不只是 `createObject` 的第六组参数，它自己就是一个能声明、能共享的对象：

```
createShape(index: 0, type: rounded, radius: 0.08)    谱面自己声明，编号归谱面
createObject(index: 1, … shape: 0)                     引用它
createObject(index: 2, … shape: core::pill)            引用库里的形状
createObject(index: 3, … shape: (type: round))         行内写，一次性形状
```

`type` 是 `rectangle` / `round` / `rounded`；`radius` 只对 `rounded` 有意义（`round` 带半径
就是那个半径的圆），裸数字按 `CoordUnits` 走，`px` 是绝对像素，`pt` / `%` 是按短边比例。

模块里一样写 `#define pill=createShape(type: rounded, radius: 0.5)`，谱面第一次提到
`shape: pill` 时才分配编号，同一张谱面里再提还是同一个——和颜色一条规矩。
对象自己写 `radius:` 会盖掉形状带来的半径。

## 任意形状

`rect` / `round` / `rounded` 之外还有三种写法，三者编译成同一张路径表（0~1 的盒子坐标），
所以填充、渐变、描边、图片裁剪、缩放动画完全一致：

```
type: polygon, points: ((0.08, 0.96), (0.5, 0.06), (0.92, 0.96))        顶点表
type: path, path: "M0.5,0 L1,0.5 L0.5,1 Z M0.5,0.32 …"                  路径命令，第二个 M 挖洞
type: star, points: 5, inner: 0.42                                      生成函数（插件）
```

内置生成函数：`star`（`points` / `inner` / `start`）、`ngon`（`sides` / `rotate`）、
`arrow`（`shaft` / `head`）、`cross`（`arm`）。库里也备了 `triangle` / `diamond` / `ring` /
`star5` / `hexagon` / `arrow` / `plus`，直接 `shape: star5` 就能用。

演示谱面：`charts\demo\shapes-any.wmc`（三种写法各来一遍，外加描边与外轮廓）。

## 插件提供的形状与语句

形状不必写死在程序里。插件在 `include\wmove_plugin.h` 的 C 契约下注册，把自己
的几何在编译期烘焙成路径命令，之后和内建形状没有任何区别——一样能填充、描边、
缩放、随参数动、编译进 `.wmb`。

```
#plugin star-pack(1.0+)                                  声明：不写就用不到
createObject(… shape: (type: pentagram, spikes: 5, inner: 0.382))
```

`star-pack` 是内置插件，提供 `pentagram`（`spikes` 尖数 / `inner` 内外半径比）。
谱面里没声明它时，编译器会直接说「形状 “pentagram” 由插件 “star-pack” 提供，
谱面最前面写 #plugin star-pack」，而不是含糊的“不认识”。

插件还能往 `.wmb` 里放自己的一段数据（`emit_chunk`），代价是必须同时提供读回
入口（`read_chunk`）：读不回来就拒绝打开这份文件，不会带着缺口播放。

演示谱面：`charts\demo\plugin-star.wmc`（左边静态五角星，右边尖数 5 → 9 → 5，
参数动的时候插件被反复问，内核只负责搬运结果）。

`star` / `ngon` / `arrow` / `cross` 现在是**外置插件** `basic-shapes` 提供的，
不再是内建生成函数：DLL 在 `bin\plugins\basic-shapes.dll`，安装单是
`bin\plugins\plugins.txt`，`--plugins` 能看到它装了什么、有没有问题。把 DLL 和
安装单里那一行都删掉，这四个名字就从这个语言的词表里消失。

插件也能给**语法**：`charts\demo\plugin-syntax.wmc` 里的一行

```
basicRow(index: 10, object: 20, y: 0.20, size: 0.16, gap: 0.04, color: 1)
```

内核里没有这个动词。解析器遇到不认识的动词会去问已启用的插件，插件返回八行
`createShape` / `createObject` 文本，内核原地替换再照常解析——所以那一行之后
的对象照样能写 `animateParameter`、照样能编译成 `.wmb`。这条通道只认内核已有
的动词，翻译成什么、参数怎么写，全由插件负责。

`src\shapegen.h` 是形状注册的接口，`src\shapegen.cpp` 只管注册表；形状本身在插件里。

插件还能自己写**轨迹**：`charts\demo\plugin-path.wmc` 里的

```
bezierMove(0, 2600, 0.14, 0.20, 0.30, -0.10, 0.50, 0.62, 0.78, 0.20)
```

两个时间加 2~4 对坐标，来自外置插件 `path-move`。插件交的是数字，内核把它当
一条 `movePosition` 处理（单位、`<reference=N>`、`<transform>`、`=[group:N]`
照旧），然后按内核自己的 `stepMs` 铺成 `.wmb` 里的 move 轨道——播放器完全
不知道有插件。这条通道存在的理由是：`animateParameter` 是过点的直线，曲线
不能拆成它，形状会变。

坐标系两种写法它都吃，见 `charts\demo\plugin-transform.wmc`：

```
<window=(0), transform=(screen, window(2))>                  一条曲线从 screen 读到 window(2)
bezierMove(…)

<transform:(screen, window(1))>{ bezierMove(…) }~>{ bezierMove(…) }   两块各读各的系统
```

尖括号一律写在行首、单独一行（管下面那句）或紧跟 `{`（管整块）；写在语句后面是错的。
只有一条硬规矩：坐标原点不能是这条轨迹自己正在动的窗口——窗口在哪由曲线决定，
"相对自己"没有答案，写错直接报错。

挂 `=[group:N]` 也照旧：轨迹进了 move 表之后，操作组的区间、缓动、整体起落全都作用在
它身上，和手写轨迹没有区别。`charts\demo\plugin-path.wmc` 里没有演示这条，因为它是内核
给所有轨迹的公共设施，不是插件要操心的事。

## 缓动曲线也是插件

`tangent(group: N, mod: …)` 那一族的曲线现在全在外置插件 `easings` 里，内核自己只剩
`linear`（和它的同义写法 `none`）。谱面要用它们就得先声明：

```
#plugin easings(1.0)

movePosition(0, 2200, 0.04, 0.365, 0.82, 0.365)=[group:3]
tangent(group: 3, mod: cubic-out)
```

曲线是纯函数（`u` 进、动画进度出，返回值可以超出 0~1 做过冲），内核负责采样，所以：

* 播放器完全不需要这个插件——`.wmb` 里存的还是采样好的矩形，table 档照旧；
* 曲线名要 `#plugin` 才认得出来，没声明时编译器会说「这个曲线由插件 … 提供」，
  而不是含糊的"不认识"（内核自己只有 `linear`，这个也直说）；
* 组上挂什么曲线，组内所有成员就按什么走——轨迹、尺寸、`animateParameter`、两条轨迹的
  交叉淡入都一样（`transform` 家族只是"最适合权重"的那一档，不再是唯一能用的）。

演示谱面：`charts\demo\easing-curves.wmc`（六条同起同止、只有 `mod` 不同的轨迹并排跑）。

## 形状会动

生成函数的参数可以进 `animateParameter`，几何每帧按新参数重算：

```
animateParameter(0, 1200, object: obj(1), parameter: object.shape.inner, value: (0.42, 0.10))
animateParameter(0, 3000, object: obj(2), parameter: object.shape.sides, value: (3, 8))
```

* 参数名由生成函数自己解释；写成**小数**就连续插值，写成**整数**就取整、一档一档跳。
* 只对生成函数形状有效，且这个形状只能被一个对象引用（共用一份要改参数就另开一份）。
* program 档每帧调生成函数；table 档读 `.wmb` v12 里烘好的轨道，播放期不碰插件。
  `--diff` 会连轮廓一起比对，两档必须一致。

演示谱面：`charts\demo\shape-morph.wmc`（星芒变胖瘦、多边形跳边数、箭头与十字变粗、六边形自转）。

## 形状之间变形

整个形状是一组参数：`parameter: object.shape`，`value:` 的两端各写一个形状，`identity` 是「执行到这一句那一刻对象的形状」。

```
createShape(index: 0, type: star, points: 5, inner: 0.42)

animateParameter(0, 1200, object: obj(1), parameter: object.shape,
                 value: (identity, ngon(sides: 7)))
```

* 两端可以写 `identity`、`shape[N]`，或者内联一个 `ngon(sides: 7)`；只写一两端也行。
* `identity` 会接住紧邻的前一段的终点，所以写成 `(identity, …)` 的两段天然串起来；没有前一段时才是 `createObject` 里那份额。回程要写 `shape[0]`，因为这时候 `identity` 已经是新形状了。
* 两端就是谱面写的轮廓本身，不是近似，所以静止态与动画首尾都精确。
* `type: align`（默认优先）建立对应后逐点插值：尖角保持尖，对 blend 线性，体积最小；
  两边子路径数不同时自动退到 `type: field`：混距离场再抽等值线，洞可以张开或消失，代价是尖角变圆、轨道大一个量级。
* 一个形状只能被一个对象变形（轨道按形状存），要各变各的就各写一份 `createShape`。

演示谱面：`charts\demo\shape-blend.wmc`（星 → 七边形、十字 → 箭头、带洞方块 → 六边形）。

## 旧示例

`archive\2026-12-04-pre-grouped\charts\` 里那 27 份是 pre-grouped 时代的写法。其中 9 份
（`object-*.txt`、`units.txt`、`sweep-reveal.txt`）用了扁平对象参数 / `createShape` / `value:`，
现在会直接报错，例如：

```
[FAIL] 第 13 行：createColor：createColor 不支持参数 “value”
```

另外 20 份不含对象语句（`orbit-demo` / `showcase-*` / `animate-demo` / `easing-demo` /
`parabola-demo` / `group-demo` / `percent-demo` / `state-demo` / `beat-demo` / `clock-*` /
`bind-demo` / `damped-transform` / `reference-demo` / `self-demo` / `transform-demo` /
`window-*`），在新解析器下仍能通过 `--check`，需要时直接从 archive 里拷回来用。

想跑回旧代码本身：`git worktree add ..\WindowsMove-pre-grouped archive-pre-grouped`。