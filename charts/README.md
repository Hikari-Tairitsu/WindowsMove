# charts 示例谱面

每个文件都能直接 `WindowsMove.exe --check <文件>` 验证，`--play` 时记得先把 `Target:` 改成你自己窗口的标题（标题含空格也可以）。

| 文件 | 时长 | 演示什么 |
| --- | --- | --- |
| `showcase-15s.txt` | 15 s | 语法总览：addWindow（含 0 号主窗口）、计时器 + priority、操作组与 tangent、controlState、贝塞尔平抛、controlSize、animateParameter（单轴 / 宽高 / bpm）、窗口作用域与块嵌套 |
| `demo.txt` | 2 s | 最小可用谱面：movePosition + controlSize |
| `percent-demo.txt` | 2 s | `CoordUnits: percent` 百分比坐标 |
| `beat-demo.txt` | 4 拍 | `Units: beat` 按拍子写时间 |
| `state-demo.txt` | 2 s | `controlState`：一句同时改位置和尺寸 |
| `clock-demo.txt` | 4 s | 子计时器 addClock / adjustClock / duration |
| `clock-priority-demo.txt` | 2 s | 两个计时器抢同一段时间时，priority 大的说话 |
| `group-demo.txt` | 3 s | 操作组 `=<group:N>` 的时间轴与成员共用 |
| `easing-demo.txt` | 3 s | 同一段位移、不同 tangent 缓动的对照 |
| `parabola-demo.txt` | 3 s | 平抛 + 摔扁（二次贝塞尔 = 精确抛物线） |
| `window-demo.txt` | 3 s | addWindow 多窗口声明、layer 图层 |
| `window-scope-demo.txt` | 4 s | `<clock=N, window=(A,B)>` 单条 / 块级 / 嵌套 / 默认 0 |
| `reference-demo.txt` | 4 s | `<reference=N>` 相对坐标：坐标 = 参考窗口中心 + 偏移，子窗口跟着母窗口跑 |
| `orbit-demo.txt` | 8 s（循环） | 公转套公转：0 号当钉子，1 号大窗绕它转（clock 1，8 拍/圈），2 号小窗绕 1 号转（clock 2，快 3 倍）；第 4~12 拍 `adjustClock` 把转速翻倍 |
| `bind-demo.txt` | 4 s | bindWindow：0/1 号按标题绑定、2 号故意留空（空窗口动作不显示）；面板手动绑定 |
| `animate-demo.txt` | 2 s | animateParameter：object / parameter / value，单轴 x、y、宽高、计时器 bpm |

想快速看全貌就从 `showcase-15s.txt` 开始，它的每一段都有注释说明用到的语法。
