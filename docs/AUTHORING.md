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
| `modifier` | `name` / `value` / `scope` / 是否 `inherits` / 互斥组 `exclusive` / 代理三段（`read` / `before` / `after`，都可空） | 链接器查名字与值域、按 `scope` 判位置（`LNK2008`）；代理只查签名；`inherits` / `exclusive` 的判据在编译段（`WM2087`） |
| `function` | `name` / 参数个数 / 求值入口 | 链接器查名字与重名 |
| 资源类型 | 类型名 + 表单（必须有哪几项）+ 哪些键可被覆盖 | 链接器登记；预处理器事后校对实际创建（`PREPROCESSOR.md` §3.0） |

声明里不写字面量语义：`value: enum` 只写"取值域是哪几个名字"，不写每个名字干什么。
语义在函数里，名字在表里。

---

## 3 · 修饰词代理：两段

修饰词表里每一项可以挂一个代理，代理分**两段**：读在解析期、产在编译期，中间只传一只捕获袋
（`COMPILER.md` §2.3、`LINKER.md` §5.6）。这一节规定它怎么写。

### 3.1 三段签名

```cpp
// feature/ 或插件里
Claim readTimeline(ReadSurface& s, const Modifier& m, DelegateCapture& cap);  // 读段：解析期
void  emitBefore(EmitSurface& e);                                             // 产段：本句动作之前
void  emitAfter(EmitSurface& e);                                              // 产段：本句动作之后
```

- **读段**收到时，游标停在紧跟这个修饰词的那一件成分上，尚未读；它只读，不产
- 读段返回三种之一（§3.5）：`Claim::declined`（不认领，`WM2069`）、`Claim::body`（让位，常规分派接着读）、
  `Claim::whole`（整句归我，游标必须已到收口）
- **产段**拿到的是本句、捕获袋、世界、缓冲区；它只产，不能读语法。两段之间除了那只袋子没有别的通路
- 三段可以只填其中几个：只填 `read` = "多认一点语法"，只填 `emit*` = "多写几条动作"，全空 = 纯标签
- **不抛异常**。读段出错就 `push(diags, …)` 再交 `Claim::declined` 之类——反正别让谱面半懂不懂地往下编

### 3.2 上下文只有一只捕获袋

读段与产段之间**只有** `DelegateCapture`（`parser/ast.h`）：

| 字段 | 装什么 |
| --- | --- |
| `args` | `takeParams` 吃到的参数表 |
| `path` | `takePath` 吃到的路径（点与段原样，拼接是你的事） |
| `times` | `takeInstant` 吃到的时刻（数 + 单位原样，换算归 `feature/timeunit`） |
| `value` / `hasValue` | `takeValue` / `takeExpression` 吃到的值 |
| `block` | `takeBlock` 吃到的块（块体已按常规读好，编译仍在常规分派里做） |

- 不许把 `ReadSurface&` 存起来留给下次（下一次是另一条语句、另一个游标）
- 不许在插件里放"上次读到哪"的全局变量——同一份谱面编译两遍必须得到同一个结果
- 读段想留下的东西，全塞进捕获袋；产段不许假设袋子里有你没放的字段

### 3.3 只能用给定的手段

读的归解析器，产的归编排器，两张表见 `COMPILER.md` §2.3.4。除此之外什么都不许：

| 许 | 不许 |
| --- | --- |
| 读段：`atEnd` / `atBlock` / `takeParams` / `takePath` / `takeInstant` / `takeValue` / `takeExpression` / `takeBlock` | 自己写词法、自己切字符串、自己数括号 |
| 产段：`emitSet` / `emitSpawn`（`parser/emit.h`） | 直接改缓冲区、自己造 `Track`、排次序 |
| 只读 `world` / `stmt` / `cap` | 改对象表、改修饰词集合、改时刻基准 |
| 在产段里按"想要发生的次序"交若干动作 | 合并同刻动作、改已经交出去的动作 |

`runVerb`（动词方案）**不对代理开放**：那是"把一次动词调用摊成动作"的通道，归动词方案（§4）。

### 3.4 什么时候会被调用

不是每个修饰词每次都被调用。解析器按三条机械判据决定（`COMPILER.md` §2.3.3），全都满足才调读段：

1. 这个修饰词是**写出来的**（不是从块层继承来的——继承来的只进集合，不触发代理）；
2. 表里这一项有 `read`（你自己就是它）；
3. 本条语句里还没调过这个修饰词。

同一组里按**书写顺序**轮到你。你看不到排在你前面的项（它们已在修饰词集里）；后面那些项的值也已经读进集合，
所以**不必替它们操心**。

所以：**别指望在块内每条语句上被叫一次**；也**别在代理里等"值被用到"**——值怎么用是功能层读
本语句修饰词集时的事。

产段的调用时机是**编译期固定的**：本句自己的动作之前叫一遍 `before`，之后叫一遍 `after`，读段没认领就没有产段。

### 3.4.1 一句多个代理时你是其中一层

一句里有几个挂了代理的修饰词，就套几层（`COMPILER.md` §2.3.2）：

```
<aside:100ms><aside2:400ms> animate(…)

  aside.before      100ms
    aside2.before   400ms
      常规分派（本句自己的动作）
    aside2.after    600ms
  aside.after       300ms
```

- 前置按**书写次序**（外面那层先），收尾按**逆序**（里面那层先）——谁包住谁与书写次序一致
- 这条次序由编译器排放，**你不用知道还有谁**：只管自己那两个入口
- 交 `Claim::whole` 的读段会把后面那些修饰词的读段挡掉——它们**不会被调**，但它们的**值照样生效**
  （一读进来就进集合了，丢掉的只是各自的"读法检查"）

### 3.5 交回：不许吃一半就走

| 返回 | 游标 | 结果 |
| --- | --- | --- |
| `Claim::declined` | 任意 | `WM2069` 不认领 |
| `Claim::body` | 语句主体 / 块之前 | 正常：常规分派接着读 |
| `Claim::whole` | 已到收口 | 正常：整句归你 |
| `Claim::whole` | 未到收口 | `WM2069` 吃一半就走 |

理由：剩下的成分既不属于代理也不属于常规路径，没人负责。

- 只吃一点就交回去，交 `Claim::body`
- 自己吃完整句，交 `Claim::whole`，并且**游标必须在收口**（`atEnd()` 为真）
- 这句不是你要的形状，交 `Claim::declined`——这条修饰词本来就不该用在这句上，作者该改谱面或改表项
- `WM2069` 是**解析期**的错，所以整份谱面这一轮不出程序——与别的语法错一个待遇

### 3.6 四个骨架

**A. 只产不读**（标签已经够用，只是想顺手写几条动作——比如"每段开头的标记"）：

```cpp
void emitMarkBefore(EmitSurface& e) {
    emitSet(e.prog, 0.0, "card.transformer.position.z", numVal(0.25), e.stmt);
}
// 表里：mod.before = &emitMarkBefore;   // read 留空 = 不改读取
```

**B. 吃几个名字，再交回**（`<transform:(hero, world)>` 这一类：值在 `Modifier` 里，链路照常往下）：

```cpp
Claim readTransform(ReadSurface& s, const Modifier& m, DelegateCapture& cap) {
    cap.args = m.params;              // 值已经读过，这里只是搬进袋子
    return Claim::body;               // 让位：常规分派接着读主体
}
```

**C. 自己的一套语法**（插件自带一句写法，整句归它）：

```cpp
Claim readSink(ReadSurface& s, const Modifier& m, DelegateCapture& cap) {
    if (!s.takePath(cap.path)) return Claim::declined;      // 不是我要的形状
    if (!s.takeValue(cap.value)) return Claim::declined;
    cap.hasValue = true;
    return Claim::whole;              // 吃完了；游标已在收口，否则编译器报 WM2069
}

void emitSink(EmitSurface& e) {
    if (!e.cap.hasValue || e.cap.value.kind != VKind::number) return;
    emitSet(e.prog, 0.0, join(e.cap.path), numVal(e.cap.value.num), e.stmt);
}
```

**D. 前后包裹**（整段之前插一条、之后补一条——两段正好一个 `before` 一个 `after`）：

```cpp
Claim readWrap(ReadSurface& s, const Modifier& m, DelegateCapture& cap) {
    cap.value = m.value;  cap.hasValue = m.hasValue;
    return Claim::body;                     // 主体照常规编
}
void emitWrapBefore(EmitSurface& e) { emitSet(e.prog, e.cap.value.num, "…z", numVal(1.0), e.stmt); }
void emitWrapAfter (EmitSurface& e) { emitSet(e.prog, e.cap.value.num + 200.0, "…z", numVal(0.0), e.stmt); }
```

三条：收尾只能追加动作、不许改已交出去的动作；收尾的时刻基准照本句集合里的 `clock` 算，与前置一致；
"收尾排后面"是编译器按 §3.4.1 的次序排放的，不是你压栈的功劳（`COMPILER.md` §2.3.6）。

### 3.7 代理不负责"值怎么用"

代理只决定**接下来怎么读、顺手产什么**，不决定**值怎么用**。值放进语句的修饰词集、以及块内继承，
都是解析器的事（`COMPILER.md` §2.4 的三层栈）：代理无权往栈里写，块内继承也不会让读段在块内每条语句上被重调。

所以 `clock` 这类修饰词即使没挂代理，块内也照样继承——它的换算基准由功能层读"本语句集里的 `clock` 键"得到，
不靠代理留下的副作用。

**别指望你的键与别人的键互斥。** 不同键各占一维、同时生效（`GRAMMAR.md` §3「各管一维」）；只有登记进
同一个 `exclusive` 组的两项才会互斥。你的代理也不该去读别人的键来决定自己怎么办——那是功能层的事。

### 3.8 什么时候不该写代理

修饰词如果只是"给别的成分看的标签"，就别挂代理：`inherits`（要不要往下传）、`channel`（归哪条通道）、
`exclusive`（同组互斥）。这些字段本身已经够用，挂一个 `return Claim::body;` 的空读段只会让人以为它有语义。

判据两条，满足任意一条才挂：**它要不要改变"接下来怎么读"（挂 `read`）**、
**它要不要自己往缓冲区写动作（挂 `emit*`）**。只是"读完以后拿它做什么"，不挂。

## 4 · 动词方案怎么写

动词方案不是代理解析：它不读语法，只把"已经读好的参数"摊成动作。

**它什么时候被调**：宾语齐了那一刻，一次。读到动词时只挂一个待定项（`COMPILER.md` §2.5.1）——
因为宾语写在动词后面，读到动词时目标还不知道。

- 宾语**完整** → 读到的当场就调，不等收口
- 宾语**残缺** → 待定项先留着，等块读完、外层宾语读到、整块统一补一次（`GRAMMAR.md` §2「块内补全」），
  补出来那一刻再调
- 补不出来 → 不调，这条语句 0 条动作

摊平的结果填进待定项占住的那个位置，位置是读到动词时就定下的。

```cpp
// 登记：{ "bindWindow", PLAN_WINDOW, ... }
void planBindWindow(const VerbCall& call, Orchestrator& out) {
    out.set(call.at, "window.targetTitle", call.arg("title"), call.where);
    out.set(call.at, "window.fuzzy",       call.arg("fuzzy"), call.where);
    out.set(call.at, "window.ifBind",      true,            call.where);
}
```

**顺序是语义的一部分**：上面三条的顺序就是"先把标题和模糊开关备好，最后才翻 `ifBind`"。
播放器翻开关那一刻前两个值必须已经在表里，所以顺序写死，不靠原子性（`COMPILER.md` §2.9）。

规矩：**方案只翻译，不判断**。缺参数、类型不对在摊平之前就由解析器查表报了（`WM2066` 之类），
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
2. ~~吃整段的那个接口与"交回但不再处理剩余"是不是两个接口~~ 已收成 `Claim` 一档三值：
   `body` = 往下交，`whole` = 自己吃完，`declined` = 不认领。两段式落地后不再有 `proceed()`。
3. 插件之间的依赖顺序（A 的代理要吃 B 的语法）还没有规定，`#plugin` 的顺序是否即登记顺序，未定。
