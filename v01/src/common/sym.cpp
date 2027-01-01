#include "sym.h"

#include "modifier.h"
#include "pronouns.h"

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

int SymTable::arityOf(std::string_view name) const {
    if (const Sym* s = find(name, SymKind::func)) return s->arity;
    return -1;
}

namespace {

void put(SymTable& t, std::vector<Diag>& d, SymKind kind, const char* name,
         VerbClass vc = VerbClass::action, int arity = -1) {
    Sym s;
    s.name   = name;
    s.kind   = kind;
    s.vclass = vc;
    s.arity  = arity;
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
    // 编译期动词：不产动作，只动代词账（docs/GRAMMAR.md §3.4）
    put(t, diags, SymKind::verb, "unbindPronoun",   VerbClass::action);

    // 资源（docs/PREPROCESSOR.md §3.0）：一条登记 `#define` 归链接层，
    // 内容由生成函数造（`createPrefab`），造对象时用 `usePrefab` 贴上去。
    // 两个都是"造东西"的动词，归生成那一类。
    put(t, diags, SymKind::verb, "createPrefab",    VerbClass::spawn);
    put(t, diags, SymKind::verb, "usePrefab",       VerbClass::spawn);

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

    // 修饰词：名字来自修饰词表（feature/modifier.cpp）。解析器按表问"改不改结果 / 挂没挂代理"，
    // 一个名字也不认识（docs/LINKER.md §5.6）
    for (const ModifierDef& m : modifierTable()) {
        put(t, diags, SymKind::modifier, m.name.c_str());
    }

    // 代词：名字来自代词表（feature/pronouns.cpp）。链接器只管"这个名字能不能用"，
    // 一族代词装几个、要不要顺序是表项自己的事（docs/LINKER.md §5.7）
    for (const PronounDef& p : pronounTable()) {
        put(t, diags, SymKind::pronoun, p.name.c_str());
    }

    // 数学函数名：$…$ 里能直接调用（docs/GRAMMAR.md §8）。
    // 参数个数跟名字一起登记：解析器只问"这个函数要几个参数"，自己不认识任何一个名字。
    struct Fn { const char* name; int arity; };
    const Fn plain[] = {
        {"sin", 1}, {"cos", 1}, {"tan", 1}, {"asin", 1}, {"acos", 1}, {"atan", 1},
        {"sinh", 1}, {"cosh", 1}, {"tanh", 1}, {"sqrt", 1}, {"cbrt", 1}, {"abs", 1}, {"sign", 1},
        {"floor", 1}, {"ceil", 1}, {"round", 1}, {"trunc", 1}, {"exp", 1}, {"log", 1},
        {"log2", 1}, {"log10", 1},
        {"pow", 2}, {"hypot", 2}, {"atan2", 2}, {"min", 2}, {"max", 2},
        {"clamp", 3},
    };
    for (const Fn& f : plain) put(t, diags, SymKind::func, f.name, VerbClass::action, f.arity);

    // 缓动族：族名 + 方向，输入是进度、输出 0–1（一个参数）
    const char* families[] = { "sine", "quad", "cubic", "quart", "expo", "circ", "back", "elastic", "bounce" };
    const char* dirs[]     = { "in", "out", "inout" };
    for (const char* fam : families) {
        for (const char* dir : dirs) {
            std::string n = std::string(fam) + dir;
            put(t, diags, SymKind::func, n.c_str(), VerbClass::action, 1);
        }
    }
    put(t, diags, SymKind::func, "linear", VerbClass::action, 1);

    return t;
}

} // namespace wm