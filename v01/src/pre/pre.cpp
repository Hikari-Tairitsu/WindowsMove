#include "pre.h"

#include <functional>
#include <utility>

#include "buffer.h"
#include "comp.h"
#include "defaults.h"
#include "link.h"      // 资源类型表：缺的那一句生成函数叫什么
#include "modifier.h"

namespace wm {

const ObjectDef* World::find(std::string_view name) const {
    for (const ObjectDef& o : objects) {
        if (o.name == name) return &o;
    }
    return nullptr;
}

ObjectDef* World::find(std::string_view name) {
    for (ObjectDef& o : objects) {
        if (o.name == name) return &o;
    }
    return nullptr;
}

void splitQualified(std::string_view full, std::string& scope, std::string& shortName) {
    scope.clear();
    const size_t at = full.find("::");
    if (at == std::string_view::npos) {
        shortName.assign(full);
        return;
    }
    scope.assign(full.substr(0, at));
    shortName.assign(full.substr(at + 2));
}

ResourceDecl* World::findDecl(std::string_view kind, std::string_view fullName) {
    for (ResourceDecl& d : declared) {
        std::string scope, shortName;
        splitQualified(fullName, scope, shortName);
        if (scope.empty()) scope = unit;    // 短名按本单元算（LINKER.md §4）
        if (d.kind == kind && d.name == shortName && d.scope == scope) return &d;
    }
    return nullptr;
}

const ResourceDecl* World::findDecl(std::string_view kind, std::string_view fullName) const {
    return const_cast<World*>(this)->findDecl(kind, fullName);
}

const PrefabDef* World::findPrefab(std::string_view fullName) const {
    std::string scope, shortName;
    splitQualified(fullName, scope, shortName);
    if (scope.empty()) scope = unit;
    for (const PrefabDef& p : prefabs) {
        if (p.name == shortName && p.scope == scope) return &p;
    }
    return nullptr;
}


namespace {

// 一个值是不是"一个名字"（组件名、对象名都这么取）
const std::string* asName(const Value& v) {
    if (v.kind == VKind::ident) return &v.text;
    return nullptr;
}

void walkAll(const std::vector<Stmt>& stmts, const std::function<void(const Stmt&)>& fn);

} // namespace

namespace {

void walkAll(const std::vector<Stmt>& stmts, const std::function<void(const Stmt&)>& fn) {
    for (const Stmt& s : stmts) {
        fn(s);
        if (s.block) walkAll(s.block->body, fn);
    }
}

} // namespace

void scanLandmarks(const std::vector<Stmt>& stmts, World& world, std::vector<Diag>& diags) {
    for (const Stmt& s : stmts) {
        if (!s.hasHead || s.head != "begin") continue;
        ++world.beginCount;
        if (world.beginCount > 1) {
            push(diags, Layer::wm, Level::error, 2002, s.line, s.col,
                 "there can be exactly one 'begin' in a chart");
        }
    }
}

void buildInitialValues(const World& world, Program& prog) {
    prog.objects = world.objects;
    prog.seedSource = world.seedSource;   // 约定区定的名字随静态区走；种子值不在这里
    for (const ObjectDef& o : world.objects) {
        std::vector<InitEntry> vals = initialValues(o);
        for (InitEntry& e : vals) prog.inits.push_back(std::move(e));
    }
}

namespace {

// attachComponent(组件名, 键:值…) —— 参数键要在组件的 params / members 里
void attachOne(const Stmt& s, ObjectDef& obj, const SymTable& sym, std::vector<Diag>& diags) {
    if (s.args.empty()) {
        push(diags, Layer::wm, Level::error, 2005, s.line, s.col,
             "attachComponent needs a component name as its first argument");
        return;
    }
    const std::string* compName = asName(s.args[0].value);
    if (!compName) {
        push(diags, Layer::wm, Level::error, 2005, s.line, s.col,
             "the first argument of attachComponent must be a component name");
        return;
    }
    const ComponentSchema* schema = findComponent(*compName);
    if (!schema) {
        push(diags, Layer::link, Level::error, 2003, s.line, s.col,
             "unknown component '" + *compName + "'");
        return;
    }
    (void)sym; // 组件是否"可用"由符号表说；v0.1 里组件表就是符号表的子集
    if (!schema->attachable) {
        push(diags, Layer::pre, Level::error, 2010, s.line, s.col,
             "'" + *compName + "' cannot be attached: every object has it already");
        return;
    }
    // 同一个组件挂第二次不是错：块里取并集，同键后覆盖前（docs/PREPROCESSOR.md §3.0）。
    // 组件名单只留一份，值按键覆盖——这样预制件贴过来之后再点一两个值才是"改写"。
    if (!hasComponent(obj, *compName)) obj.components.push_back(*compName);

    for (size_t i = 1; i < s.args.size(); ++i) {
        const Arg& a = s.args[i];
        if (a.key.empty()) {
            push(diags, Layer::wm, Level::error, 2006, a.value.line, a.value.col,
                 "arguments of attachComponent after the component name must be key:value");
            continue;
        }
        const Field* f = findField(schema->params, a.key);
        if (!f) f = findField(schema->members, a.key);
        if (!f) {
            push(diags, Layer::pre, Level::error, 2003, a.value.line, a.value.col,
                 "no such parameter '" + a.key + "' on component '" + *compName + "'");
            continue;
        }
        // 座标这类结构用元组给：个数不能超过声明
        if (!f->fields.empty() && (a.value.kind == VKind::tuple || a.value.kind == VKind::params)) {
            if (a.value.items.size() > f->fields.size()) {
                push(diags, Layer::wm, Level::error, 2007, a.value.line, a.value.col,
                     "'" + a.key + "' takes " + std::to_string(f->fields.size()) +
                         " value(s), got " + std::to_string(a.value.items.size()));
            }
        }
        // 记下来当"初值"：键按 组件.名字 存全，编译期查 clock.unit 这类才找得到。
        // 同键后写的赢（`init()` 取第一条，所以就地改，不往后追加）。
        const std::string full = *compName + "." + a.key;
        bool covered = false;
        for (InitVal& old : obj.inits) {
            if (old.key == full) { old.value = a.value; covered = true; break; }
        }
        if (!covered) obj.inits.push_back(InitVal{full, a.value});
    }
}

// 把一个预制件的内容抄到对象上（docs/PREPROCESSOR.md §3.0：复制，不是实例）。
// 组件缺哪个补哪个，值按键覆盖——目标对象自己写过的值不会丢。
void applyPrefab(const Stmt& s, ObjectDef& obj, const World& world, std::vector<Diag>& diags) {
    if (s.args.empty() || s.args[0].value.kind != VKind::ident) {
        push(diags, Layer::wm, Level::error, 2008, s.line, s.col,
             "usePrefab needs a prefab name");
        return;
    }
    const std::string full = s.args[0].value.text;
    const PrefabDef* p = world.findPrefab(full);
    if (!p) {
        push(diags, Layer::link, Level::error, 2010, s.args[0].value.line, s.args[0].value.col,
             "no such prefab '" + full + "'");
        return;
    }
    // v0.1 没有任何预制件声明参数白名单（`#define` 不写内容），所以带键就是错
    if (s.args.size() > 1) {
        push(diags, Layer::wm, Level::error, 2066, s.args[1].value.line, s.args[1].value.col,
             "'usePrefab' takes a prefab name only: no prefab declares a parameter whitelist in v0.1");
    }
    for (const PrefabComp& c : p->comps) {
        if (!hasComponent(obj, c.component)) obj.components.push_back(c.component);
        for (const InitVal& iv : c.inits) {
            bool covered = false;
            for (InitVal& old : obj.inits) {
                if (old.key == iv.key) { old.value = iv.value; covered = true; break; }
            }
            if (!covered) obj.inits.push_back(iv);
        }
    }
}

// createPrefab(名) { attachComponent(…) … } —— 造一份预制件的内容。
// 块里的写法与 generateObject 一样，只是挂在一张"临时对象"上，最后按组件拆成模板。
void buildPrefab(const Stmt& s, World& world, const SymTable& sym, std::vector<Diag>& diags) {
    if (s.args.empty() || s.args[0].value.kind != VKind::ident) {
        push(diags, Layer::wm, Level::error, 2008, s.line, s.col,
             "createPrefab needs a prefab name");
        return;
    }
    std::string scope, shortName;
    splitQualified(s.args[0].value.text, scope, shortName);
    if (scope.empty()) scope = world.unit;
    const std::string full = scope.empty() ? shortName : scope + "::" + shortName;
    if (world.findPrefab(full)) {
        push(diags, Layer::pre, Level::error, 2001, s.line, s.col,
             "prefab '" + full + "' already exists; two prefabs may not share a name");
        return;
    }

    // 临时对象只为收集组件与初值，不进对象表、不发编号
    ObjectDef tmp;
    tmp.name = full;
    if (s.block) {
        for (const Stmt& child : s.block->body) {
            if (!child.hasHead) {
                push(diags, Layer::wm, Level::error, 2009, child.line, child.col,
                     "only verbs may appear directly inside createPrefab");
                continue;
            }
            if (child.head == "attachComponent") {
                attachOne(child, tmp, sym, diags);
            } else {
                push(diags, Layer::wm, Level::error, 2009, child.line, child.col,
                     "'" + child.head + "' cannot appear directly inside createPrefab");
            }
        }
    }

    PrefabDef p;
    p.name  = shortName;
    p.scope = scope;
    p.line  = s.line;
    p.col   = s.col;
    for (const std::string& comp : tmp.components) {
        PrefabComp c;
        c.component = comp;
        const std::string prefix = comp + ".";
        for (const InitVal& iv : tmp.inits) {
            if (iv.key.rfind(prefix, 0) == 0) c.inits.push_back(iv);
        }
        p.comps.push_back(std::move(c));
    }
    world.prefabs.push_back(std::move(p));

    // 表里要是有这一条，就记成"已造"——两向校对（auditResources）靠它
    if (ResourceDecl* d = world.findDecl("prefab", full)) d->created = true;
}

} // namespace

void buildObjects(const std::vector<Stmt>& stmts, World& world, const SymTable& sym,
                  std::vector<Diag>& diags) {
    bool afterBegin = false;

    for (const Stmt& s : stmts) {
        if (s.hasHead && s.head == "begin") {
            afterBegin = true;
            continue;
        }
        if (s.hasHead && s.head.rfind('#', 0) == 0) continue;
        if (afterBegin) continue;   // 谱面段的对象由"有时刻的生成"造，第二批先不造

        if (s.hasHead && s.head == "generateObject") {
            if (s.args.empty()) {
                push(diags, Layer::wm, Level::error, 2008, s.line, s.col,
                     "generateObject needs an object name");
                continue;
            }
            const std::string* name = asName(s.args[0].value);
            if (!name) {
                push(diags, Layer::wm, Level::error, 2008, s.line, s.col,
                     "the first argument of generateObject must be an object name");
                continue;
            }
            if (world.find(*name)) {
                push(diags, Layer::pre, Level::error, 2001, s.line, s.col,
                     "object '" + *name + "' already exists; two objects may not share a name");
                continue;
            }
            ObjectDef obj;
            obj.name = *name;
            obj.id   = world.nextId++;
            obj.line = s.line;
            obj.col  = s.col;
            world.objects.push_back(std::move(obj));
            ObjectDef* live = world.find(*name);

            if (s.block) {
                for (const Stmt& child : s.block->body) {
                    if (!child.hasHead) {
                        push(diags, Layer::wm, Level::error, 2009, child.line, child.col,
                             "only verbs may appear directly inside generateObject");
                        continue;
                    }
                    if (child.head == "attachComponent") {
                        attachOne(child, *live, sym, diags);
                    } else if (child.head == "usePrefab") {
                        // 用预制件的唯一方式就在这儿：造对象的时候贴上去
                        applyPrefab(child, *live, world, diags);
                    } else {
                        push(diags, Layer::wm, Level::error, 2009, child.line, child.col,
                             "'" + child.head + "' cannot appear directly inside generateObject");
                    }
                }
            }
            continue;
        }

        if (s.hasHead && s.head == "createPrefab") {
            buildPrefab(s, world, sym, diags);
            continue;
        }

        if (s.hasHead && s.head == "attachComponent") {
            // 不在 generateObject 块里，就得用宾语指出对象
            if (!s.hasObject) {
                push(diags, Layer::wm, Level::error, 2004, s.line, s.col,
                     "attachComponent outside generateObject needs '=> object'");
                continue;
            }
            ObjectDef* obj = world.find(s.objectPath[0]);
            if (!obj) {
                push(diags, Layer::pre, Level::error, 2011, s.line, s.col,
                     "no such object '" + s.objectPath[0] + "'");
                continue;
            }
            attachOne(s, *obj, sym, diags);
            continue;
        }

        if (s.hasHead && s.head == "removeObject") continue; // 第二批不落地销毁
    }
}

void auditResources(World& world, std::vector<Diag>& diags) {
    // 反向：表里写了、内容里没造 —— 说得出却拿不到，是错（docs/LINKER.md §5.10）
    for (const ResourceDecl& d : world.declared) {
        if (d.created) continue;
        const std::string full = d.scope.empty() ? d.name : d.scope + "::" + d.name;
        // 生成动词的名字从资源类型表里取：类型是自己声明的，别人的类型别人知道动词叫什么
        const ResourceKindDef* rk = findResourceKind(d.kind);
        const std::string what = (rk && rk->generator && *rk->generator)
                                     ? std::string("a '") + d.kind + "' needs a '" + rk->generator + "'"
                                     : std::string("a '") + d.kind + "' needs its generator";
        push(diags, Layer::pre, Level::error, 3013, d.line, d.col,
             "'" + full + "' is declared but nothing creates it: " + what);
    }
    // 正向：内容造了、表里没写 —— 收下，但说出来（等级是警告，内容照收）
    for (const PrefabDef& p : world.prefabs) {
        const std::string full = p.scope.empty() ? p.name : p.scope + "::" + p.name;
        if (!world.findDecl("prefab", full)) {
            push(diags, Layer::link, Level::warn, 3004, p.line, p.col,
                 "prefab '" + full + "' is created but not declared: "
                 "add '#define prefab " + p.name + "'");
        }
        // 一份内容总得有组件：空的内容等于没内容（LINKER.md §5.5 表项 = 组件 + 参数）
        if (p.comps.empty()) {
            push(diags, Layer::link, Level::error, 2012, p.line, p.col,
                 "prefab '" + full + "' has no components: a prefab is components and the values they are given");
        }
    }
}

namespace {

const Field* resolveMemberPath(const ComponentSchema& schema, const std::vector<std::string>& path,
                               size_t from, std::vector<Diag>& diags, const Stmt& s,
                               bool isAssignTarget) {
    const std::vector<Field>* list = &schema.members;
    const Field* f = nullptr;
    for (size_t i = from; i < path.size(); ++i) {
        f = findField(*list, path[i]);
        if (!f) {
            push(diags, Layer::wm, Level::error, 2011, s.line, s.col,
                 "no such member '" + path[i] + "' in component '" + schema.name + "'");
            return nullptr;
        }
        if (i + 1 < path.size()) list = &f->fields;
    }
    if (f && isAssignTarget && f->isConst) {
        push(diags, Layer::wm, Level::error, 2012, s.line, s.col,
             "'" + schema.name + "." + f->name + "' is const: it cannot be read as an assignment target");
        return nullptr;
    }
    return f;
}

void checkObjectPath(const Stmt& s, World& world, std::vector<Diag>& diags, bool isAssignTarget,
                     bool nested) {
    // 宾语位上是个代词：第一段要等编译期展开才知道是谁（`[obj, o1].transformer.position.x`
    // 里的 `obj`、`o1` 在这一层查不出来）。代词那一截归编译段，后面接的段也跟着它一起过
    //（docs/GRAMMAR.md §3「代词后面接成员段」）
    if (s.objectIsPronoun) return;
    if (!s.hasObject || s.objectPath.empty()) return;

    const ObjectDef* obj = world.find(s.objectPath[0]);
    if (!obj) {
        // 第一段没落在对象上 = 残缺宾语（`transformer.angle`、`.position`）。
        // 块里允许，缺的那一截等块读完由编译段补（补不成报 WM2070，GRAMMAR §2）；
        // 块外就是错——不完整，不是"找不到"。
        if (nested) return;
        push(diags, Layer::pre, Level::error, 2011, s.line, s.col,
             "no such object '" + s.objectPath[0] + "'");
        return;
    }
    if (s.objectPath.size() == 1) return;

    const std::string& compName = s.objectPath[1];
    const ComponentSchema* schema = findComponent(compName);
    if (!schema) {
        push(diags, Layer::wm, Level::error, 2010, s.line, s.col,
             "no such component '" + compName + "' in the path");
        return;
    }
    if (!hasComponent(*obj, compName)) {
        push(diags, Layer::pre, Level::error, 2013, s.line, s.col,
             "object '" + obj->name + "' has no component '" + compName + "'");
        return;
    }
    if (s.objectPath.size() == 2) return;   // 指到组件整体，可以
    resolveMemberPath(*schema, s.objectPath, 2, diags, s, isAssignTarget);
}

} // namespace

void checkNames(const std::vector<Stmt>& stmts, World& world, const SymTable& sym,
                std::vector<Diag>& diags) {
    // nested = 这条语句在某个块里（块里的残缺宾语可以补，块外不行）
    std::function<void(const std::vector<Stmt>&, bool)> walk = [&](const std::vector<Stmt>& list,
                                                                  bool nested) {
      for (const Stmt& s : list) {
        // 赋值语句没有 head（它以路径开头），但宾语照样要查
        if (s.hasHead && s.head.rfind('#', 0) != 0 && s.head != "begin") {
            const Sym* v = sym.find(s.head, SymKind::verb);
            const Sym* h = sym.find(s.head, SymKind::handler);
            if (!v && !h) {
                push(diags, Layer::link, Level::error, 2010, s.line, s.col,
                     "unknown name '" + s.head + "'");
            }
        }

        for (const Modifier& m : s.mods) {
            if (!sym.find(m.name, SymKind::modifier)) {
                push(diags, Layer::link, Level::error, 2011, m.line, m.col,
                     "unknown modifier '<" + m.name + ">'");
                continue;
            }
            // scope 按表判（docs/COMPILER.md §2.4）：名字有了，还得管得到这个位置。
            // `both` 两处都接受；内核四件都是 `both`，这一栏是给插件登记的修饰词留的判据。
            const ModifierDef* def = findModifier(m.name);
            if (def == nullptr) continue;
            if (def->scope == "block" && !s.block) {
                push(diags, Layer::link, Level::error, 2008, m.line, m.col,
                     "'<" + m.name + ">' applies to a whole block, not to one statement");
            } else if (def->scope == "statement" && s.block) {
                push(diags, Layer::link, Level::error, 2008, m.line, m.col,
                     "'<" + m.name + ">' applies to one statement, not to a block");
            }
            // 值域按表判（docs/LINKER.md §5.6 的 `value` 一栏）：只判形状。
            // "这个名字存不存在"归预处理后面的步骤与编译期（PRE2011 / PRE2013），不在这里。
            std::string why;
            if (!m.hasValue) {
                if (modifierValueRequired(*def)) {
                    push(diags, Layer::link, Level::error, 2015, m.line, m.col,
                         "'<" + m.name + ">' needs a value: " + valueKindText(def->value));
                }
            } else if (!modifierValueFits(*def, m.value, why)) {
                push(diags, Layer::link, Level::error, 2015, m.line, m.col,
                     "'<" + m.name + ">' cannot take this value: " + why);
            }
        }

        // 赋值的目标是 const 就不能写；宾语同理只读不写
        checkObjectPath(s, world, diags, s.isAssign, nested);
        if (s.block) walk(s.block->body, true);
      }
    };
    walk(stmts, false);
}

} // namespace wm