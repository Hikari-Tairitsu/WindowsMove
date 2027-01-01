#include "compile.h"
#include "emit.h"
#include "expr.h"

#include "modifier.h"
#include "pronouns.h"
#include "timeunit.h"
#include "verbs.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <memory>
#include <string>

namespace wm {

namespace {

// 三层栈的"块层"（docs/COMPILER.md §2.4）：进块时把块头修饰词里 `inherits` 为真的那些
// 压进来（按表，不写死名字），块内语句合成自己的集合时从这份栈里取，同键内层覆盖。
// `outer` 是外层各块的宾语（从外到内，末尾是最内层），只管残缺宾语的补全（GRAMMAR §2）。
struct Ctx {
    // 块层栈：外→内。存的是 AST 里那些 `<…>` 的地址（语句活过整个编译段，地址稳定）。
    // 本句的修饰词集 = 这份栈 + 本句自己写的（覆盖栈上同键的），见 clockOf。
    std::vector<const Modifier*> mods;
    std::vector<std::vector<std::string>> outer;
    // 代词绑定账（`into` 往里记、`unbindPronoun` 从里退）。**账按作用域分层**：
    // 这份指着当前作用域的那一层（谱面层一层，每个块再开一层子账）。
    // 进块时换成 `childScope(*ctx.pronouns)`——只抄表项 `inherits` 为真的绑定，
    // 抄一份、不共享，所以块里解绑不动块外（docs/GRAMMAR.md §3「可继承」）
    std::shared_ptr<PronounAccounts> pronouns = std::make_shared<PronounAccounts>();
};

// 一条 `<clock:…>` 解成时间基准：写坏了也算"这一层就此定死"，不再往下看成继承来的那个
// （错已经说过了）。`quiet` = 块层那条已经在进块那一刻报过，块内每句借它时不再重复报。
bool timeBaseOfMod(const Modifier& m, const World& world, ClockSpec& out,
                   std::vector<Diag>& diags, bool quiet) {
    if (!m.hasValue || m.value.kind != VKind::ident) {
        if (!quiet) {
            push(diags, Layer::wm, Level::error, 2061, m.line, m.col,
                 "'<" + m.name + ":…>' needs an object name");
        }
        return true;
    }
    const ObjectDef* obj = world.find(m.value.text);
    if (!obj) {
        if (!quiet) {
            push(diags, Layer::pre, Level::error, 2011, m.line, m.col,
                 "no such object '" + m.value.text + "'");
        }
        return true;
    }
    if (!hasComponent(*obj, m.name)) {
        if (!quiet) {
            push(diags, Layer::pre, Level::error, 2013, m.line, m.col,
                 "object '" + obj->name + "' has no '" + m.name + "' component");
        }
        return true;
    }
    timeBasisOf(m.name, *obj, out);
    return true;
}

// 这一句该按哪个时间基准解释（docs/COMPILER.md §2.4 三层栈，外→内同键内层覆盖）：
// 本句自己写的 > 块层栈里最内层的 > 全局默认。跨层覆盖不算错，同一层写两遍才是（WM2087）。
ClockSpec clockOf(const Stmt& s, const World& world, const Ctx& inherited,
                  std::vector<Diag>& diags) {
    for (const Modifier& m : s.mods) {
        if (!isTimeBasisComponent(m.name)) continue;
        ClockSpec own;
        timeBaseOfMod(m, world, own, diags, false);
        return own;
    }
    for (auto it = inherited.mods.rbegin(); it != inherited.mods.rend(); ++it) {
        if (!isTimeBasisComponent((*it)->name)) continue;
        ClockSpec base;
        timeBaseOfMod(**it, world, base, diags, true);
        return base;
    }
    return ClockSpec{};
}

// 一个值读成绝对时刻（ms）：绝对 = origin + 读数 × 单位长度（唯一换算式）
bool toAbsoluteMs(const Value& v, const ClockSpec& ctx, double& out, std::vector<Diag>& diags) {
    if (v.kind != VKind::number) {
        push(diags, Layer::wm, Level::error, 2062, v.line, v.col,
             "a time must be a number with a unit");
        return false;
    }
    const std::string unit = v.unit.empty() ? ctx.unit : v.unit;
    double len = 1.0;
    if (!unitLength(unit, ctx.bpm, len)) {
        push(diags, Layer::wm, Level::error, 2060, v.line, v.col,
             "unknown time unit '" + unit + "'");
        return false;
    }
    out = ctx.origin + v.num * len;
    return true;
}

// 这条语句上的修饰词里，登记了却在 v0.1 不改变结果的，明说一句（WM3015）。
// 不认识的修饰词已经由预处理报了 LNK2011，这里不重报。
void warnUnappliedModifiers(const Stmt& s, const SymTable& sym, std::vector<Diag>& diags) {
    for (const Modifier& m : s.mods) {
        if (!sym.find(m.name, SymKind::modifier)) continue;
        if (modifierAffectsCompile(m.name)) continue;
        push(diags, Layer::wm, Level::warn, 3015, m.line, m.col,
             "'<" + m.name + ">' is registered but changes nothing in v0.1");
    }
}

// 同一层里写两遍才是错（docs/COMPILER.md §2.4）；跨层一律取覆盖，不报错。
// 两个判据、一条码（WM2087）：同一个键写了两遍；两个修饰词登记在同一个 `exclusive` 组里
// （同时出现就是把同一件事管了两遍）。两者的改法一样——留一个——所以不拆码。
void checkModifierLayer(const Stmt& s, std::vector<Diag>& diags) {
    for (size_t j = 1; j < s.mods.size(); ++j) {
        for (size_t i = 0; i < j; ++i) {
            if (s.mods[i].name != s.mods[j].name) continue;
            push(diags, Layer::wm, Level::error, 2087, s.mods[j].line, s.mods[j].col,
                 "'<" + s.mods[j].name + ">' is written twice in one layer: keep one");
            break;
        }
    }
    for (size_t j = 1; j < s.mods.size(); ++j) {
        const ModifierDef* b = findModifier(s.mods[j].name);
        if (b == nullptr || b->exclusive.empty()) continue;
        for (size_t i = 0; i < j; ++i) {
            const ModifierDef* a = findModifier(s.mods[i].name);
            if (a == nullptr || a->exclusive != b->exclusive) continue;
            if (a->name == b->name) continue;   // 同键那条上面已经报过
            push(diags, Layer::wm, Level::error, 2087, s.mods[j].line, s.mods[j].col,
                 "'<" + a->name + ">' and '<" + b->name + ">' both set group '" +
                     b->exclusive + "': keep one");
            break;
        }
    }
}

// 代理的产段（两段式的后一段，docs/COMPILER.md §2.3.6）：从捕获袋里取值，往缓冲区写动作。
// 编译器只按表叫，不问里面写了什么——"吃"在解析期，"产"在这里，中间只有那只袋子。
//
// 一句里挂了几个代理时，它们是**嵌套**的（前一环把剩下的交给后一环）：
//    A.pre  B.pre  本句自己的动作  B.post  A.post
// 所以前置按书写次序、收尾按逆序——这样"谁包住谁"与书写次序一致。
void runDelegateEmits(const Stmt& s, bool before, const World& world, Program& prog,
                      std::vector<Diag>& diags) {
    const size_t n = s.delegates.size();
    for (size_t k = 0; k < n; ++k) {
        const DelegateCall& c = s.delegates[before ? k : n - 1 - k];
        const ModifierDef* def = findModifier(c.name);
        if (def == nullptr) continue;
        const EmitFn fn = before ? def->before : def->after;
        if (fn == nullptr) continue;
        EmitSurface es{s, c.cap, world, prog, diags};
        fn(es);
    }
}

// true / false 两种写法都认，数字非零也算真
bool asBool(const Value& v, bool& out) {
    if (v.kind == VKind::ident) {
        if (v.text == "true")  { out = true;  return true; }
        if (v.text == "false") { out = false; return true; }
        return false;
    }
    if (v.kind == VKind::number) { out = (v.num != 0.0); return true; }
    return false;
}

// 右边能直接写下的东西：数、true/false、字符串、裸名字
bool asVal(const Value& v, Val& out) {
    if (v.kind == VKind::number) { out = numVal(v.num); return true; }
    if (v.kind == VKind::str)    { out = textVal(v.text); return true; }
    if (v.kind == VKind::ident) {
        bool b = false;
        if (asBool(v, b)) { out = boolVal(b); return true; }
        out = textVal(v.text);
        return true;
    }
    return false;
}

std::string joinPath(const std::vector<std::string>& parts, size_t from) {
    std::string out;
    for (size_t i = from; i < parts.size(); ++i) {
        if (i > from) out.push_back('.');
        out += parts[i];
    }
    return out;
}

// 「完整」只有一个判据：第一段落地在一件东西上（对象名），后面每段在上一段的成员表里查
// （GRAMMAR §2）。段数不参与判断——`arm.hand.fill` 完整，`transformer.angle` 残缺。
bool isCompleteObject(const std::vector<std::string>& path, const World& world) {
    return !path.empty() && world.find(path[0]) != nullptr;
}

// 块内补全：从最内层往外试，把所在块的宾语拼在残缺宾语**内侧**，拼出完整宾语就收，
// 不再往外看（近者优先，遮蔽而非歧义）。一直试到最外层都拼不出来才是错（WM2070）。
// 拼出来完整但那里没这个成员，是后面查成员的事——这里不继续往外试（不替作者猜）。
bool resolveObjectPath(const std::vector<std::string>& path, const Ctx& ctx, const World& world,
                       std::vector<std::string>& out, std::vector<Diag>& diags, const Stmt& s) {
    out.clear();
    if (path.empty()) return true;                       // 没写宾语
    if (isCompleteObject(path, world)) { out = path; return true; }
    for (auto it = ctx.outer.rbegin(); it != ctx.outer.rend(); ++it) {
        if (it->empty()) continue;
        std::vector<std::string> cand = *it;
        cand.insert(cand.end(), path.begin(), path.end());
        if (isCompleteObject(cand, world)) { out = std::move(cand); return true; }
    }
    push(diags, Layer::wm, Level::error, 2070, s.line, s.col,
         "the object '" + joinPath(path, 0) + "' in this block cannot be completed: no enclosing "
         "block names an object");
    return false;
}

// —— 代词（docs/GRAMMAR.md §3、docs/LINKER.md §5.7）——
//
// 展开在**用处**发生：这里只负责"这个名字此刻展开成什么"，不替作者保存一份影子。
// 顺序由表项 `compare` 一档决定；`random` 不在这里排——只登记一个候选组，
// 装载期洗一次、各处按自己的序号取一项（docs/PLAYER.md §4.2）。
struct Expansion {
    bool                     ok = false;
    std::vector<std::string> items;       // 展开结果（排过的；random 时是账上原样）
    std::string              path;        // 展开出的那一条（picked 时是第 0 项，只用来量形状）
    bool                     picked = false;
    int                      pick = -1;
    int                      pickIndex = 0;
    std::string              tail;        // 候选同形时，对象之后的那一段（"window.x"）
};

// 一条路径切成段（代词产物一律是路径，所以按 '.' 切）
std::vector<std::string> splitPath(const std::string& text) {
    std::vector<std::string> out;
    size_t pos = 0;
    for (;;) {
        const size_t next = text.find('.', pos);
        out.push_back(text.substr(pos, next == std::string::npos ? std::string::npos : next - pos));
        if (next == std::string::npos) break;
        pos = next + 1;
    }
    return out;
}

std::string joinFrom(const std::vector<std::string>& parts, size_t from) {
    std::string out;
    for (size_t i = from; i < parts.size(); ++i) {
        if (i > from) out.push_back('.');
        out += parts[i];
    }
    return out;
}

bool paramKnown(const PronounDef& def, const std::string& key) {
    for (const std::string& p : def.params) {
        if (p == key) return true;
    }
    return false;
}

// 值域的名字（只给 WM2072 的消息用）：这一族装的是什么，写给人看
const char* targetText(PronounTarget t) {
    switch (t) {
    case PronounTarget::object:   return "an object";
    case PronounTarget::action:   return "an action";
    case PronounTarget::group:    return "a group of objects";
    case PronounTarget::resource: return "a resource";
    }
    return "something";
}

// 展开一个代词引用。`atKnown` 是这句自己的时刻（知道的时候才查"引用早于绑定"）
Expansion expandPronoun(const PronounRef& r, const Ctx& ctx, Program& prog, std::vector<Diag>& diags,
                        double at, bool atKnown) {
    Expansion e;
    const PronounDef* def = findPronoun(r.name);
    if (!def) {
        push(diags, Layer::wm, Level::error, 2071, r.line, r.col,
             "no pronoun by the name '" + r.name + "'");
        return e;
    }
    for (const Arg& a : r.params) {
        if (!paramKnown(*def, a.key)) {
            push(diags, Layer::wm, Level::error, 2073, r.line, r.col,
                 "the pronoun '" + r.name + "' has no property '" + a.key + "'");
            return e;
        }
    }

    // 值域判据（docs/GRAMMAR.md §3「值域不符与基数不符各报一条码」）：展开出来的东西是拿去当
    // **宾语**用的，宾语位上要的是"对象"。所以能不能站这儿只看表项的 `target`：
    // object（对一件东西）与 group（对一批东西）可以；action（动作不是对象）、
    // resource（资源不是对象）不行 → WM2072。这一条在查绑定之前判——值域是这一族的天性，
    // 与这一处绑没绑上无关。
    if (def->target != PronounTarget::object && def->target != PronounTarget::group) {
        push(diags, Layer::wm, Level::error, 2072, r.line, r.col,
             "'[" + r.name + "]' holds " + targetText(def->target) +
                 ": it cannot stand where an object is expected");
        return e;
    }

    // 账按作用域分：这里只看**当前**这一层。外层的绑定能不能看见，由表项 `inherits` 定
    //（进块时已经抄过一遍了），所以这里不往上找（docs/GRAMMAR.md §3「可继承」）
    const PronounAccount* account = ctx.pronouns->find(r.name);

    // 取哪些访问号：写了的先都查一遍（缺了就报），再**按账上原样**挑出来——
    // 位次是绑定先后，不是第二项里写的顺序（docs/GRAMMAR.md §3.3）
    std::vector<const PronounBind*> sel;
    if (r.accesses.empty()) {
        if (account) {
            for (const PronounBind& b : account->items) sel.push_back(&b);
        }
    } else {
        for (const std::string& a : r.accesses) {
            bool found = false;
            if (account) {
                for (const PronounBind& b : account->items) {
                    if (b.access == a) { found = true; break; }
                }
            }
            if (!found) {
                if (!def->inherits && ctx.pronouns->boundOutside(r.name, a)) {
                    // 外层绑了、这一族却没声明 inherits：改法是改表项，不是补 `into`
                    push(diags, Layer::wm, Level::error, 2086, r.line, r.col,
                         "'[" + r.name + ", " + a +
                             "]' is bound outside this scope, and '" + r.name +
                             "' does not declare 'inherits': the binding does not come into the block");
                } else {
                    push(diags, Layer::wm, Level::error, 2076, r.line, r.col,
                         "nothing is bound to '[" + r.name + ", " + a +
                             "]' here: the 'into' is missing or written elsewhere");
                }
                return e;
            }
        }
        if (account) {
            for (const PronounBind& b : account->items) {
                for (const std::string& a : r.accesses) {
                    if (a == b.access) { sel.push_back(&b); break; }
                }
            }
        }
    }
    if (sel.empty()) {
        push(diags, Layer::wm, Level::error, 2076, r.line, r.col,
             "nothing is bound to '[" + r.name + "]' here: the 'into' is missing or written elsewhere");
        return e;
    }
    if (atKnown) {
        for (const PronounBind* b : sel) {
            if (b->at > at + 1e-9) {
                push(diags, Layer::wm, Level::error, 2077, r.line, r.col,
                     "'[" + r.name + ", " + b->access + "]' is bound at " +
                         std::to_string(static_cast<long long>(b->at)) +
                         "ms, later than this use");
                return e;
            }
        }
    }

    std::vector<std::string> items;
    items.reserve(sel.size());
    for (const PronounBind* b : sel) items.push_back(b->product);

    // 顺序：none / default 不排、账上原样；random 只留标记；模式名走比较函数排一次
    const bool shuffle = orderByCompare(*def, items);

    // 选取：`[代词, …][序号, 属性:值…]`（像列表那样按下标取，只许非负）
    long long index = -1;
    if (r.hasSelect) {
        for (const Arg& a : r.selectParams) {
            if (a.key != "only") {
                push(diags, Layer::wm, Level::error, 2082, r.line, r.col,
                     "'" + a.key + "' is not a selection property (v0.1 knows 'only:')");
                return e;
            }
            push(diags, Layer::wm, Level::warn, 3017, r.line, r.col,
                 "'only:' is taken but does not filter in v0.1");
        }
        if (def->card == Card::one) {
            push(diags, Layer::wm, Level::error, 2080, r.line, r.col,
                 "'" + r.name + "' holds one thing: it has no n-th to pick");
            return e;
        }
        if (!r.indices.empty()) index = r.indices[0];
        if (index < 0) {
            push(diags, Layer::wm, Level::error, 2079, r.line, r.col,
                 "a selection index counts from 0 up: no negative indices");
            return e;
        }
        if (index >= static_cast<long long>(items.size())) {
            push(diags, Layer::wm, Level::error, 2078, r.line, r.col,
                 "the selection index " + std::to_string(index) + " is out of range: '" + r.name +
                     "' holds " + std::to_string(items.size()));
            return e;
        }
    }

    if (index >= 0) {
        if (!shuffle) {
            e.items = items;
            e.path  = items[static_cast<size_t>(index)];
            e.ok    = true;
            return e;
        }
        // compare = random：给候选组留位置。这一组几项的组件与参数必须一致
        // （差别只在对象那一段），否则装载期挑完也拼不出正确的路径（WM2083）
        const std::vector<std::string> firstShape = splitPath(items[0]);
        for (const std::string& it : items) {
            const std::vector<std::string> shape = splitPath(it);
            if (shape.size() != firstShape.size() ||
                joinFrom(shape, 1) != joinFrom(firstShape, 1)) {
                push(diags, Layer::wm, Level::error, 2083, r.line, r.col,
                     "the candidates of '[" + r.name + "]' disagree in shape: '" + items[0] +
                         "' vs '" + it + "'");
                return e;
            }
        }
        PickGroup group;
        for (const std::string& it : items) group.objects.push_back(splitPath(it)[0]);
        e.picked    = true;
        e.pick      = static_cast<int>(prog.picks.size());
        e.pickIndex = static_cast<int>(index);
        e.tail      = joinFrom(firstShape, 1);
        e.path      = items[0];
        e.items     = items;
        e.ok        = true;
        prog.picks.push_back(std::move(group));
        return e;
    }

    if (items.size() == 1) {
        e.items = items;
        e.path  = items[0];
        e.ok    = true;
        return e;
    }
    // 一组东西交给只要一个的地方：不许自动取一个
    push(diags, Layer::wm, Level::error, 2074, r.line, r.col,
         "'[" + r.name + "]' unfolds into " + std::to_string(items.size()) +
             " things: it needs a selection, e.g. '[" + r.name + ", …][0]'");
    return e;
}

// 绑定：`… into [代词名, 访问号]`（docs/GRAMMAR.md §3.2）。产物就是这句的宾语。
void bindInto(const Stmt& s, const std::vector<std::string>& path, const Ctx& ctx,
              std::vector<Diag>& diags, double at) {
    if (!s.hasInto) return;
    const PronounRef& r = s.into;
    const PronounDef* def = findPronoun(r.name);
    if (!def) {
        push(diags, Layer::wm, Level::error, 2071, r.line, r.col,
             "no pronoun by the name '" + r.name + "'");
        return;
    }
    for (const Arg& a : r.params) {
        if (!paramKnown(*def, a.key)) {
            push(diags, Layer::wm, Level::error, 2073, r.line, r.col,
                 "the pronoun '" + r.name + "' has no property '" + a.key + "'");
            return;
        }
    }
    if (r.accesses.empty()) {
        push(diags, Layer::wm, Level::error, 2073, r.line, r.col,
             "'into [" + r.name + "]' needs an access number");
        return;
    }
    if (path.empty()) {
        push(diags, Layer::wm, Level::error, 2084, s.line, s.col,
             "'into' has nothing to bind: this statement names no object");
        return;
    }

    PronounAccount& account = ctx.pronouns->open(r.name);
    const std::string product = joinPath(path, 0);
    for (const std::string& a : r.accesses) {
        bool had = false;
        for (const PronounBind& b : account.items) {
            if (b.access == a) { had = true; break; }
        }
        if (had && !def->repeat) {
            push(diags, Layer::wm, Level::error, 2085, r.line, r.col,
                 "'[" + r.name + ", " + a + "]' is already bound and '" + r.name +
                     "' does not repeat");
            return;
        }
        account.items.push_back(PronounBind{a, product, at});
    }
}

// 生成动词的词块后方挂 `into`（docs/GRAMMAR.md §3「两处挂点」第二处）。
// 产物是"这一次造出来的那件东西"，它一定在语句里写得出来，取法按表定、不看动词名：
//   · 没有宾语 —— 生成动词把自己的名字写在第一个位置参数里（`generateObject(card)`、
//     `createPrefab(dance::card)`），那就是产物
//   · 有宾语   —— 这句是在给宾语挂东西（`attachComponent(…) => card`），产物就是宾语
// 这类动词没有时刻：绑定时刻取起拍那一刻，也就是起拍之后第一刻就能用。
void bindProduct(const Stmt& s, const Ctx& ctx, std::vector<Diag>& diags) {
    std::vector<std::string> product;
    if (s.hasObject) {
        for (const std::string& f : s.objectPath) product.push_back(f);
    } else if (!s.args.empty() && s.args[0].value.kind == VKind::ident) {
        product.push_back(s.args[0].value.text);
    }
    if (product.empty()) {
        push(diags, Layer::wm, Level::error, 2084, s.line, s.col,
             "'into' has nothing to bind: this statement names no object");
        return;
    }
    bindInto(s, product, ctx, diags, 0.0);
}

void compileAssign(const Stmt& s, const std::vector<std::string>& path, const World& world,
                   Program& prog, std::vector<Diag>& diags, const Ctx& ctx,
                   int pick, int pickIndex, const std::string& tail) {
    if (path.size() < 3) {
        push(diags, Layer::wm, Level::error, 2057, s.line, s.col,
             "'=()=' targets one member: '" + joinPath(path, 0) + "'");
        return;
    }
    if (!s.hasAssignTime) {
        push(diags, Layer::wm, Level::warn, 3005, s.line, s.col,
             "'=()=' without a time does nothing in v0.1");
        return;
    }
    if (s.assignValues.empty()) {
        push(diags, Layer::wm, Level::warn, 3006, s.line, s.col,
             "'=()=' that only moves the clock is not implemented in v0.1");
        return;
    }

    const ClockSpec spec = clockOf(s, world, ctx, diags);
    double at = 0.0;
    if (!toAbsoluteMs(s.assignTime, spec, at, diags)) return;

    Val v;
    if (!asVal(s.assignValues[0], v)) {
        push(diags, Layer::wm, Level::error, 2058, s.assignValues[0].line,
             s.assignValues[0].col,
             "'=()=' sets a number, true/false, or a string");
        return;
    }
    if (s.assignValues.size() > 1) {
        push(diags, Layer::wm, Level::error, 2058, s.assignValues[1].line,
             s.assignValues[1].col, "a member holds one value: too many after '=()='");
        return;
    }

    if (pick >= 0) {
        // 宾语的对象那一段留给装载期挑：路径只写后半段，挑完再拼
        const std::string rest = tail.empty() ? "" : "." + tail;
        Event ev;
        ev.time      = at;
        ev.kind      = EventKind::set;
        ev.path      = rest.empty() ? std::string() : tail;
        ev.value     = std::move(v);
        ev.pick      = pick;
        ev.pickIndex = pickIndex;
        ev.line      = s.line;
        ev.col       = s.col;
        prog.events.push_back(std::move(ev));
        return;
    }
    emitSet(prog, at, joinPath(path, 0), std::move(v), s);
}

// 动作动词的通用前置：解析器只做与具体功能无关的四件事——宾语分段（第一段对象、
// 第二段组件、后面是成员）、对象存在、组件挂着、（按方案声明的个数）把位置参数
// 换算成绝对时刻，外加把值是 `$…$` 的参数解析成表达式。剩下的全交给 feature 的方案。
void runVerbPlan(const Stmt& s, const std::vector<std::string>& path, const World& world,
                 const SymTable& sym, Program& prog, std::vector<Diag>& diags,
                 const VerbPlanDef& plan, const Ctx& ctx, int pick = -1, int pickIndex = 0) {
    VerbCall call{s, world, path, pick, pickIndex, {}, {}, {}, 0.0, {}, {}, {}, {},
                  ctx.pronouns.get(), prog, diags};

    if (plan.target == VerbTarget::none) {
        // 不要宾语的动词：编译器自己的机件（`unbindPronoun`）。一个动作也不产
        plan.plan(call);
        return;
    }

    if (path.size() >= 2) {
        call.object    = path[0];
        call.component = path[1];
        call.rest.assign(path.begin() + 2, path.end());
    }

    if (plan.target == VerbTarget::component) {
        // 宾语必须正好「对象.组件」，且组件就是方案登记的那个（解析器不认识组件名）
        if (path.size() != 2 || call.component != plan.component) {
            push(diags, Layer::wm, Level::error, 2063, s.line, s.col,
                 "'" + s.head + "' targets the '" + plan.component + "' component: '=> obj." +
                     plan.component + "'");
            return;
        }
        const ObjectDef* obj = world.find(call.object);
        if (!obj) {
            push(diags, Layer::pre, Level::error, 2011, s.line, s.col,
                 "no such object '" + call.object + "'");
            return;
        }
        if (!hasComponent(*obj, call.component)) {
            push(diags, Layer::wm, Level::error, 2067, s.line, s.col,
                 "object '" + obj->name + "' has no '" + call.component + "' component");
            return;
        }
    } else {
        // member：宾语够长时先把前两段查掉；不够长的由方案自己报它的码（WM2050 / WM2053）
        if (path.size() >= 2) {
            const ObjectDef* obj = world.find(call.object);
            if (!obj) {
                push(diags, Layer::pre, Level::error, 2011, s.line, s.col,
                     "no such object '" + call.object + "'");
                return;
            }
            if (!hasComponent(*obj, call.component)) {
                push(diags, Layer::wm, Level::error, 2067, s.line, s.col,
                     "object '" + obj->name + "' has no '" + call.component + "' component");
                return;
            }
        }
    }

    for (const Arg& a : s.args) {
        if (a.key.empty()) call.positional.push_back(&a);
        else               call.named.push_back(&a);
    }

    // 值是表达式的参数先解析好，按 stmt.args 的下标对齐（方案自己知道哪个键要表达式）
    call.exprs.reserve(s.args.size());
    for (const Arg& a : s.args) {
        if (a.value.kind == VKind::expr) call.exprs.push_back(parseExpr(a.value, sym, diags));
        else                             call.exprs.push_back(Expr{});
    }

    if (plan.timeCount > 0) {
        if (call.positional.empty()) {
            push(diags, Layer::wm, Level::error, 2066, s.line, s.col,
                 "'" + s.head + "' needs a time as its first argument: " + s.head + "(500ms, …)");
            return;
        }
        const ClockSpec spec = clockOf(s, world, ctx, diags);
        for (int i = 0; i < plan.timeCount && i < static_cast<int>(call.positional.size()); ++i) {
            double ms = 0.0;
            if (!toAbsoluteMs(call.positional[i]->value, spec, ms, diags)) return;
            call.times.push_back(ms);
        }
        call.at = call.times[0];
    }

    plan.plan(call);
}

void compileBody(const std::vector<Stmt>& stmts, const World& world, const SymTable& sym,
                 Program& prog, std::vector<Diag>& diags, bool afterBegin, const Ctx& ctx);

// 这句自己的起始时刻。只给"引用早于绑定"（WM2077）判断用：换算不在这里报错，
// 真报错留给正经那一趟（同一条值会被换两次，错只算一次）。
bool startTimeOf(const Stmt& s, int timeCount, const World& world, const Ctx& ctx, double& out) {
    if (timeCount <= 0) return false;
    const Arg* first = nullptr;
    for (const Arg& a : s.args) {
        if (a.key.empty()) { first = &a; break; }
    }
    if (!first || first->value.kind != VKind::number) return false;
    std::vector<Diag> quiet;
    const ClockSpec spec = clockOf(s, world, ctx, quiet);
    return toAbsoluteMs(first->value, spec, out, quiet);
}

// 一段语句（文件层，或某个块体）。`afterBegin` 说谱面段开始了没有；
// `ctx` 是外面几层块头定下的默认值。
void compileBody(const std::vector<Stmt>& stmts, const World& world, const SymTable& sym,
                 Program& prog, std::vector<Diag>& diags, bool afterBegin, const Ctx& ctx) {
    for (const Stmt& s : stmts) {
        if (s.hasHead && s.head.rfind('#', 0) == 0) continue;   // 指令归预处理

        // 界标：名字是符号表里的 landmark（解析器不认识 "begin" 这个字）
        if (s.hasHead) {
            if (sym.find(s.head, SymKind::landmark)) {
                afterBegin = true;
                continue;
            }
        }

        if (!afterBegin) {
            // 谱面段从界标之后开始：之前出现"要时间的东西"，说出来（WM2003）。
            // 生成动词归预处理造对象，这里不排进时间轴——**但它的词块后方能挂代词**
            //（docs/GRAMMAR.md §3「两处挂点」第二处）：绑的是这一次造出来的东西。
            if (s.isAssign) {
                push(diags, Layer::wm, Level::error, 2003, s.line, s.col,
                     "'=()=' before 'begin': the timeline starts at 'begin'");
            } else if (s.hasHead) {
                const Sym* v = sym.find(s.head, SymKind::verb);
                if (v && v->vclass == VerbClass::action) {
                    push(diags, Layer::wm, Level::error, 2003, s.line, s.col,
                         "'" + s.head + "' before 'begin': the timeline starts at 'begin'");
                } else if (v && v->vclass == VerbClass::spawn && s.hasInto) {
                    bindProduct(s, ctx, diags);
                }
            }
            continue;
        }

        warnUnappliedModifiers(s, sym, diags);
        checkModifierLayer(s, diags);

        // 整句归了代理（解析期的 `Claim::whole`）：没有主体可编，两段产段照跑
        if (s.delegateClaimed) {
            runDelegateEmits(s, true, world, prog, diags);
            runDelegateEmits(s, false, world, prog, diags);
            continue;
        }

        // 宾语先解一遍：完整的原样用；残缺的由外层各块的宾语补全（GRAMMAR §2 块内补全）。
        // 补不出来就是 WM2070，这一句不再往下走。宾语位上是个代词时，展开在**这里**发生
        // （用处展开，不存影子）；`compare = random` 的只登记候选组，挑选留给装载期。
        std::vector<std::string> path;
        int pick = -1;
        int pickIndex = 0;
        std::string tail;
        const VerbPlanDef* plan = s.hasHead ? findVerbPlan(s.head) : nullptr;
        // 方案不要宾语的那些动词（`VerbTarget::none`，编译器自己的机件，如 `unbindPronoun`）：
        // 方括号是**它的宾语**，不是"这个位置上放一个产物"，所以不在这一层展开——
        // 由方案自己去账上按编号退（`feature/pronouns.cpp` 的 `planUnbindPronoun`）
        const bool pronounIsOwnArgument = plan != nullptr && plan->target == VerbTarget::none;
        if (s.objectIsPronoun && pronounIsOwnArgument) {
            // 什么都不做：path 留空，交给方案
        } else if (s.objectIsPronoun) {
            double at = 0.0;
            const bool atKnown = startTimeOf(s, plan ? plan->timeCount : 0, world, ctx, at);
            const Expansion exp = expandPronoun(s.objectPronoun, ctx, prog, diags, at, atKnown);
            if (!exp.ok) continue;
            path = splitPath(exp.path);
            // 代词后面接的成员段（`=> [obj, o1].transformer.position.x`）：接在展开出来的那一截之后，
            // 合起来才是这个宾语。解析器只把两截都读进来，拼在这里（docs/GRAMMAR.md §3）
            for (const std::string& seg : s.objectPath) path.push_back(seg);
            if (exp.picked) {
                pick      = exp.pick;
                pickIndex = exp.pickIndex;
                tail      = exp.tail;
                if (!s.objectPath.empty()) {
                    const std::string extra = joinPath(s.objectPath, 0);
                    tail = tail.empty() ? extra : tail + "." + extra;
                }
            }
        } else if (!resolveObjectPath(s.objectPath, ctx, world, path, diags, s)) {
            continue;
        }
        const size_t evBefore = prog.events.size();

        // 代理的前置动作：在本句自己的动作之前（已在 evBefore 之后，所以 `into` 也能看见它们）
        runDelegateEmits(s, true, world, prog, diags);

        if (s.block) {
            // 块分三种：
            //   什么都没有的块（无修饰词、无块头、无宾语）——没东西可做，PRE3010
            //   带修饰词 / 带宾语的块——只是个作用域：块头的默认值下沉，宾语给块内当补全的前缀
            //   带块头语句的块——块体先编（用它的宾语当前缀），块头那一句最后归约
            //      （宾语写在 `}` 之后，所以外层动作提交得晚；顺序按时刻、同刻按书写序，不重排）
            const bool bare = s.mods.empty() && !s.hasHead && !s.isAssign && path.empty();
            if (s.block->body.empty()) {
                push(diags, Layer::wm, Level::warn, 3010, s.line, s.col,
                     "an empty block does nothing in v0.1");
            } else if (bare) {
                push(diags, Layer::wm, Level::warn, 3010, s.line, s.col,
                     "bare blocks are not compiled in v0.1");
                continue;
            }
            Ctx inner = ctx;
            // 进块就是换一层账：外层里 `inherits` 为真的绑定抄下来，其余留在块外
            //（docs/GRAMMAR.md §3「可继承」、§4「只有标了继承的才往下传」）
            inner.pronouns = childScope(*ctx.pronouns);
            // 块层同理，但下沉**只按表**（COMPILER §2.4）：`inherits` 为真的修饰词压进子层，
            // 代码里不写死"clock 会传下去"——换个修饰词在表里打上 inherits，它就照样下沉。
            for (const Modifier& m : s.mods) {
                const ModifierDef* def = findModifier(m.name);
                if (def == nullptr || !def->inherits) continue;
                inner.mods.push_back(&m);
            }
            // 块头的时间基准在这里先解一次：写坏的那条当场报出来，块内每句不再重报
            for (const Modifier& m : s.mods) {
                if (!isTimeBasisComponent(m.name)) continue;
                ClockSpec own;
                timeBaseOfMod(m, world, own, diags, false);
                break;
            }
            if (!path.empty()) inner.outer.push_back(path);
            compileBody(s.block->body, world, sym, prog, diags, true, inner);
        }

        if (s.isAssign) {
            compileAssign(s, path, world, prog, diags, ctx, pick, pickIndex, tail);
        } else if (plan) {
            // 自带方案的动词一律交出去：解析器只做前置检查与时刻换算，
            // 一个动词归约成几条动作由方案自己定（docs/FEATURES.md、WMB.md §0.1）
            runVerbPlan(s, path, world, sym, prog, diags, *plan, ctx, pick, pickIndex);
        } else if (s.hasHead) {
            const Sym* v = sym.find(s.head, SymKind::verb);
            if (v && v->vclass == VerbClass::spawn) {
                push(diags, Layer::wm, Level::warn, 3011, s.line, s.col,
                     "'" + s.head + "' after 'begin' is not scheduled in v0.1");
            } else {
                // 名字在符号表里（否则链接层已经报过），但这一版不排它——说出来，别当没看见
                push(diags, Layer::wm, Level::warn, 3013, s.line, s.col,
                     "'" + s.head + "' is not scheduled in v0.1");
            }
        }

        // `into`：产物就是这句的宾语，绑定时刻取这句动作的起始时间
        //（同刻按书写序：编译是按书写序走的，账上 append 就是那个次序）
        if (s.hasInto) {
            double at    = 0.0;
            bool   known = false;
            for (size_t i = evBefore; i < prog.events.size(); ++i) {
                if (!known || prog.events[i].time < at) { at = prog.events[i].time; known = true; }
            }
            bindInto(s, path, ctx, diags, known ? at : 0.0);
        }

        // 代理的收尾动作：本句自己的动作之后（逆序，好让嵌套关系跟书写次序一致）
        runDelegateEmits(s, false, world, prog, diags);
    }
}

} // namespace

void compileChart(const std::vector<Stmt>& stmts, const World& world, const SymTable& sym,
                  Program& prog, std::vector<Diag>& diags) {
    // 静态区（对象表与初值表）由预处理器出口交过来（`pre::buildInitialValues`）；
    // 编译段只往里添事件，不动对象与初值——它算的是"什么时候变成什么"。
    compileBody(stmts, world, sym, prog, diags, false, Ctx{});

    // 事件按时刻排；同一刻保持书写顺序（顺序就是语义，不去猜依赖）
    std::stable_sort(prog.events.begin(), prog.events.end(),
                     [](const Event& a, const Event& b) { return a.time < b.time; });
}

// 功能实现方写缓冲区只用这两个（parser/emit.h）。
// 这里造出来的是**动作**，不是动词：动词名到此为止，`emitSet` / `emitSpawn` 只管
// "哪一刻、哪个参数、变成什么"（docs/WMB.md §0.1）。所以一个动词可以产好几条，
// 也可以一条都不产（编译期的事落在初值表里）。
void emitSet(Program& prog, double time, std::string path, Val value, const Stmt& where) {
    Event ev;
    ev.time  = time;
    ev.kind  = EventKind::set;
    ev.path  = std::move(path);
    ev.value = std::move(value);
    ev.line  = where.line;
    ev.col   = where.col;
    prog.events.push_back(std::move(ev));
}

void emitSpawn(Program& prog, double time, std::string object, const Stmt& where) {
    Event ev;
    ev.time   = time;
    ev.kind   = EventKind::spawn;
    ev.object = std::move(object);
    ev.line   = where.line;
    ev.col    = where.col;
    prog.events.push_back(std::move(ev));
}

} // namespace wm
