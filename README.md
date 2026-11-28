# WindowsMove

用「谱面」驱动窗口运动的 Win32 小工具：像音游读 `.aff` 一样读一个 `.txt`，按里面写好的时间轴把**任意一个真实窗口**一步步移过去、缩放到目标尺寸。纯 C++20 + Win32 API，无第三方依赖。

## 编译与运行

```bat
build.bat                                     :: 生成 bin\WindowsMove.exe（VS 2026 / v145 / x64）
bin\WindowsMove.exe                           :: 打开面板，加载谱面后播放
bin\WindowsMove.exe --check charts\demo.txt   :: 只解析 + 采样，不动窗口
bin\WindowsMove.exe --selftest                :: 自测
```

Release 用 `MSBuild WindowsMove.sln /p:Configuration=Release /p:Platform=x64`。

## 一个最小谱面

```
Target:MoveTarget
Units:ms
CoordUnits:percent
Duration:4000

movePosition(0, 1800, 0.2, 0.2, 0.8, 0.2, 0.8, 0.8)
controlSize(1800, 2600, 0.5, 0.5, 0.3, 0.3)
```

`movePosition` 每两个数是一个控制点：2 点是直线、3 点二次贝塞尔、4 点三次贝塞尔；`controlSize` 给起点/终点的宽高。大小写不敏感，`#` 和 `//` 到行尾是注释。

## 灵感来源

- **谱面逻辑**：Arcaea —— 用一份带时间轴的谱面（`.aff` 那种思路）驱动动画，配合操作组、缓动切线来做「手感」。
- **程序功能**：Rhythm Doctor —— 用「节奏事件」去操控画面上的东西做演出，这里是拿真窗口代替贴图。

`charts\parabola-demo.txt` 是这两点最小的结合：窗口从左上角平抛出去（二次贝塞尔正好是精确抛物线），落到右下角后砸扁。（记得先把里面的 `Target:` 改成你要折腾的窗口标题。）

## 文档

- **`SYNTAX.pdf`** —— 完整语法说明：头部指令、坐标/时间单位、贝塞尔、尺寸动画、计时器（`addClock` / `<clock=N>` / `adjustClock`）、操作组与组时间区间、`tangent` 缓动家族、报错规则、调试方法。同名 `SYNTAX.md` 是它的 markdown 源。
- `charts\` —— 可直接 `--check` / `--play` 的示例谱面（基础、beat 单位、百分比坐标、计时器、操作组、缓动对照、`parabola-demo` 平抛摔扁、`state-demo` 一句同时改位置和尺寸、`window-demo` 多窗口声明、`window-scope-demo` 用 `<window=(…)>` 指定动作打给哪个窗口、`clock-priority-demo` 计时器优先级抢戏、`animate-demo` 用 `animateParameter` 只动一个参数）。
- `HANDOFF.txt` —— 交接文档：源码结构、构建陷阱、常见坑、待办。
