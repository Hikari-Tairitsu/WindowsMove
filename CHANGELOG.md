# 变更记录

只记**对外可见**的变化：谱面语法、播放行为、文件格式、插件 ABI、文档入口。内部重构、踩坑记录、待办留在 `HANDOFF.txt`。

标记约定：**破坏性** = 旧谱面或旧插件需要改动才能继续用。

当前版本：

| 项 | 版本 |
| --- | --- |
| 编译文件 `.wmb` | v14 |
| 插件 ABI | 5 |
| 随构建产出的插件 | `basic-shapes` 1.1、`path-move` 1.0、`easings` 1.0（另有编进程序的 `star-pack` 1.1） |
| 谱面扩展名 | `.wmc`（`.txt` 仍可读） |

---

## 2026-12-12

### 报错码 `WM` 全段（语句骨架之外全部迁完）

- `chart.cpp` 里剩下的 333 个报错点全部挂上编号，裸 `AtLine` 归零；加上 `WM1` 的 11 条，谱面语言层一共 **66 条码**，段位按主题分：`WM1` 骨架、`WM2` 时间与头字段、`WM3` 数字与单位与范围、`WM4` 窗口、`WM5` 对象与形状、`WM6` 组与变换、`WM7` `animateParameter`、`WM8` 计时器、`WM9` 颜色、指令与模块对象。
- 新增 `WM1013`（插件语句展开失败）、`WM6004`（同一个组的动画效果被调整两次，从原来的 `WM6003` 拆出来）。
- `WM3004` / `WM3005` 把"编号越界"与"比值越界"分开：前者是窗口、对象、计时器、组、形状、颜色的编号不在区间里，后者是 `opacity` / `overlay` / `zoom` 这类 0–1 的比例写超了；`WM3003` 只管字段本身的物理上限。
- `docs/ERRORS.md` 第 3 节总表补 55 行，新增第 5 节 `WM2` 到 `WM9` 的逐条说明（触发 / 真实文案 / 修法），第 6 节症状反查补 55 条。
- 构建盘满（`C1085: No space left on device`）时可以把产物输出到别的盘：把 `/Fo`、`/Fe` 指过去即可，源码与 `build.bat` 不动。

## 2026-12-05

### 报错码（`PRE` 段先行）

- 报错有了编号：按**报错所在的层**分前缀（`PRE` 预处理、`WM` 谱面语言、`PLG` 插件宿主、`BIN` 编译产物、`RUN` 播放期），四位数，首位是层内主题段。
- 三级严重度：错误 / 警告 / 建议。只有"错误"影响退出码，所以在能跑的谱面上也能看到提示。
- 报错格式换成 `文件(行,列): 级别 编号: 对象: 说明` + 源码行 + 插入符 + `note:`；插入符按显示宽度算，含中文也不偏。
- 第一批落地 `PRE3001`–`PRE3008`（`#plugin` 写法、未安装、版本不满足、声明了却没用）。其余四层沿用同一套规则继续迁。
- 新文档 `docs/ERRORS.md`：字段说明、编号总表（编号 / 级别 / 名称）、逐条改法、按症状反查。
- `--selftest` 开始断言编号而不是话术，并校验码表（格式、段位、查重）。

### 报错码 `WM1` 段（语句骨架）

- `WM1001`–`WM1011` 落地，覆盖 `chart.cpp` 里 85 个报错点：空谱面、没有动作、动词不认识、老写法 `addXxx`、参数名不认识、参数写法不对、枚举取值不认识、括号没闭合、多余的花括号、尖括号位置错、语句位置不对。
- `chart.cpp` 加了 `AtCode(code, line, message)` 与 `AtFile(code, message)` 两个包裹函数：前者照旧走 `g_lineOrigins` 映射回原文件行，让"给一条文案配编号"变成一行的机械替换，而不是重写句子。文案本体不动，`--selftest` 里按子串断言的旧用例继续有效。
- 参数名类错误现在出现在 `createColor` / `createShape` 的参数解析里：那两个解析器多带一个可选的 `const wchar_t** code` 出参，`不支持参数` 分支把码改成 `WM1005`，其余仍是 `WM1006`。
- `docs/ERRORS.md` 第 3 节总表加 11 行，第 4 节加 `WM1` 段逐条说明，第 5 节加 11 条症状反查。

### 文档

- 拆成两份参考：`docs/SYNTAX.md`（只讲内核语法）与 `docs/PLUGINS.md`（写给插件作者）。
- 根目录的 `SYNTAX.md` 删除；`SYNTAX.pdf` 归档到 `archive/2026-12-05-pre-syntax-rewrite/`，不再维护。
- 本文件从 `HANDOFF.txt` 里分出来：`HANDOFF` 退回"流水 + 交接"，变更摘要看这里。

### 缓动离开内核（插件 ABI 5）

**破坏性**：内核只认 `linear`（同义 `none`），其它曲线必须 `#plugin easings(1.0)` 才可用。

- 内核删掉 34 条曲线实现、50 行别名表与 `GroupMod`，改为 `GroupCurve { name, fn, user }`。
- 新增插件 `easings`，56 个名字（`sine` / `quad` / `cubic` / `quart` / `quint` / `expo` / `circ` / `back` / `elastic` / `bounce` 各 `-in` / `-out` / `inout`，加 `transform` 家族与 `ease` 等别名）。
- ABI 5：新增 `WmCurveFn` 与 `WmEntry::curve`，`WM_ENTRY_FUNCTION` 正式开通。曲线是纯函数，`.wmb` 只存采样结果，播放器不需要该插件。
- 行为放宽：两条轨迹交叉淡入的权重，从"只认 `transform` 家族"改为"组上挂什么曲线就走什么"。挂 `transform` 的结果不变。
- 迁移前后 50 个曲线名 × 9 个采样点逐字比对，完全一致。

### 尖括号统一放行首

**破坏性**：写在语句**尾部**的 `<…>` 取消，只认行首（单独一行管下一条，紧跟 `{` 管整块）。

### 插件的公共设施

- `group` 明确留在内核：它是可组合的（区间 + 缓动 + 多轨迹），插件交出的东西挂上 `=[group:N]` 就与手写轨迹同样起落。

## 2026-12-05

### 插件轨迹（ABI 4）

- 新增 `WM_ENTRY_TRACK` 与 `emit_move`：插件交 `t1, t2, x0, y0, …`，内核按谱面规则解单位、参考、`transform`、组，再采样成行。
- `WmRequest::stepMs` 只读地交给插件（4 ms 约定），插件不得自带采样器。
- 新插件 `path-move`：`bezierMove(t1, t2, 点…)`。
- 修复：轨迹不能以"自己正在动的窗口"为原点，`bezierMove` 与手写 `movePosition` 行为一致地拒绝这种写法。

### 语句通道与真 DLL（ABI 3）

- 新增 `emit_text`：插件把一句自己发明的语法，翻译成若干句内核已有的语句，解析期原地替换。`basicRow(…)` 是一例：一句话造出四个形状 + 四个对象。
- 插件变成真正的 DLL：`bin\plugins\` + `plugins.txt`，加载失败只记问题、不致命。
- `basic-shapes` 从内核搬出去，`star` / `ngon` / `arrow` / `cross` 改为插件提供。**破坏性**：用到它们的谱面要写 `#plugin basic-shapes(1.0+)`。

### `.wmb` 数据块（ABI 2）

- 新增 `emit_chunk` + `read_chunk`：插件可以往编译文件里塞自己的字节，代价是**必须自带读回入口**；读不懂就拒绝打开，不带着空洞播放。
- `.wmb` 升到 **v14**。

### 插件系统 v1（ABI 1）

- 纯 C 契约：`WmPluginInfo` / `WmEntry` / `WmRequest` / `WmSink` / `WmError`，一个导出符号 `wmove_plugin_register`。
- 插件只能扩展"内核已经会派发"的东西，其余种类（`style` / `template` / `render`）注册时直接拒绝。
- 内置插件 `star-pack` 的 `shape.pentagram` 是第一个实验品，会顺手往 `.wmb` 写一块自己的数据并在装载时校验。
- 插件版本语法固定为三种：`名字`（任意）、`名字(1.2)`（正好）、`名字(1.2+)`（不低于）。

### 语言层清理

- **破坏性**：`#` 只做指令（`#plugin` / `#module` / `#include` / `#define` / `#using`），不再被当作注释；注释只有 `//` 与 `/* */`。以前拿 `#` 写注释的谱面会直接报"未知的 # 指令"。
- `#plugin` 声明的插件清单写进 `.wmb`：缺插件或版本不够，装载时拒绝，不静默降级。

### `animateParameter` 多参数

- `parameter:` 与 `value:` 可以写成元组，一条语句驱动多条通道：`parameter: (object.x, object.y, object.scale)`。
- 派发前拆成多条普通语句，重叠检查、缓动、编译都不知道有元组。

## 2026-12-05

### 形状互变（`.wmb` v13）

- `animateParameter(parameter: object.shape, value: (A, B))`：整个轮廓从 A 变到 B。
- 两端可写 `identity`（此刻的形状）、`shape[N]`（另一个声明）、内联 `ngon(sides: 7)`。
- 变换方式 `type: align`（按弧长对齐，尖角保持）或 `type: field`（有符号距离场，洞可开合，尖角磨圆）。
- **破坏性**：`createShape(type: morph, …)` 移除，旧谱面报"不再有 type: morph"。

## 2026-12-04

### `=` 组标记成为唯一写法

- 旧的分组写法全部退场，`=[group:N]` / `=[group:N, t1, t2]` 是唯一入口；旧写法快照收在 `archive/2026-12-04-pre-grouped/`。

### 形状参数轨道（`.wmb` v12）

- 生成函数形状的参数可动画：小数参数连续插值，整数参数阶跃。
- 只有生成函数形状能动画参数，且该形状只能被一个对象引用。

### 两种播放模式

- program（`.wmc`）与 table（`.wmb`）共用同一份对象装配逻辑，`--diff` 逐 4 ms 对撞，偏差应为 0。

### 模块

- `#module` / `#include`（`"文件"` 先找当前目录，`<名字>` 只找库路径）/ `#define 名字=生成函数(…)` / `using`。
- `#define` 声明对象而不是宏；模块里不写 `index`，编号由引用方谱面分配，首次引用才物化。
- 库路径：`exe\lib\`、入口谱面同目录 `lib\`、`WINDOWS_MOVE_PATH`。

### 任意形状

- `createShape` 支持 `polygon`（顶点表）、`path`（SVG 风格命令，多个 `M` 挖洞）、生成函数。
- 三种写法编译成同一张路径表，填充、渐变、描边、裁剪、缩放动画行为一致。
- **破坏性**：生成函数由 `add*` 改名为 `create*`。

## 2026-11-29

- `animateParameter` 支持点路径：`window[0].x`、`object[1].scale`、`object[1].shape.radius`。
- 对象可动 `scale` / `degree` / `transparent`；`.wmb` v9。
- `tangent` 缓动家族已在（当时整套曲线还编在内核里，`mod:` 不需要声明插件）。