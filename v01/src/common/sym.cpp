#include "sym.h"

namespace wm {

const char* symKindText(SymKind k) {
    switch (k) {
    case SymKind::verb:      return "verb";
    case SymKind::handler:   return "handler";
    case SymKind::component: return "component";
    case SymKind::prefab:    return "prefab";
    case SymKind::modifier:  return "modifier";
    case SymKind::pronoun:   return "pronoun";
    case SymKind::func:      return "func";
    case SymKind::landmark:  return "landmark";
    }
    return "?";
}

const char* verbClassText(VerbClass c) {
    switch (c) {
    case VerbClass::spawn:  return "spawn";
    case VerbClass::action: return "action";
    case VerbClass::attach: return "attach";
    }
    return "?";
}

void SymTable::add(const Sym& s, std::vector<Diag>& diags) {
    if (const Sym* old = find(s.name, s.kind)) {
        push(diags, Layer::link, Level::error, 2001, 0, 0,
             "duplicate name '" + s.name + "' as " + symKindText(s.kind) +
             ": already provided by " + (old->owner.empty() ? std::string("kernel") : old->owner));
        return;
    }
    items_.push_back(s);
}

const Sym* SymTable::find(std::string_view name, SymKind kind) const {
    for (const Sym& s : items_) {
        if (s.kind == kind && s.name == name) return &s;
    }
    return nullptr;
}

const Sym* SymTable::findAny(std::string_view name) const {
    for (const Sym& s : items_) {
        if (s.name == name) return &s;
    }
    return nullptr;
}

namespace {

void put(SymTable& t, std::vector<Diag>& d, SymKind kind, const char* name,
         VerbClass vc = VerbClass::action) {
    Sym s;
    s.name   = name;
    s.kind   = kind;
    s.vclass = vc;
    s.owner  = "kernel";
    t.add(s, d);
}

} // namespace

SymTable kernelSymbols(std::vector<Diag>& diags) {
    SymTable t;

    // 界标：把"还没有时间"与"时间开始"切开（docs/GRAMMAR.md §5 末）
    put(t, diags, SymKind::landmark, "begin");

    // 动词三类：判据是"产不产出一条新动作"
    put(t, diags, SymKind::verb, "generateObject",  VerbClass::spawn);
    put(t, diags, SymKind::verb, "attachComponent", VerbClass::spawn);
    put(t, diags, SymKind::verb, "removeObject",    VerbClass::spawn);
    put(t, diags, SymKind::verb, "animate",         VerbClass::action);

    // 窗口的三件活：绑定 / 解绑 / 自建（COMPONENTS.md §2）。
    // 绑定与解绑到点就生效、不插值，但它们是**改变窗口状态**的动作，不是生成对象；
    // 自建窗口则是真的造出一个窗口，归生成。
    put(t, diags, SymKind::verb, "bindWindow",      VerbClass::action);
    put(t, diags, SymKind::verb, "unbindWindow",    VerbClass::action);
    put(t, diags, SymKind::verb, "selfGenerate",    VerbClass::spawn);

    // 组件（v0.1 只这四个；画面五件套定了不实现）
    put(t, diags, SymKind::component, "basicInfo");
    put(t, diags, SymKind::component, "transformer");
    put(t, diags, SymKind::component, "window");
    put(t, diags, SymKind::component, "clock");

    // 修饰词：只管"这一段怎么读"
    put(t, diags, SymKind::modifier, "clock");
    put(t, diags, SymKind::modifier, "reference");
    put(t, diags, SymKind::modifier, "transform");
    put(t, diags, SymKind::modifier, "indeVar");

    // 数学函数名：$…$ 里能直接调用（docs/GRAMMAR.md §8）
    const char* plain[] = {
        "sin", "cos", "tan", "asin", "acos", "atan",
        "sinh", "cosh", "tanh", "sqrt", "cbrt", "abs", "sign",
        "floor", "ceil", "round", "trunc", "exp", "log", "log2", "log10",
        "pow", "hypot", "atan2", "min", "max", "clamp",
    };
    for (const char* f : plain) put(t, diags, SymKind::func, f);

    // 缓动族：族名 + 方向，输入是进度、输出 0–1
    const char* families[] = { "sine", "quad", "cubic", "quart", "expo", "circ", "back", "elastic", "bounce" };
    const char* dirs[]     = { "in", "out", "inout" };
    for (const char* fam : families) {
        for (const char* dir : dirs) {
            std::string n = std::string(fam) + dir;
            put(t, diags, SymKind::func, n.c_str());
        }
    }
    put(t, diags, SymKind::func, "linear");

    return t;
}

} // namespace wm