#include "defaults.h"

#include <string>

namespace wm {

namespace {

enum class Shape { num, boo, text };

// 一条叶子：谱面在 attachComponent 里写的是 source（可能是元组），
// 展开成 path 这一个叶子；index >= 0 表示它是元组里的第 index 个。
struct Leaf {
    const char* comp;
    const char* source;
    const char* path;
    int         index;
    Shape       shape;
    double      num;
    bool        boo;
    const char* text;
};

// 表就是 docs/COMPONENTS.md §1–§2 的参数表，一条叶子一行。
// 顺序=输出顺序：先 transformer、后 window；元组按参数表里的书写顺序。
const Leaf kLeaves[] = {
    {"transformer", "position",      "position.x",      0, Shape::num, 0.0,   false, nullptr},
    {"transformer", "position",      "position.y",      1, Shape::num, 0.0,   false, nullptr},
    {"transformer", "position",      "position.z",      2, Shape::num, 0.0,   false, nullptr},

    {"window",      "size",          "size.height",     0, Shape::num, 480.0, false, nullptr},
    {"window",      "size",          "size.width",      1, Shape::num, 640.0, false, nullptr},
    {"window",      "displayOffset", "displayOffset.x", 0, Shape::num, 0.0,   false, nullptr},
    {"window",      "displayOffset", "displayOffset.y", 1, Shape::num, 0.0,   false, nullptr},
    {"window",      "displayOffset", "displayOffset.z", 2, Shape::num, 0.0,   false, nullptr},
    {"window",      "ifBind",        "ifBind",         -1, Shape::boo,  0.0,   false, nullptr},
    {"window",      "targetTitle",   "targetTitle",    -1, Shape::text, 0.0,   false, ""},
    {"window",      "ifFuzzy",       "ifFuzzy",        -1, Shape::boo,  0.0,   false, nullptr},
    {"window",      "ifShow",        "ifShow",         -1, Shape::boo,  0.0,   true,  nullptr},
};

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

} // namespace

std::vector<InitEntry> initialValues(const ObjectDef& obj) {
    std::vector<InitEntry> out;
    for (const Leaf& l : kLeaves) {
        if (!hasComponent(obj, l.comp)) continue;

        InitEntry e;
        e.path = obj.name + "." + l.comp + "." + l.path;
        switch (l.shape) {
        case Shape::num:  e.value = numVal(l.num); break;
        case Shape::boo:  e.value = boolVal(l.boo); break;
        case Shape::text: e.value = textVal(l.text ? l.text : ""); break;
        }

        if (const Value* v = obj.init(l.comp, l.source)) {
            if (l.index >= 0) {
                // 元组成员：谱面按参数表的顺序给
                const size_t idx = static_cast<size_t>(l.index);
                if ((v->kind == VKind::tuple || v->kind == VKind::params) &&
                    idx < v->items.size() && v->items[idx].kind == VKind::number) {
                    e.value = numVal(v->items[idx].num);
                    e.fromChart = true;
                }
            } else {
                switch (l.shape) {
                case Shape::num:
                    if (v->kind == VKind::number) { e.value = numVal(v->num); e.fromChart = true; }
                    break;
                case Shape::boo: {
                    bool b = l.boo;
                    if (asBool(*v, b)) { e.value = boolVal(b); e.fromChart = true; }
                    break;
                }
                case Shape::text:
                    if (v->kind == VKind::str) { e.value = textVal(v->text); e.fromChart = true; }
                    break;
                }
            }
        }
        out.push_back(std::move(e));
    }
    return out;
}

} // namespace wm
