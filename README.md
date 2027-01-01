# WindowsMove

用「谱面」驱动窗口运动的 Win32 小工具：像音游读谱一样读一份 `.wmc`，按里面写好的时间轴把**任意一个真实窗口**
一步步移过去、缩放到目标尺寸、该绑就绑、该解就解。纯 C++20 + Win32，无第三方依赖。

当前是 **v0.1**：源码在 `v01/`，出来的是 `v01\bin\wm01.exe`。老树 `src/`（v18，插件与 v18 事件表）
留在原地、不参与构建，等 v0.1 补完再整体归档。

---

## 现在能做什么

| 能做 | 用哪个 |
| --- | --- |
| 改真实窗口的位置 | `transformer.position`（x / y 是屏幕比例的 0–1） |
| 改真实窗口的大小、显隐 | `window.size`（像素，先 high 后 width）、`window.ifShow` |
| 把窗口挪一点再挪回来 | `window.displayOffset`（左上角相对 position 的像素偏移，默认 `0,0,0`） |
| 绑一个已经开着的窗口 / 解开并放回原处 | `ifBind` + `targetTitle` + `ifFuzzy`，`bindWindow` / `unbindWindow` |
| 自己造一个窗口 | `selfGenerate`（v0.1 是无边框、纯黑、不进任务栏） |
| 时间写成 `38ms` / `1.5s` / `75b`（b 按 clock 的 bpm 换算） | 数字后缀 |
| 多套时间轴 | `clock` 组件 + `<clock:对象>` 修饰词 |
| 曲线：`from→to` 或数学式子 | `animate(…, from:…, to:…)` / `animate(…, expr:$…$)` |
| 到点就是某个值 | `路径 =()= 时刻 值`（没有时间处写 `键=值`） |

## 明确不做（v0.1）

画面五件套（`contour` / `paint` / `stroke` / `text` / `composite`）、资源声明、插件加载、
代词整层、对象父子与窗口层级、块编译、`reference` / `transform` / `indeVar` 三件修饰词、
`removeObject`、`clock.timer` 跳转、`prefab` 派生。定了不做的东西在 `COMPONENTS.md` / `GRAMMAR.md` 里
是"留着位置"，不是"已经能用"。

---

## 编译与运行

```bat
v01\build.bat                                        :: 出 v01\bin\wm01.exe
v01\bin\wm01.exe --check    v01\charts\hello.wmc     :: 词法、语法、对象、名字、编译，全跑一遍
v01\bin\wm01.exe --compile  v01\charts\hello.wmc     :: 把对象 / 初值 / 轨道 / 事件摊开给人看
v01\bin\wm01.exe --at 0,450,900 v01\charts\hello.wmc :: 按时刻取样，核对数值
v01\bin\wm01.exe --emit     v01\charts\hello.wmc out.wmb
v01\bin\wm01.exe --dump     out.wmb                  :: 读回来，应与 --compile 逐字相同
v01\bin\wm01.exe --play     out.wmb                  :: 播二进制（不给标题就走 headless）
v01\bin\wm01.exe --play     out.wmb 记事本           :: 真的去动那个窗口，播完放回原处
v01\bin\wm01.exe --frames 100 v01\charts\hello.wmc   :: 走时间轴，一帧一行
v01\bin\wm01.exe --bake     v01\charts\hello.wmc out.wma 10   :: 烘成纯采样表（10ms 一格）
v01\bin\wm01.exe --pack     out.wma out.exe          :: 表打进 exe 尾巴，双击就播
v01\bin\wm01.exe --rect     记事本                   :: 只量窗口矩形，不碰它
v01\bin\wm01.exe --selftest                          :: 内置回归，不读任何文件
```

`build.bat` 调本机 `vcvars64.bat`（VS 18 Community），编译选项 `/std:c++20 /utf-8 /W4 /WX`——
**任何一个警告都算构建失败**，这是有意的。`--selftest` 现在 **90 条**，全过才算这一版还活着。

`.wmb` 与 `.wma` 是两个方向：前者是编译产物（事件与轨道都在），后者是烘出来的纯采样表，
只有值、没有语法。`--dump` 两种都认。

---

## 一份最小谱面

```
#lang 1

generateObject(hero) {
    attachComponent(transformer, position:(0.5, 0.5, 0))
    attachComponent(window, size:(600, 800))
    attachComponent(clock)
}

begin

animate(0ms, 900ms, from:0, to:0.5)            => hero.transformer.position.x
animate(0ms, 900ms, expr:$cubicout(u)$)        => hero.window.size.height
animate(1s,  1.5s,  expr:$80 * sin(t * 0.003)$) => hero.transformer.position.y
```

四句话读懂这份谱面：

1. **`begin` 之前是初始化段**：造对象、挂组件、写初值。这里不产生时间。
2. **`begin` 之后是谱面段**：每条语句说"哪一刻、让谁怎么动"。
3. **宾语一律在句末**（`=> 对象.组件.成员`），块算主体的一部分。
4. **时刻带单位**：`900ms` / `1.5s` / `75b`；不写后缀就用这个对象 clock 的 `unit`。

`v01\charts\` 有十三份可以直接跑的：`hello`（样板）、`slide`（对角线 + 长大）、`center`（用负半个尺寸
把窗口摆在某点正中）、`units`（四种单位、多套时钟、表达式平移、到点就改）、`bind` / `unbind`
（绑一个真窗口、解绑弹回）、`selfwin`（自己造窗口）、`hide`（藏起来还在算位置，露面就到位）、
`pronouns`（代词：两句各绑一个访问号，之后按组展开、按下标取一项，解绑再重绑）、
`prefabs`（`#define` 登记 + `createPrefab` 造 + `usePrefab` 贴）、
`blocks`（块内补全：宾语只写 `position.x`，沿层级往外拼；块头写时间基准管住整块）、
`assign`（到点就改：分量、布尔、字符串；同一刻写两次后写的赢）、
`seed`（`#randseed` 声明**怎么取**种子，不是取多少）。

---

## 三段，三层

谱面从头到尾只有三段，每段一个负责人，**段界就是层界**：

| 段 | 在哪 | 谁读 | 交出 |
| --- | --- | --- | --- |
| 约定 | 开头的 `#` 词头，连续、必须在最前 | 链接器 | 六张表：动词 / 修饰词 / 动作 / 资源 / 组件 / 插件 |
| 初始化 | 约定之后、`begin` 之前 | 预处理器 | 最初始的对象表：每个对象挂了什么、每项值多少 |
| 正式谱面 | `begin` 起 | 编译器 | 轨道表 + 事件表（缓冲区的静态区） |

`begin` 是界标，一行独占：它之前没有时刻，它之后才是"哪一刻、让谁、怎么动"。

模块也是这套写法，只是没有正式谱面：它的约定要交代三件事——名字、版本
（`#module dance(1.0)`）、内容（`#define` 声明的预制件：一组组件与参数）。

## 五层，一条线

上面这条链是**播放**链。读约定、填表的链接器在它前面，不在这五层里——它只回答"有什么可以用"，
不碰时间，也不造对象。

```
谱面 .wmc ──► 预处理器 ──► 解析器 ──► 缓冲区 ──► 渲染器 ──► 真实窗口
              pre/        parser/    buffer/    render/
                                        │
                                        └──► 生成器 gen/ ──► .wma / 自播 .exe
```

每层只回答一个问题，层与层之间**只有一个交接面**：

| 层 | 回答 | 交出 |
| --- | --- | --- |
| 预处理器 | 有什么、它们长什么样 | 对象表（IR-0） |
| 解析器 | 它怎么动 | 缓冲区的静态区（对象 / 初值 / 轨道 / 事件） |
| 缓冲区 | 此刻各参数是多少 | 一组值（纯数据 + 纯查询，不做副作用） |
| 渲染器 | 值怎么搬到窗口上 | 真实动作：绑、移动、缩放、显隐、造窗 |
| 生成器 | 怎么把这些值搬走 | `.wma` 采样表、自播 `.exe`（**不在播放链路上**） |

解析器**不认识任何具体功能**：组件有哪些参数、默认值多少、`b` 怎么换、`bindWindow` 要写哪几条值，
全在 `feature/`。解析器只给三个接口——`emitSet` / `emitSpawn`（`parser/emit.h`）与 `VerbCall`
（把一次动词调用摊平后交给方案）。理由与做法见 `docs/FEATURES.md`。

---

## 目录

```
v01/                 现在的东西（v0.1）
  build.bat
  bin/               构建产物 wm01.exe
  charts/            九份示例谱面
  src/
    common/          诊断、符号表、Value            （公共设施，不含具体功能）
    feature/         组件模式、默认值、时间读法、动词方案、窗口语义
    pre/             预处理器：对象表 + 名字检查（约定区暂住这里，归属在 link/，还没建）
    parser/          词法、语法、表达式、编译进缓冲区
    buffer/          数据契约、取值查询、对象档案、.wmb / .wma 读写
    render/          渲染器（headless 与真窗口两个后端）
    gen/             生成器：烘表、打包 exe
    app/             命令行、整条管线、自测
docs/                规格文档（下面这张表）
archive/             已冻结的旧快照，不参与构建
src/ include/ lib/ plugins/ *.sln *.vcxproj     旧世界（v18），不参与 v0.1 构建
```

**目录即分层**：看目录就知道哪段代码归谁；`build.bat` 的 include 路径也按这五层排。

---

## 文档地图

| 想知道 | 看 | 状态 |
| --- | --- | --- |
| 播放器怎么分层、每层不许说什么 | `docs/PLAYER.md` | 现行 |
| 预处理器三遍、IR-0、报错归哪 | `docs/PREPROCESSOR.md` | 现行（2026-12-31 重写） |
| 编译器一段：解析器做什么、动词怎么摊成动作 | `docs/COMPILER.md` | 现行（2026-12-31 重写） |
| 解析器与功能方的边界、加组件/加动词要改哪 | `docs/FEATURES.md` | 现行 |
| 语法本身（词法、语句、三种括号、块、`$…$`） | `docs/GRAMMAR.md` | 现行（含"定了不实现"的标注） |
| 组件与参数（`transformer` / `window` / `clock`） | `docs/COMPONENTS.md` | 现行（§4/§5 是定了不实现） |
| `.wmb` 字节布局 | `docs/WMB.md` | 现行（WMB1 v3） |
| `.wma` 字节布局与打包体 | `docs/WMA.md` | 现行（WMA1 v1） |
| 报错码 | `docs/ERRORS.md` | §0 政策 + §0.5 是 v0.1 真在用的码；§1–8 是 v18 旧表 |
| 插件、修饰词代理怎么写（声明 / 函数 / 登记 / 拒收） | `docs/AUTHORING.md` | 现行（2026-12-31 起） |
| 名字从哪来、交出哪六张表、谁判谁不判 | `docs/LINKER.md` | 现行：§1–§4 是约定的权威；§5 是字段设计稿，§7 标了未落地 |
| 旧世界（插件 ABI、v18 事件表、旧语法） | `docs/PLUGINS.md`、`docs/WMB-EVENTS.md`、`docs/SYNTAX.md` | **旧世界**，随 `src/` 一起等着归档 |
| 改过什么、什么时候改的 | `CHANGELOG.md` | 每批一条 |
| 交接：源码结构、坑、待办 | `HANDOFF.txt` | 每轮追加 |

---

## 灵感来源

- **谱面逻辑**：Arcaea —— 用一份带时间轴的谱面驱动动画，配合操作组、缓动来做"手感"。
- **程序功能**：Rhythm Doctor —— 用"节奏事件"去操控画面上的东西做演出，这里拿真窗口代替贴图。

`v01\charts\hello.wmc` 是这两点最小的结合；想拿真窗口试，先把它里面的窗口标题改成你手边开着的那个。
