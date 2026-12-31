# 预处理器规范（v0.1）

状态：按 `v01/src/pre/` 的现实现重写，2026-12-31。旧版（2026-12-19 设计稿）的设计意图大部分保留；
**实现没做的部分一律在第 6 节单独标出**，不混在"已定的设计"里。

一句话：预处理器回答「**有什么、它们长什么样**」，交出一张对象表；它不产生时间，也不产出一条动作。

---

## 0 · 定位

编译器三段，预处理器是中间那一段：

| 段 | 执行者 | 回答 | 交出 |
| --- | --- | --- | --- |
| 链接 | `common/sym.*` + 组件表 | 「这个名字**存不存在**」 | 符号表（内核基础集） |
| 预处理 | `pre/pre.*` | 「它**长什么样**」 | **IR-0**：对象表 + 已查过名字的语句树 |
| 编译 | `parser/compile.*` | 「它**怎么动**」 | 写满的缓冲区静态区 |

三段的切法按"谁处理"：每样东西只有一个负责人，所以不会有两个阶段都能改同一句话。
（链接段现在很薄——内核基础集是编译进程序的常量表，没有独立的链接器进程；`docs/LINKER.md` 记的是
完整设计，落地情况见它自己的 §7。）

**它只造对象与组件。** 不碰时间、不产轨道、不写事件、不知道缓冲区长什么样，也不知道谁会来播。

**跨段不变量**：预处理出口处，被静态引用的对象已全部就位。从这以后「这个对象存不存在」
对那批对象不再是问题，编译段只管「它怎么动」。

---

## 1 · 输入与三遍

**这一层只管初始化段。** 谱面三段里，约定段归链接器（交出的是 `LINKER.md` §2 那六张表），
从 `begin` 起的谱面段归编译器。但 `v01` 里读约定区的 `scanDirectives` 还没搬走，物理上仍在
`pre/pre.cpp`，所以本章第 2 节照实写它——**那是临时驻地，不是归属**。

入口在 `app/pipeline.cpp`：读文件（去 BOM）→ `lex` → `parse` → 三遍预处理 → 若没有错误则 `compileChart`。

```cpp
Loaded loadSource(src, name, kernel) {
    toks  = lex(src, diags);
    stmts = parse(toks, diags);
    scanDirectives(stmts, world, diags);              // 一：指令与界标
    buildObjects(stmts, world, kernel, diags);        // 二：造对象、挂组件、发编号
    checkNames(stmts, world, kernel, diags);          // 三：所有语句的名字
    if (world.beginCount == 0) → WM2001
    if (无错误) compileChart(stmts, world, kernel, prog, diags);
}
```

| 输入 | 用途 |
| --- | --- |
| `Stmt` 树 | 语句、块、修饰词、宾语、参数（`parser/ast.h`） |
| 内核符号表 | 动词 / 组件 / 修饰词 / 函数名到底存不存在 |
| 组件模式表 `feature/comp.*` | 组件有哪些 `params` / `members`，能不能挂 |

产出两样：`World`（对象表 + 编号水位 + 单元名 + `begin` 计数）与**原样的语句树**——
预处理器不重写语句，它只造世界、查名字；语句怎么变成动作是编译段的事。

---

## 2 · 约定区（`scanDirectives`）——临时驻地

**这一段设计上不归本层。** 约定区由链接器读走（`LINKER.md` §1、§2）：插件与模块在不在、版本够不够、
模块叫什么名字、导出哪些预制对象，都在那里一次登记完，交出六张表。预处理器接手时，名字已经齐了。

`v01` 还没建 `link/`，这遍暂住在 `pre/pre.cpp`，做的只是两件事：把词头收下（不展开、不校验版本）、
把 `begin` 的位置数出来。等 `link/` 建起来，`#module` / `#plugin` / `#include` / `#define` 的登记
都会挪过去，本层只剩"数 `begin`"这一件事。

只认六个词头，其余一律当普通语句交给后两遍。

| 词头 | v0.1 的实际处置 |
| --- | --- |
| `#lang` | 只有一种语言版本，写什么都收下，不做检查（也不计数） |
| `#module` | 记下单元名（`World::unit`），只用于 `--objects` 显示 |
| `#include` | **收下但不展开**：`PRE3001` 警告 |
| `#plugin` | **登记但不加载**：`PRE3002` 警告 |
| `#define` | **声明但不派生**：`PRE3003` 警告，一份谱面只报一次 |
| `begin` | 数一数。多于一个 → `WM2002`；一个都没有 → `WM2001`（在 `pipeline.cpp` 补报） |

`begin` 是**界标**：它之前没有时刻，它之后语句里的时间才是绝对时刻。预处理器只把两段分开，
时间数字本身不在这里算（换算归 `feature/timeunit.*`，见 `docs/COMPILER.md` §2.3）。

---

## 3 · 第二遍：造对象（`buildObjects`）

按书写顺序走一遍语句，**只处理 `begin` 之前的部分**；`begin` 之后的生成动词留给编译段（它现在只报
`PRE3011`）。

### 3.1 `generateObject`

```
generateObject(名字) {
    attachComponent(组件名, 参数…)
    …
}
```

- 名字必须是裸标识符（`WM2008`）；重名 → `PRE2001`（两个同时存在的对象不许同名）。
- 建骨架：`ObjectDef{name, id, line, col}`，**编号按创建顺序发放、不复用**（`World::nextId++`）。
  `basicInfo` 是对象自带的，不占 `components` 表的位置（它摘不掉，也不许挂，`PRE2010`）。
- 块里**只许 `attachComponent`**，放别的东西 → `WM2009`。v0.1 里生成动词的块没有别的成员。

### 3.2 `attachComponent`

两条路，做的事一样，区别只在宾语从哪来：

| 写法 | 对象从哪来 | 缺了报什么 |
| --- | --- | --- |
| 在 `generateObject` 块里 | 外层那个对象 | — |
| 块外，`attachComponent(…) => obj` | 宾语第一个名字 | 没宾语 → `WM2004`；对象不存在 → `PRE2011` |

逐个检查：

| 检查 | 码 | 备注 |
| --- | --- | --- |
| 第一个参数是组件名（不是数/串） | `WM2005` | |
| 组件在组件表里 | `LNK2003` | 内核只认 `basicInfo` / `transformer` / `window` / `clock` |
| 这个组件能挂 | `PRE2010` | `basicInfo` 挂不上，因为每个对象已经有了 |
| 这个对象上还没挂过它 | `PRE2002` | 同组件挂两次是错 |
| 参数写成 `键:值` | `WM2006` | 组件名之后的每个参数都要带键 |
| 键在这张组件的 `params` 或 `members` 里 | `PRE2003` | **只看名字**，类型与值域归宿主（C++） |
| 元组给的个数不超过声明的字段数 | `WM2007` | `size:(600, 800)` 两个；多给是错 |

通过的参数**按 `组件.键` 记进 `obj.inits`**（原文不改写、不拆元组）。拆元组、填默认值、决定输出顺序
都在编译段由 `feature/defaults.cpp` 的叶子表做——预处理器不替组件作者发明初值。

### 3.3 出口

```
World {
    objects   : ObjectDef{ name, id, line, col, components[], inits[{path, Value}] }
    nextId    : int          // 编号顺序发放、不复用
    unit      : string       // #module 的单元名
    beginCount: int
}
```

`ObjectDef` 定义在 `buffer/object.h`——预处理器造它、解析器读它、缓冲区存它，**三方共用一个定义**，
谁也不需要 include 谁（`docs/PLAYER.md` §1 第 2 条）。

---

## 4 · 第三遍：查名字（`checkNames`）

这一遍走**所有**语句（含块内、含 `begin` 之后的谱面段），顺手记下"这句是写还是读"。

| 项目 | 判据 | 码 |
| --- | --- | --- |
| 语句头的动词 | 在符号表里，`SymKind::verb` 或 `SymKind::handler` | `LNK2010` |
| 修饰词名 | `SymKind::modifier`（`clock` / `reference` / `transform` / `indeVar`） | `LNK2011` |
| 宾语第一段 | 对象存在 | `PRE2011` |
| 宾语第二段 | 组件在组件表里 | `WM2010` |
| 组件挂没挂 | 这个对象上有这个组件 | `PRE2013` |
| 宾语第三段起 | 成员在这张组件的 `members` 里，逐层往下 | `WM2011` |
| 赋值目标 | 成员不是 `const`（`basicInfo.name` / `basicInfo.id` 是） | `WM2012` |

**只判名字，不判值。** 参数是不是 `true`、`size.height` 是不是正数、`bpm` 是不是 0——这一层都不判。
类型与值域定义在宿主语言（C++）那边，谱面负责写得对（`docs/ERRORS.md` §0 的政策）。

---

## 5 · 边界

| 问题 | 谁答 |
| --- | --- |
| 有没有 `hero` 这个对象 | 预处理器（第二遍） |
| `hero` 挂了哪些组件、初值多少 | 预处理器（第二、三遍） |
| `hero.transformer.position.x` 能不能动 | 编译段（轨道 / 表达式） |
| `position:(1.5)` 合不合法 | 宿主（C++）；语言三段都不判 |
| `38ms` 是多少毫秒 | `feature/timeunit.*`（编译段用它换绝对时刻） |
| 这块里的 `<>` 传不传下去 | 摊糖在解析器里做，但 v0.1 尚未实现（§6） |

---

## 6 · 现在没做的（设计已定、v0.1 不实现）

| 没做 | 现在的样子 | 设计在 |
| --- | --- | --- |
| 模块展开（`#include` / `#define` / `#plugin`） | 声明本该由链接器登记，v0.1 里暂由 `scanDirectives` 收下；只警告（`PRE3001`–`PRE3003`），不读第二个文件 | `LINKER.md` §2、§4 |
| 块与块内补全（残缺宾语沿层级回溯） | 块能解析，编译段报 `PRE3010` 不编译 | `GRAMMAR.md` §2「块内补全」 |
| 父子关系（`basicInfo.parent` / `children`） | 有名字、没语义，谁也不读 | `COMPONENTS.md` §1 |
| `begin` 之后造对象 / 销毁对象 | `PRE3011` / `PRE3012` 警告，不落地 | `COMPONENTS.md`、`GRAMMAR.md` §6 |
| `prefab.abstract` 与派生 | `#define` 只声明，不派生 | `LINKER.md` §5.5 |
| 代词整层 | 符号表里有位置，语法上不实现 | `GRAMMAR.md` §3「代词」 |

这些一律按"**定了不实现**"处理：规范里留着，代码里诚实报出来，不半做、也不假装支持。

---

## 7 · 报错

层前缀 `PRE` 与 `WM` 都在这一段出现，分工是"谁欠的修谁"：

| 前缀 / 段 | 主题 | 例 |
| --- | --- | --- |
| `PRE2001`–`PRE2013` | 对象构造与结构：重名、组件挂两次、组件没这个参数、`basicInfo` 再挂、对象不存在、组件没挂 | `PRE2002` |
| `PRE3001`–`PRE3012`（警告） | v0.1 未实现但语法收下的东西 | `PRE3010` |
| `WM2001`–`WM2012` | 语句形状与位置：没有 `begin`、`begin` 多于一个、参数写法、宾语段数、成员名、`const` | `WM2009` |
| `LNK2001`–`LNK2011` | 名字根本不存在 | `LNK2010` |

码表以 `docs/ERRORS.md` §0.5 为准（那一节是 `v01/` 真的会打出来的码）。

---

## 8 · 与其它文档的关系

| 想知道 | 看 |
| --- | --- |
| 预处理器在播放器里的位置、它不许说什么 | `docs/PLAYER.md` §2 |
| 编译段怎么把语句变成轨道与动作 | `docs/COMPILER.md` |
| 名字从哪来、链接段判什么、交出哪六张表 | `docs/LINKER.md` §1、§2 |
| 约定区（`#` 词头）为什么归链接器而不归本层 | `docs/LINKER.md` §1、§2；`docs/GRAMMAR.md` §1 |
| 语句形状与块内补全的语法 | `docs/GRAMMAR.md` §2、§4 |
| 组件表与默认值 | `docs/COMPONENTS.md`、`v01/src/feature/comp.cpp`、`feature/defaults.cpp` |
