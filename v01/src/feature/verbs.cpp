#include "verbs.h"

#include <string>

#include "emit.h"

namespace wm {

// feature/animate.cpp（这个动词的方案较长，单独一个文件；名字仍然只写在表里）
void planAnimate(VerbCall& c);
// feature/pronouns.cpp：`unbindPronoun` 不产动作，只从绑定账上退
void planUnbindPronoun(VerbCall& c);

namespace {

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


// bindWindow(时刻, "标题", fuzzy:true?) => obj.window
// 先把标题与匹配方式写下去，最后把 ifBind 置真——顺序定了，
// 播放器翻转时读到的是齐的一组值（不要求原子性，只要这一刻之后才看到真）
void planBindWindow(VerbCall& c) {
    const Arg* title = c.positional.size() >= 2 ? c.positional[1] : nullptr;
    if (!title || title->value.kind != VKind::str) {
        push(c.diags, Layer::wm, Level::error, 2066, c.stmt.line, c.stmt.col,
             "bindWindow needs a title: bindWindow(500ms, \"窗口标题\")");
        return;
    }
    bool fuzzy = false;
    for (const Arg* a : c.named) {
        if (a->key == "fuzzy") {
            if (!asBool(a->value, fuzzy)) {
                push(c.diags, Layer::wm, Level::error, 2068, a->value.line, a->value.col,
                     "'fuzzy' is true or false");
                return;
            }
        } else {
            push(c.diags, Layer::wm, Level::error, 2066, a->value.line, a->value.col,
                 "'" + c.stmt.head + "' does not take '" + a->key + "'");
        }
    }
    const std::string base = c.object + "." + c.component + ".";
    emitSet(c.prog, c.at, base + "targetTitle", textVal(title->value.text), c.stmt);
    emitSet(c.prog, c.at, base + "ifFuzzy", boolVal(fuzzy), c.stmt);
    emitSet(c.prog, c.at, base + "ifBind", boolVal(true), c.stmt);
}

// unbindWindow(时刻) => obj.window
void planUnbindWindow(VerbCall& c) {
    for (const Arg* a : c.named) {
        push(c.diags, Layer::wm, Level::error, 2066, a->value.line, a->value.col,
             "'" + c.stmt.head + "' does not take '" + a->key + "'");
    }
    emitSet(c.prog, c.at, c.object + "." + c.component + ".ifBind", boolVal(false), c.stmt);
}

// selfGenerate(时刻) => obj.window：真造一个窗口，这是一条 spawn 事件
void planSelfGenerate(VerbCall& c) {
    for (const Arg* a : c.named) {
        push(c.diags, Layer::wm, Level::error, 2066, a->value.line, a->value.col,
             "'" + c.stmt.head + "' does not take '" + a->key + "'");
    }
    emitSpawn(c.prog, c.at, c.object, c.stmt);
}

} // namespace

// 这张表就是"动作动词"的名册：加一个动词就加一行。
// 每个方案做的都是**归约**：把一句人话（动词）折成若干条程序要做的动作。
// 折几条不限（bindWindow 三条 set，selfGenerate 一条 spawn，animate 一条 track），
// 但只能是 buffer.h 里那三种动作——新动作种类意味着改 `.wmb`（docs/WMB.md §0.1）。
// 第二列说宾语几段，第三列说它要哪个组件（解析器照这个检查宾语，自己不认识任何组件名），
// 第四列说前几个位置参数是时刻。
const VerbPlanDef kVerbPlans[] = {
    {"bindWindow",   VerbTarget::component, "window", 1, planBindWindow},
    {"unbindWindow", VerbTarget::component, "window", 1, planUnbindWindow},
    {"selfGenerate", VerbTarget::component, "window", 1, planSelfGenerate},
    {"animate",      VerbTarget::member,    nullptr,  2, planAnimate},
    // 编译期动词：不要宾语、不产动作，只把代词账上的绑定退掉（docs/GRAMMAR.md §3.4）
    {"unbindPronoun", VerbTarget::none,     nullptr,  0, planUnbindPronoun},
};

const VerbPlanDef* findVerbPlan(std::string_view head) {
    for (const VerbPlanDef& e : kVerbPlans) {
        if (head == e.name) return &e;
    }
    return nullptr;
}

} // namespace wm
