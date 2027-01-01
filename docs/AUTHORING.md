# 插件与代理的写法

> 本文规范**新体系**（`v01/`）下怎么给 WindowsMove 添东西：一个插件由哪些部分组成、每一部分写成什么形状、
> 哪些写法会被拒。旧插件 ABI（`WmPluginInfo`、`WmSink`、六类扩展点）见 `docs/PLUGINS.md`，那是 v18 的世界，
> 与本文没有继承关系。

---

## 0 · 一句话

**插件只能往表里加项，不能改流程。**

加一个组件、一个动词、一个修饰词、一个资源类型，都是"在表里多一行，在代码里多一个函数"；
解析器、编排器、缓冲区、渲染器都不为某个插件改动。这条一旦被破坏，插件会开始互不认识对方的输出。

---

## 1 · 一个插件由三样东西组成

| 样 | 是什么 | 写在哪 |
| --- | --- | --- |
| 自述 | 名字、版本、要求的 ABI | 入口点的第一个结构 |
| 表项 | 这个插件往六表里加的每一行（动词 / 组件 / 修饰词 / 函数 / 资源类型的表单） | 入口点里登记，字段见 `LINKER.md` §5 |
| 函数 | 表项指向的代码：代理解析、动词方案、默认值、单位读法 | 插件自己的翻译单元 |

三样缺一不可：**表项没有函数是空声明，函数没有表项是没人能叫的死代码。**

---

## 2 · 声明：每项按 `LINKER.md` 的字段写全

| 种类 | 必填 | 谁判 |
| --- | --- | --- |
| `component` | `name` / `params`（名字 + 类型 + 默认值）/ `members` | 链接器查名字与重复；类型与值域归宿主语言 |
| `verb` | `name` / 参数键 / 归约方案（这个动词落成哪几条动作） | 链接器查名字；方案由 `feature/` 摊平 |
| `modifier` | `name` / `value` / `scope` / 是否 `inherits` / `delegate` | 链接器查名字与值域；`delegate` 只查签名 |
| `function` | `name` / 参数个数 / 求值入口 | 链接器查名字与重名 |
| 资源类型 | 类型名 + 表单（必须有哪几项）+ 哪些键可被覆盖 | 链接器登记；预处理器事后校对实际创建（`PREPROCESSOR.md` §3.0） |

声明里不写字面量语义：`value: enum` 只写"取值域是哪几个名字"，不写每个名字干什么。
语义在函数里，名字在表里。

---

## 3 · 代理解析函数

修饰词表里每一项可以挂一个代理解析函数（`delegate`）。编译器读到 `<k:v>` 就把接下来的部分交给它
（`COMPILER.md` §2.3）。这一节规定它怎么写。

### 3.1 签名与返回值

```cpp
// feature/ 或插件里
bool parseClock(Parser& p, const Modifier& m);
```

- 收到时游标停在**紧跟这个修饰词的那一件成分**上，尚未读。
- 返回 `true`：已经吃到本语句收口，交回。
- 返回 `false`：不认领（这行在你这里过不去），解析器报 `WM2069`。
- **不抛异常**。出错就 `p.diag(code, where, message)`，然后返回 `false`。

### 3.2 上下文只有一个

`Parser&` 只在这一次调用里有效。它带着这一条语句的修饰词集、宾语位、当前时刻基准。

- 不许把 `Parser&` 存起来留给下次（下一句是另一个上下文）。
- 不许在插件里放"上次读到哪"的全局变量——同一份谱面编译两遍必须得到同一个结果。

### 3.3 只能用给定的手段

读的归解析器，产的归编排器，两张表见 `COMPILER.md` §2.3。除此之外什么都不许：

| 许 | 不许 |
| --- | --- |
| `takeParams` / `takePath` / `takeInstant` / `takeValue` / `takeExpression` / `takeBlock` / `takeBody` | 自己写词法、自己切字符串、自己数括号 |
| `emitSet` / `emitSpawn` / `emitTrack` / `runVerb` 交给编排器 | 直接往缓冲区里塞动作 |
| `lookupModifier` / `lookupVerb` / `lookupComponent` 读表 | 改表，或者给自己补一项 |
| 在代理内部按到达顺序交若干动作 | 排次序、合并同刻动作、改已交出的动作 |

### 3.4 交回：不许吃一半就走

| 返回 | 游标 | 结果 |
| --- | --- | --- |
| `true` | 已到收口 | 正常 |
| `false` | 任意 | `WM2069` 不认领 |
| `true` | 未到收口 | `WM2069` 没吃完 |

理由：剩下的成分既不属于代理也不属于常规路径，没人负责。要收尾就用 `takeBody()` 把余下部分
按常规路径处理掉；要放手就返回 `false`，让常规路径接手（此时游标可以不干净，解析器会从头丢这一句）。

### 3.5 三个骨架

**A. 只记基准，其余照常**（`clock` 就是这一类）：

```cpp
bool parseClock(Parser& p, const Modifier& m) {
    ObjId who = p.lookupObject(m.value.text);   // <clock:hero> 里的 hero
    if (!who) return p.diag(WM2061, m.where), false;
    p.setTimeBase(who);                          // 本条语句的换算基准
    return p.takeBody();                         // 余下部分按常规处理，返回是否吃到收口
}
```

**B. 吃几个名字，再交回**（`<transform:(hero, world)>`）：

```cpp
bool parseTransform(Parser& p, const Modifier& m) {
    auto [from, to] = m.value.pair;              // 链接期已判过名字存在
    p.setRelative(from, to);                      // 相对性 = 同名参数逐层对应
    return p.takeBody();
}
```

**C. 自己的一套语法**（插件自带语句，块里是插件自己的东西）：

```cpp
bool parseTimeline(Parser& p, const Modifier& m) {
    Instant at = p.takeInstant();                 // 吃一个时刻
    Params  ps = p.takeParams();                  // 吃参数表
    if (!p.atStatementEnd()) return false;        // 后面还有东西，不认领
    emitTrack(p, at, ps);                         // 交一条动作给编排器
    return true;                                  // 已到收口
}
```

### 3.6 什么时候不该写代理

修饰词如果只是"给别的成分看的标签"，就别挂代理：`inherits`（要不要往下传）、`channel`（归哪条通道）、
`exclusive`（同组互斥）。这些字段本身已经够用，挂一个 `return p.takeBody();` 的空代理只会让人以为它有语义。

判据：**它要不要改变"接下来怎么读"，要才挂；只是"读完以后拿它做什么"，不挂。**

---

## 4 · 动词方案怎么写

动词方案不是代理解析：它不读语法，只把"已经读好的参数"摊成动作。

```cpp
// 登记：{ "bindWindow", PLAN_WINDOW, ... }
void planBindWindow(const VerbCall& call, Orchestrator& out) {
    out.set(call.at, "window.ifBind",     true,  call.where);
    out.set(call.at, "window.targetTitle", call.arg("title"), call.where);
    out.set(call.at, "window.fuzzy",      call.arg("fuzzy"), call.where);
}
```

规矩：**方案只翻译，不判断**。缺参数、类型不对在解析器查表时就报了（`WM2066` 之类），
方案里再判一遍就会出现两套说法。

---

## 5 · 登记

- 一个插件有且只有一个入口点，进程内调一次，登记全部表项。
- 名字唯一性是全局的：与内核或别的插件重名 → `LNK2001`（`LINKER.md` §4）。
- 版本三件：插件名、语义版本、要求的 ABI。ABI 不符就整体不加载，不静默降级（`LINKER.md` §8）。
- 模块（`.wmo`）与插件不是一回事：模块用 `#define` 登记资源、用 `create…` 创建资源；
  插件是提供"表项 + 函数"的二进制。模块可以要求插件，插件不知道模块存在。

---

## 6 · 会被拒的写法

| 写法 | 为什么拒 | 报在 |
| --- | --- | --- |
| 代理里直接往缓冲区塞动作 | 绕开编排器就绕开了排序，同刻顺序会随机 | 禁止（评审拒收） |
| 代理里改游标往回退 | 单趟解析，回退等于重读，语义不再可预测 | `WM2069` |
| 代理返回 `true` 但没到收口 | 剩下的成分没人负责 | `WM2069` |
| 靠全局可变状态决定"这行怎么读" | 同一份谱面编两遍结果不同 | 禁止（评审拒收） |
| 插件声明了组件却没给默认值 | 组件表有、默认值表空，初值不完整 | `LNK20xx` |
| 把自己的名字写成内核已有的 | 一个名字只能有一个主人 | `LNK2001` |
| 代理里自己解析 `$…$` | 表达式子语言归解析器，插件只该拿结果 | 禁止（评审拒收） |

---

## 7 · 待定

1. 代理能否自己申请"跨语句状态"（比如 `<loop>` 这类要记住上一轮的修饰词）——现在规定不许，
   需要这类能力时应该改成"语句自己带状态"，还是给代理一个显式的、按语句索引的上下文？
2. `takeBody()` 与"交回但不再处理"是不是两个接口——现在只有一个，遇到"交回但不处理剩余"的
   需求时会含糊。
3. 插件之间的依赖顺序（A 的代理要吃 B 的语法）还没有规定，`#plugin` 的顺序是否即登记顺序，未定。
