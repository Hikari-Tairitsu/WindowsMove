#include "pre.h"

#include <functional>
#include <utility>

#include "comp.h"
#include "seeds.h"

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

void scanDirectives(const std::vector<Stmt>& stmts, World& world, std::vector<Diag>& diags) {
    // 指令区：指令必须都写在任何语句之前。第一条非指令语句就是它的右边界，
    // 之后再出现 `#…` 就是位置错（PRE2005）——不静默收下。
    bool pastHeader = false;
    for (const Stmt& s : stmts) {
        if (!s.hasHead) { pastHeader = true; continue; }

        if (s.head.rfind('#', 0) == 0) {
            if (pastHeader) {
                push(diags, Layer::pre, Level::error, 2005, s.line, s.col,
                     "'" + s.head + "' belongs to the directive area: it must stand before any statement");
            }
            if (s.head == "#lang") {
                // v0.1 只有语言版本 1；写别的（或没写）就是认不出
                const Value* v = s.args.empty() ? nullptr : &s.args[0].value;
                if (!v || v->kind != VKind::number || v->num != 1.0) {
                    push(diags, Layer::pre, Level::error, 2006, s.line, s.col,
                         "'#lang 1': this build reads language version 1 only");
                }
                continue;
            }
            if (s.head == "#module") {
                if (!s.args.empty()) {
                    if (const std::string* n = asName(s.args[0].value)) world.unit = *n;
                }
                continue;
            }
            if (s.head == "#randseed") {
                // 谱面只说"种子怎么来"，不给数值（docs/LINKER.md §5.11）
                const std::string* n = s.args.empty() ? nullptr : asName(s.args[0].value);
                if (!n) {
                    push(diags, Layer::pre, Level::error, 2007, s.line, s.col,
                         "'#randseed' takes a seed-source name: '#randseed entropy'");
                    continue;
                }
                if (!findSeedSource(*n)) {
                    push(diags, Layer::link, Level::error, 2010, s.args[0].value.line,
                         s.args[0].value.col, "no such seed source '" + *n + "'");
                    continue;
                }
                world.seedSource = *n;     // 写两行就是后一行覆盖前一行
                continue;
            }
            if (s.head == "#include") {
                push(diags, Layer::pre, Level::warn, 3001, s.line, s.col,
                     "#include is accepted but not expanded yet in v0.1");
                continue;
            }
            if (s.head == "#plugin") {
                push(diags, Layer::pre, Level::warn, 3002, s.line, s.col,
                     "#plugin is registered but plugins are not loaded in v0.1");
                continue;
            }
            if (s.head == "#define") {
                push(diags, Layer::pre, Level::warn, 3003, s.line, s.col,
                     "#define prefabs are declared but not derived yet in v0.1");
                world.prefabsDeclared = true;
                continue;
            }
            // 认不出的指令：说"没有这个指令"，不吞掉
            push(diags, Layer::pre, Level::error, 2004, s.line, s.col,
                 "no such directive '" + s.head + "'");
            continue;
        }

        pastHeader = true;
        if (s.head == "begin") {
            ++world.beginCount;
            if (world.beginCount > 1) {
                push(diags, Layer::wm, Level::error, 2002, s.line, s.col,
                     "there can be exactly one 'begin' in a chart");
            }
        }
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
    if (hasComponent(obj, *compName)) {
        push(diags, Layer::pre, Level::error, 2002, s.line, s.col,
             "component '" + *compName + "' is attached twice on object '" + obj.name + "'");
        return;
    }
    obj.components.push_back(*compName);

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
        // 记下来当"初值"：键按 组件.名字 存全，编译期查 clock.unit 这类才找得到
        obj.inits.push_back(InitVal{*compName + "." + a.key, a.value});
    }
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
                    } else {
                        push(diags, Layer::wm, Level::error, 2009, child.line, child.col,
                             "'" + child.head + "' cannot appear directly inside generateObject");
                    }
                }
            }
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

void checkObjectPath(const Stmt& s, World& world, std::vector<Diag>& diags, bool isAssignTarget) {
    if (!s.hasObject || s.objectPath.empty()) return;

    const ObjectDef* obj = world.find(s.objectPath[0]);
    if (!obj) {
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
    walkAll(stmts, [&](const Stmt& s) {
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
            }
        }

        // 赋值的目标是 const 就不能写；宾语同理只读不写
        checkObjectPath(s, world, diags, s.isAssign);
    });
}

} // namespace wm