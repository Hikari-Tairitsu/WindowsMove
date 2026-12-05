# WindowsMove

用「谱面」驱动窗口运动的 Win32 小工具：像音游读 `.aff` 一样读一个 `.wmc`，按里面写好的时间轴把**任意一个真实窗口**一步步移过去、缩放到目标尺寸。纯 C++20 + Win32 API，无第三方依赖。

## 编译与运行

```bat
build.bat                                     :: 生成 bin\WindowsMove.exe（VS 2026 / v145 / x64）
bin\WindowsMove.exe                           :: 打开面板，加载谱面后播放
bin\WindowsMove.exe --check charts\basic\hello.wmc   :: 只解析 + 采样，不动窗口
bin\WindowsMove.exe --compile charts\basic\hello.wmc :: 编译成 charts\basic\hello.wmb（给播放器读的轨迹表）
bin\WindowsMove.exe --play charts\basic\hello.wmb    :: 直接播放编译文件
bin\WindowsMove.exe --diff charts\basic\hello.wmc    :: 两种播放模式互相对撞，量偏差
bin\WindowsMove.exe --plugins                 :: 插件装了什么、提供了什么、加载有没有问题
bin\WindowsMove.exe --selftest                :: 自测
```

插件是真正的 DLL，装在 `bin\plugins\`，安装单是同目录的 `plugins.txt`（一行 `名字 = 文件.dll`）。目前随构建产出三个：`basic-shapes` 提供 `star` / `ngon` / `arrow` / `cross` 四个形状和一条 `basicRow(…)` 语句；`path-move` 提供 `bezierMove(…)`，把贝塞尔轨迹直接交给内核编译成 move 轨道；`easings` 提供整套缓动曲线（`sine` / `cubic` / `back` / `elastic` / `bounce` … 共 53 个名字），喂给 `tangent(group: N, mod: …)`。内核不认识这些名字——**包括缓动：内核自己只认 `linear`**。插件能加的东西有四类：形状（`shape.*`）、语句（`statement.*`）、轨迹（`track.*`）、曲线（`function.*`）；采样精度不在此列——那是内核的。

内核为插件准备的是**一整套公共设施**：坐标系（`<transform>` / `<reference>`）、计时器、窗口作用域、操作组、采样精度。插件借这些成事，不需要自己造一套，也不该自己造一套。操作组（`=[group:N]`）就是典型的例子：它留在内核里不是因为"最基本"，而是因为它可组合——区间、缓动、多条轨迹一齐起落，插件交出的曲线挂上去就和手写轨迹一样。

`function.*` 是这套划分里最干净的一刀：曲线是纯函数（时间进度进、动画进度出），内核负责采样，所以插件只贡献数学，不碰窗口、不碰时间轴。代价是谱面要先 `#plugin easings(1.0)` 才能用这些名字；好处是这类插件永远不可能把播放器搞坏，`.wmb` 里存的仍是采样好的矩形。

Release 用 `MSBuild WindowsMove.sln /p:Configuration=Release /p:Platform=x64`。

## 两种播放模式：同一份语言，两套时间表

谱面是给人写的，播放器要的是「某一毫秒，某个窗口在哪、多大」。这句话有两条实现路径，行为必须一致：

- **program 模式**（`.wmc`）：文本只解析一次，缓动、参考窗口解算、对象参数每帧现算。编辑期用它——改完文本点「重载」就生效，插件和 `animateParameter` 全程有效。
- **table 模式**（`.wmb`）：整份时间轴在编译期冻结成轨迹表，播放阶段只做查表 + 插值。不解析、不求值、不碰插件，拿到哪台机器上都一样，适合发布。

两者共用同一份对象装配逻辑（`src\framesource.cpp`），差别只在数字从哪来。`--diff` 会同时构造两个 source 逐点对撞，量出位置、尺寸、对象几何的偏差；`--selftest` 里也有一条 `modes` 专门守这个不变量。

## 一个最小谱面

```
Target:MoveTarget
Units:ms
CoordUnits:percent
Duration:4000

movePosition(0, 1800, 0.2, 0.2, 0.8, 0.2, 0.8, 0.8)
controlSize(1800, 2600, 0.5, 0.5, 0.3, 0.3)
```

`movePosition` 每两个数是一个控制点：2 点是直线、3 点二次贝塞尔、4 点三次贝塞尔；`controlSize` 给起点/终点的宽高。大小写不敏感；注释只有 C/C++ 两种（`//` 到行尾、`/* … */` 跨行），`#` 是预处理指令标记——`#plugin` 就在谱面第一行声明要用哪些插件。

## 灵感来源

- **谱面逻辑**：Arcaea —— 用一份带时间轴的谱面（`.aff` 那种思路）驱动动画，配合操作组、缓动切线来做「手感」。
- **程序功能**：Rhythm Doctor —— 用「节奏事件」去操控画面上的东西做演出，这里是拿真窗口代替贴图。

`charts\basic\hello.txt` 是这两点最小的结合：窗口从左上角平抛出去（二次贝塞尔正好是精确抛物线），落到右下角后砸扁。（记得先把里面的 `Target:` 改成你要折腾的窗口标题。）

## 文档

- **`SYNTAX.pdf`** —— 完整语法说明（含第 10 节「编译中间文件：.txt → .wmb」）：头部指令、坐标/时间单位（全局 `Units` / `CoordUnits` + 单个值的 `ms` / `s` / `m` / `bt` / `px` / `pt`）、贝塞尔、尺寸动画、计时器（`createClock` / `<clock=N>` / `adjustClock`）、操作组与组时间区间、`tangent` 缓动家族、坐标系（`<reference=N>` 含 `screen` / `-1`、`<transform:(起点,终点)>` 里的 `window(-1)`、窗口可选 `anchor` 锚点）、两条轨迹的过渡 `<… transform=(A,B) …>{…}~>{…}`、窗口绑定 `bindWindow`（绑定真实窗口 / `target: self` 自行生成 / 留空）、显示对象 `createObject` / `showObject`（对象只有 `size` / `position` / `fill` / `border` / `text` / `shape` 六组参数：`createColor` 提供纯色与 `linear` / `radial` / `surround` 渐变、`fill.type:img` 图片填充、边框线型、字体、`anchor` / `center` 分离、`position.layer`；`animateParameter` 支持 `object[1].scale`、`object[1].shape.radius`、`window[0].x` 这类点路径）、报错规则、调试方法。同名 `SYNTAX.md` 是它的 markdown 源。
- **六组对象写法** —— `createObject` 只有 `size` / `position` / `fill` / `border` / `text` / `shape` 六组参数，没有别的写法可切；模板用 `template:` 加扁平模板参数，要写六组就放进 `override`。示例 `charts\window\object-grouped.txt`（六组 + 三种渐变 + 图片填充 + 虚线边框 + 旋转），详见 SYNTAX 5.4。
- `charts\` —— 可直接 `--check` / `--play` 的示例谱面，清单见 `charts\README.md`；旧写法的示例与旧源码整体收在 `archive\2026-12-04-pre-grouped\`
- 操作面板 —— 载入 / 重载 / 播放（暂停、继续）/ 编译；进度和倍速都是「滑条 + 输入框」，填数字回车就能精确跳转或改倍速（详见 SYNTAX 第 10.4 节）
- `HANDOFF.txt` —— 交接文档：源码结构、构建陷阱、常见坑、待办。


