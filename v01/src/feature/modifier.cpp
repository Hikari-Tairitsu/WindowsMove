#include "modifier.h"

#include <string>

#include "timeunit.h"

namespace wm {

namespace {

// 表只建一次；用 new 建，销毁次序不关我们的事（代词表也是这么办的）
std::vector<ModifierDef>& table() {
    static std::vector<ModifierDef>* t = nullptr;
    if (t == nullptr) {
        t = new std::vector<ModifierDef>();

        // 内核四件（docs/COMPILER.md §10.1）。它们都还没有代理：
        // clock 是真的改结果（这一段按哪个对象上的 clock 解释时刻，编译期直接读值，见 compile.cpp），
        // 其余三件语义在 v0.1 没落地——登记了，编译期不动结果，编译器据此报 WM3015。
        //
        // scope 四件都是 `both`：写在一句上、写在一块上都接受（`<clock:…> { … }` 就是块头的例子）。
        // 这份"哪儿都行"是内核自己的登记，不是 scope 这一栏没有判据——插件登记成 `statement` /
        // `block` 就会按表被拦（LNK2008）。
        ModifierDef clock;
        clock.name     = "clock";
        clock.inherits = true;      // 块前的 <clock:…> 下沉进块（COMPILER.md §2.4）
        clock.scope    = "both";
        clock.value    = ModValue::ref;   // 只收一个对象名：时间基准从那个对象身上取
        t->push_back(clock);

        ModifierDef reference;
        reference.name  = "reference";
        reference.scope = "both";
        reference.value = ModValue::ref;  // 相对谁解
        t->push_back(reference);

        ModifierDef transform;
        transform.name  = "transform";
        transform.scope = "both";
        transform.value = ModValue::pair; // (源, 目标) 两个对象；`world` 是保留名
        t->push_back(transform);

        ModifierDef indeVar;
        indeVar.name  = "indeVar";
        indeVar.scope = "both";
        indeVar.value = ModValue::raw;    // 值是一张 `名字:宾语` 的表，这一版不判形状
        t->push_back(indeVar);
    }
    return *t;
}

} // namespace

const ModifierDef* findModifier(const std::string& name) {
    for (const ModifierDef& m : table()) {
        if (m.name == name) return &m;
    }
    return nullptr;
}

bool registerModifier(const ModifierDef& def) {
    if (def.name.empty()) return false;
    if (findModifier(def.name) != nullptr) return false;   // 重名交给符号表报 LNK2001
    table().push_back(def);
    return true;
}

const std::vector<ModifierDef>& modifierTable() { return table(); }

bool modifierAffectsCompile(const std::string& name) {
    // 挂了代理就一定改结果（它自己往缓冲区写动作）；
    // 时间基准那一个没有代理，但编译期真读它的值来换算时刻。
    const ModifierDef* def = findModifier(name);
    if (def != nullptr && (def->read != nullptr || def->before != nullptr || def->after != nullptr)) {
        return true;
    }
    return isTimeBasisComponent(name);
}

bool modifierValueRequired(const ModifierDef& def) {
    return def.value != ModValue::none && def.value != ModValue::raw;
}

const char* valueKindText(ModValue v) {
    switch (v) {
    case ModValue::none:     return "the name alone, with no value after ':'";
    case ModValue::scalar:   return "one number, one word, or one string";
    case ModValue::enumName: return "one of the words this modifier knows";
    case ModValue::text:     return "one word or one string";
    case ModValue::ref:      return "one name";
    case ModValue::pair:     return "two names, written '(a, b)'";
    case ModValue::raw:      return "anything";
    }
    return "anything";
}

bool modifierValueFits(const ModifierDef& def, const Value& v, std::string& why) {
    switch (def.value) {
    case ModValue::raw:
        return true;
    case ModValue::none:
        why = "it takes no value";
        return false;
    case ModValue::scalar:
        if (v.kind == VKind::number || v.kind == VKind::ident || v.kind == VKind::str) return true;
        why = "it takes one number, one word, or one string";
        return false;
    case ModValue::text:
        if (v.kind == VKind::ident || v.kind == VKind::str) return true;
        why = "it takes one word or one string";
        return false;
    case ModValue::enumName:
        if (v.kind == VKind::ident) {
            for (const std::string& item : def.enumItems) {
                if (item == v.text) return true;
            }
            why = "'" + v.text + "' is not one of the values this modifier knows";
            return false;
        }
        why = "it takes one of the words this modifier knows";
        return false;
    case ModValue::ref:
        if (v.kind == VKind::ident) return true;
        why = "it takes one name";
        return false;
    case ModValue::pair:
        if (v.kind == VKind::tuple && v.items.size() == 2) return true;
        why = "it takes two names, written '(a, b)'";
        return false;
    }
    return true;
}

} // namespace wm
