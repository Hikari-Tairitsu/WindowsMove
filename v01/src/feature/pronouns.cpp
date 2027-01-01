// 代词表与绑定账（docs/GRAMMAR.md §3、docs/LINKER.md §5.7）。
//
// 内核只装一个：`group`（`target = group, card = many, compare = none`）。
// 它是"一批语句共享一条时间轴"的范本，也是 v0.1 里唯一在用的代词。
// 别的代词由插件/宿主 registerPronoun 添进来——添进来的和内核的没有特权差别。

#include "pronouns.h"

#include <algorithm>

#include "verbs.h"

namespace wm {

namespace {

std::vector<PronounDef>& table() {
    static std::vector<PronounDef> defs = [] {
        std::vector<PronounDef> init;
        PronounDef group;
        group.name     = "group";
        group.target   = PronounTarget::group;
        group.card     = Card::many;
        group.compare  = "none";    // 无序：写不出顺序就不承诺顺序（不排，账上原样）
        // 组可以穿块：块外绑的组，块里照样用（docs/GRAMMAR.md §3「可继承」）。
        // 一次绑定跨作用域是它的正常用法——"这一批先绑好，块里逐条用"。
        group.inherits = true;
        init.push_back(std::move(group));
        return init;
    }();
    return defs;
}

} // namespace

const PronounDef* findPronoun(const std::string& name) {
    for (const PronounDef& d : table()) {
        if (d.name == name) return &d;
    }
    return nullptr;
}

bool registerPronoun(const PronounDef& def) {
    if (def.name.empty()) return false;
    if (findPronoun(def.name)) return false;    // 一名一主
    table().push_back(def);
    return true;
}

const std::vector<PronounDef>& pronounTable() { return table(); }

int compareLexical(const std::string& a, const std::string& b) {
    if (a < b) return -1;
    if (b < a) return 1;
    return 0;
}

bool orderByCompare(const PronounDef& def, std::vector<std::string>& items) {
    // 四档：none 无序（不承诺，这里不排）/ default 不排、账上原样 /
    //       random 只留标记，装载期洗 / 模式名 走比较函数，编译期排一次、稳定
    if (def.compare == "none" || def.compare == "default") return false;
    if (def.compare == "random") return true;

    for (const CompareMode& m : def.modes) {
        if (m.name != def.compare || !m.fn) continue;
        // 0 表示不分先后：退回账上原样，stable_sort 正好就是这个意思
        std::stable_sort(items.begin(), items.end(),
                         [&m](const std::string& a, const std::string& b) { return m.fn(a, b) < 0; });
        return false;
    }
    return false;   // 名字不认识的话由编译段报（WM2014 的界线在表项，这里不重报）
}

PronounAccount& PronounAccounts::open(const std::string& name) {
    for (PronounAccount& a : list) {
        if (a.name == name) return a;
    }
    PronounAccount fresh;
    fresh.name = name;
    list.push_back(std::move(fresh));
    return list.back();
}

PronounAccount* PronounAccounts::find(const std::string& name) {
    for (PronounAccount& a : list) {
        if (a.name == name) return &a;
    }
    return nullptr;
}

const PronounAccount* PronounAccounts::find(const std::string& name) const {
    for (const PronounAccount& a : list) {
        if (a.name == name) return &a;
    }
    return nullptr;
}

bool PronounAccounts::boundOutside(const std::string& name, const std::string& access) const {
    for (const PronounAccounts* p = parent.get(); p != nullptr; p = p->parent.get()) {
        if (const PronounAccount* a = p->find(name)) {
            for (const PronounBind& b : a->items) {
                if (b.access == access) return true;
            }
        }
    }
    return false;
}

// 进块：开一层子账。只抄表项 `inherits` 为真的那些绑定，次序仍是账上原样。
// 抄一份而不是指着外层的账，是为了"子账里解绑不动块外那份"（docs/GRAMMAR.md §3「可继承」）。
std::shared_ptr<PronounAccounts> childScope(const PronounAccounts& parent) {
    auto child = std::make_shared<PronounAccounts>();
    child->parent = std::make_shared<PronounAccounts>(parent);
    child->parent->parent = parent.parent;      // 链往上接，不在这里复制整条链
    for (const PronounAccount& a : parent.list) {
        const PronounDef* def = findPronoun(a.name);
        if (!def || !def->inherits) continue;   // 没声明就不下沉：性质是声明出来的
        PronounAccount copy;
        copy.name  = a.name;
        copy.items = a.items;
        child->list.push_back(std::move(copy));
    }
    return child;
}

size_t PronounAccounts::unbindByPrefix(const std::string& prefix) {    size_t removed = 0;
    for (PronounAccount& a : list) {
        auto keep = std::remove_if(a.items.begin(), a.items.end(), [&](const PronounBind& b) {
            const bool hit = b.product == prefix ||
                             (b.product.size() > prefix.size() && b.product.compare(0, prefix.size(), prefix) == 0 &&
                              b.product[prefix.size()] == '.');
            if (hit) ++removed;
            return hit;
        });
        a.items.erase(keep, a.items.end());
    }
    return removed;
}

// 解绑（docs/GRAMMAR.md §3.4）：`unbindPronoun` 是**编译期动词**——它一个动作也不产，
// 只从绑定账上退掉。四档按宾语的精度来分：
//   `[名]`            全退
//   `[名, 号]`        退这一个
//   `[名, (a, b)]`    退这几个
//   `=> obj.comp`     所有代词里产物落在这一段上的全退（按前缀）
// 解绑不动次序：账上剩下的就是原来的相对次序，不重排。
void planUnbindPronoun(VerbCall& c) {
    if (!c.pronouns) return;

    if (c.stmt.objectIsPronoun) {
        const PronounRef& r = c.stmt.objectPronoun;
        if (r.name.empty()) return;             // 解析器已经报过
        const PronounDef* def = findPronoun(r.name);
        if (def) {
            for (const Arg& a : r.params) {
                bool known = false;
                for (const std::string& p : def->params) {
                    if (p == a.key) { known = true; break; }
                }
                if (!known) {
                    push(c.diags, Layer::wm, Level::error, 2073, r.line, r.col,
                         "the pronoun '" + r.name + "' has no property '" + a.key + "'");
                    return;
                }
            }
        }
        PronounAccount* acc = c.pronouns->find(r.name);
        if (!acc || acc->items.empty()) {
            // 外层有、这一族却没声明 inherits：改法在表项，不在补 `into`（与展开那边同一条规矩）
            bool outside = false;
            for (const std::string& a : r.accesses) {
                if (c.pronouns->boundOutside(r.name, a)) { outside = true; break; }
            }
            if (r.accesses.empty()) {
                for (const PronounAccounts* p = c.pronouns->parent.get(); p && !outside; p = p->parent.get()) {
                    if (p->find(r.name)) outside = true;
                }
            }
            if (outside && !(def && def->inherits)) {
                push(c.diags, Layer::wm, Level::error, 2086, r.line, r.col,
                     "'[" + r.name +
                         "]' is bound outside this scope, and '" + r.name +
                         "' does not declare 'inherits': the binding does not come into the block");
            } else {
                push(c.diags, Layer::wm, Level::error, 2076, r.line, r.col,
                     "nothing is bound to '[" + r.name + "]' here");
            }
            return;
        }
        if (r.accesses.empty()) {
            acc->items.clear();
            return;
        }
        for (const std::string& a : r.accesses) {
            bool found = false;
            auto keep = std::remove_if(acc->items.begin(), acc->items.end(),
                                       [&a, &found](const PronounBind& b) {
                                           if (b.access != a) return false;
                                           found = true;
                                           return true;
                                       });
            acc->items.erase(keep, acc->items.end());
            if (!found) {
                if (c.pronouns->boundOutside(r.name, a) && !(def && def->inherits)) {
                    push(c.diags, Layer::wm, Level::error, 2086, r.line, r.col,
                         "'[" + r.name + ", " + a +
                             "]' is bound outside this scope, and '" + r.name +
                             "' does not declare 'inherits': the binding does not come into the block");
                } else {
                    push(c.diags, Layer::wm, Level::error, 2076, r.line, r.col,
                         "nothing is bound to '[" + r.name + ", " + a + "]' here");
                }
            }
        }
        return;
    }

    if (c.stmt.hasObject && !c.stmt.objectPath.empty()) {
        std::string prefix;
        for (size_t i = 0; i < c.stmt.objectPath.size(); ++i) {
            if (i) prefix.push_back('.');
            prefix += c.stmt.objectPath[i];
        }
        if (c.pronouns->unbindByPrefix(prefix) == 0) {
            push(c.diags, Layer::wm, Level::error, 2076, c.stmt.line, c.stmt.col,
                 "nothing is bound to anything under '" + prefix + "'");
        }
        return;
    }

    push(c.diags, Layer::wm, Level::error, 2081, c.stmt.line, c.stmt.col,
         "'unbindPronoun' takes a pronoun ('[name, access]') or an object path");
}

} // namespace wm
