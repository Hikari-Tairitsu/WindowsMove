# charts 示例谱面

每个文件都能直接 `WindowsMove.exe --check <文件>` 验证，`--play` 时记得先把 `Target:` 改成你自己窗口的标题（标题含空格也可以）。

按主题分了四个子目录，只有两个“全家桶”留在根目录。

## 根目录：看全貌

| 文件 | 时长 | 演示什么 |
| --- | --- | --- |
| `showcase-30s.txt` | 30 s | 四窗编舞：排队入场、主窗坠落砸扁回弹、三窗椭圆公转、炸散收线、左右摆、layer 叠塔、12 拍左右弹跳、animateParameter 收尾 |
| `showcase-15s.txt` | 15 s | 语法总览：addWindow（含 0 号主窗口）、计时器 + priority、操作组与 tangent、controlState、贝塞尔平抛、controlSize、animateParameter（单轴 / 宽高 / bpm）、窗口作用域与块嵌套 |
| `orbit-demo.txt` | 8 s（循环） | 公转套公转：0 号当钉子，1 号大窗绕它转（clock 1，8 拍/圈），2 号小窗绕 1 号转（clock 2，快 3 倍）；第 4~12 拍 `adjustClock` 把转速翻倍 |

想快速看全貌就从 `showcase-15s.txt` 开始，它的每一段都有注释说明用到的语法。

## `basic/`：最短的骨架

| 文件 | 时长 | 演示什么 |
| --- | --- | --- |
| `demo.txt` | 2 s | 最小可用谱面：movePosition + controlSize（也是所有验收默认用的冒烟谱） |
| `percent-demo.txt` | 2 s | `CoordUnits: percent` 百分比坐标 |
| `state-demo.txt` | 2 s | `controlState`：一句同时改位置和尺寸 |
| `group-demo.txt` | 3 s | 操作组 `=[group:N]` 的时间轴与成员共用 |
| `units.txt` | 8 s | 局部单位：整体 `beat` + `percent`，局部 `2s` / `0ms` / `100px` / `0.5pt` / `4bt`；对象不写 `window`，窗口移动只裁切屏幕文字 |

## `clock/`：时间和拍子

| 文件 | 时长 | 演示什么 |
| --- | --- | --- |
| `beat-demo.txt` | 4 拍 | `Units: beat` 按拍子写时间 |
| `clock-demo.txt` | 4 s | 子计时器 addClock / adjustClock / duration |
| `clock-priority-demo.txt` | 2 s | 两个计时器抢同一段时间时，priority 大的说话 |

## `window/`：窗口、图层、绑定、参考系

| 文件 | 时长 | 演示什么 |
| --- | --- | --- |
| `window-demo.txt` | 3 s | addWindow 多窗口声明、layer 图层 |
| `window-scope-demo.txt` | 4 s | `<clock=N, window=(A,B)>` 单条 / 块级 / 嵌套 / 默认 0 |
| `bind-demo.txt` | 4 s | bindWindow：0/1 号按标题绑定、2 号故意留空（空窗口动作不显示）；面板手动绑定 |
| `self-demo.txt` | 5 s | `bindWindow(target: self)`：三个窗口全由播放器自行生成，不用提前开窗，点播放就演 |
| `object-demo.txt` | 8 s | `addObject`：`space: view` 往自建窗客户区里写标题 / 副标题 / 中文，窗口移动缩放时文字跟着走 |
| `object-show.txt` | 12 s | 对象的出场与动画：对象用 `space: view` 挂在窗口，`showObject` 让同一物件在三个窗口间切换、同时出现在两窗，`animateParameter(object: obj(N))` 驱动游标走过 |
| `object-cross-window.txt` | 10 s | 跨窗口渲染：对象默认屏幕绝对坐标，`showObject` 指定的三扇窗只是取景框，各自裁出长句的一段；窗口全程不动，对象自己在屏幕上平移 |
| `object-style.txt` | 6 s | 对象样式：`addColor` / `addShape` 资源、圆角矩形 / 椭圆 / 双色文字、`transparent` 与 `degree` 旋转；纯形状对象不带文字 |
| `object-path.txt` | 5 s | 点路径参数动画：`window[0].x`、`object[0].scale`、`object[0].shape.radius`、`object[1].shape.width` / `height`、`degree`、`transparent`；编号统一用方括号 |
| `object-grouped.txt` | 6 s | 六组写法（`Syntax: grouped`）：`size` / `position` / `fill` / `border` / `text` / `shape`，`colorGroup` 自定义色标 + `colorTemplate` 预设、linear / radial / surround 三种渐变、图片填充（`images/bg.png`）、五种边框线型、`anchor` 与 `center` 分离、`position.layer`、模板 `rounded` + `override` |
| `sweep-reveal.txt` | 6 s | 单窗扫掠：窗口从对象左侧扫到右侧，再把右边缘固定在对象右边、宽度向左拉长，最后完整露出对象 |
| `reference-demo.txt` | 4 s | `<reference=N>` 相对坐标：坐标 = 参考窗口中心 + 偏移，子窗口跟着母窗口跑 |
| `transform-demo.txt` | 6 s | `<… transform=(screen, window(0)) …>{ … }~>{ … }` 两条轨迹过渡：同一窗口从屏幕坐标换到「相对 0 号窗口」，`tangent(mod: transform)` 调缓急 |
| `damped-transform.txt` | 6 s | x 轴匀速向右 + y 轴阻尼振动：贝塞尔控制点拟合阻尼正弦，两条轨迹分别用屏幕坐标与「相对锚点窗口」，中途换系不跳变 |

## `animate/`：缓动与参数动画

| 文件 | 时长 | 演示什么 |
| --- | --- | --- |
| `easing-demo.txt` | 3 s | 同一段位移、不同 tangent 缓动的对照 |
| `parabola-demo.txt` | 3 s | 平抛 + 摔扁（二次贝塞尔 = 精确抛物线） |
| `animate-demo.txt` | 2 s | animateParameter：object / parameter / value，单轴 x、y、宽高、计时器 bpm |

`.wmb` 是编译产物（`--compile` 生成、同名同目录），不进 git；`charts/` 下的 `.wmb` 跟着对应 `.txt` 一起挪了位置。
