#include "plugins.h"

#include <algorithm>
#include <cwchar>
#include <cwctype>

#include "diagnostics.h"
#include "platform/file.h"
#include "platform/plugin.h"
#include "platform/system.h"
#include "shapegen.h"

namespace wmove::plugins {
namespace {

std::vector<Plugin>& Table() {
    static std::vector<Plugin> table;
    return table;
}

// Indices into Table() of the plugins the current chart turned on.
std::vector<std::size_t>& Active() {
    static std::vector<std::size_t> active;
    return active;
}

// The chart parser's literal reader, handed to plugins through WmRequest::units
// while a chart is being walked. Null between compiles.
const WmUnits*& UnitService() {
    static const WmUnits* units = nullptr;
    return units;
}

// Declared here because Activate/Deactivate clear it long before the binding code
// below defines it, and a stale binding after a plugin swap would be a call into
// a table that no longer exists.
std::vector<HandlerBinding>& HandlerList();

// The method table of the file being played, resolved the same way and dropped at
// the same moments. Kept apart from the handler list on purpose: a file may bind
// either, both, or neither, and a method number means nothing in the action space.
std::vector<MethodBinding>& MethodList();

// Plugin and entry names are matched without regard to case, the same way every
// verb and key in a chart is. A plugin is free to spell its own name as it likes
// (`basicRow`); the chart may write `basicrow`.
bool SameName(std::wstring_view a, std::wstring_view b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (std::size_t i = 0; i < a.size(); ++i) {
        if (std::towlower(a[i]) != std::towlower(b[i])) {
            return false;
        }
    }
    return true;
}

Plugin* FindKnown(std::wstring_view name) {
    for (Plugin& p : Table()) {
        if (SameName(p.name, name)) {
            return &p;
        }
    }
    return nullptr;
}

// Which active plugin owns `kind.name`; used to file the bytes it emits.
std::wstring OwnerOf(Kind kind, std::wstring_view name) {
    for (const std::size_t index : Active()) {
        for (const Entry& entry : Table()[index].entries) {
            if (entry.kind == kind && SameName(entry.name, name)) {
                return Table()[index].name;
            }
        }
    }
    return std::wstring();
}

} // namespace

const wchar_t* KindName(Kind kind) {
    switch (kind) {
        case Kind::Shape:     return L"shape";
        case Kind::Style:     return L"style";
        case Kind::Template:  return L"template";
        case Kind::Statement: return L"statement";
        case Kind::Render:    return L"render";
        case Kind::Function:  return L"function";
        case Kind::Track:     return L"track";
        case Kind::Handler:   return L"handler";
        case Kind::Method:    return L"method";
    }
    return L"?";
}

namespace {

// The statement names the kernel answers before any plugin is asked. A plugin
// that takes one of these would register, look installed, and never be called:
// the chart reduces the statement itself and never reaches the plugin table.
// The list mirrors the dispatcher in `chart.cpp`; keeping it here rather than
// calling into the chart layer is deliberate -- registration happens without a
// chart, and a plugin must not be accepted on a name that cannot reach it.
bool KernelStatementName(std::wstring_view name) {
    static const wchar_t* kNames[] = {
        L"createWindow", L"create_window", L"window",
        L"createClock",  L"create_clock",
        L"adjustClock",  L"adjust",
        L"tangent",
        L"bindWindow",   L"bind_window",
        L"movePosition", L"move",
        L"controlSize",  L"size",
        L"controlState", L"state",
        L"animateParameter", L"animate_parameter", L"animateParam",
        L"createObject", L"create_object", L"object",
        L"createShape",  L"create_shape",  L"shape",
        L"createColor",  L"create_color",  L"color",
        L"showObject",   L"show_object",   L"show",
    };
    for (const wchar_t* one : kNames) {
        if (SameName(one, name)) {
            return true;
        }
    }
    return false;
}

// Which other layer already answers a statement name, if any. A chart statement
// begins with one word, and exactly one layer may own it: the kernel's own
// statements first, then a `statement` / `track` plugin that reduces it, and
// only then a `handler` verb. Sharing a word between two of those means one of
// them is unreachable, and which one depends on the order the compiler happens
// to look -- so it is refused at the door instead of at the first puzzling
// chart. `mine` is the plugin still being built, so its earlier entries count
// too; entries of its own kind are skipped because PLG3007 already names those.
std::wstring StatementNameTaken(std::wstring_view name, const Plugin& mine, Kind mineKind) {
    if (KernelStatementName(name)) {
        return L"内核的语句";
    }
    const auto scan = [&](const Plugin& p, const std::wstring& label) -> std::wstring {
        for (const Entry& e : p.entries) {
            if (e.kind == mineKind) {
                continue;
            }
            if ((e.kind == Kind::Statement || e.kind == Kind::Track) &&
                SameName(e.name, name)) {
                return label + L"的 " + KindName(e.kind) + L" “" + e.name + L"”";
            }
        }
        return std::wstring();
    };
    std::wstring why = scan(mine, L"这个插件");
    if (!why.empty()) {
        return why;
    }
    for (const Plugin& other : Table()) {
        why = scan(other, L"插件 “" + other.name + L"”");
        if (!why.empty()) {
            return why;
        }
    }
    return std::wstring();
}

// The other direction, for a `statement` / `track` entry that is being added
// after some handler already answers the same word: that handler would become
// unreachable, so the reduction is refused instead. (Kernel names are fine here
// -- `motion` answers `movePosition` on purpose.)
std::wstring HandlerVerbTaken(std::wstring_view name, const Plugin& mine) {
    const auto scan = [&](const Plugin& p, const std::wstring& label) -> std::wstring {
        for (const Entry& e : p.entries) {
            if (e.kind != Kind::Handler) {
                continue;
            }
            for (const EventDecl& d : e.events) {
                if (SameName(d.verb, name)) {
                    return label + L"的 handler 动词 “" + d.verb + L"”";
                }
            }
        }
        return std::wstring();
    };
    std::wstring why = scan(mine, L"这个插件");
    if (!why.empty()) {
        return why;
    }
    for (const Plugin& other : Table()) {
        why = scan(other, L"插件 “" + other.name + L"”");
        if (!why.empty()) {
            return why;
        }
    }
    return std::wstring();
}

} // namespace

namespace {

// One install problem, stamped with its code. There is no chart line to point at
// here -- the fault is in a DLL or in plugins.txt -- so the "file" is the DLL, and
// the renderer drops the source line and the caret on its own.
std::wstring Problem(const wchar_t* code, const std::wstring& file, std::wstring message,
                     std::wstring hint = std::wstring()) {
    return diag::Raise(code, 0, 0, std::wstring(), std::move(message), std::move(hint), file);
}

// Why a kind cannot be installed even though the contract names it. An entry the
// kernel accepts and then never calls is a promise nobody keeps: the chart would
// parse, nothing would happen, and the plugin author would have no way to find
// out. Better to refuse the plugin and say what is missing.
const wchar_t* Refusal(Kind kind) {
    switch (kind) {
        case Kind::Style:
            return L"内核没有特效层，style 声明了也不会被调用";
        case Kind::Template:
            return L"模板是编译层的东西（按模板复制出一个新对象），由内核自己展开，插件不能加";
        case Kind::Render:
            return L"程序模式的分层绘制还没有接插件，render 声明了也不会被调用";
        default:
            return nullptr;
    }
}

} // namespace

bool AddPlugin(const WmPluginInfo& info, const std::wstring& origin, std::wstring& error,
               bool core) {
    const std::wstring who = info.name != nullptr ? std::wstring(info.name) : std::wstring();
    const std::wstring where = origin.empty() ? std::wstring(L"built in") : origin;
    if (info.abi != WMOVE_PLUGIN_ABI) {
        error = Problem(L"PLG2001", where,
                        L"插件 ABI 版本不对（插件是 " + std::to_wstring(info.abi) + L"，程序是 " +
                        std::to_wstring(WMOVE_PLUGIN_ABI) + L"）",
                        L"用当前的 include/wmove/plugin.h 重新编译插件");
        return false;
    }
    if (who.empty()) {
        error = Problem(L"PLG2002", where, L"插件没有名字",
                        L"WmPluginInfo::name 要指向一个非空的窄字符串");
        return false;
    }
    if (info.entries == nullptr || info.entryCount <= 0) {
        error = Problem(L"PLG2003", where, L"插件 “" + who + L"” 没有提供任何扩展点",
                        L"entryCount 至少为 1，否则这个插件没有任何用处");
        return false;
    }
    if (FindKnown(who) != nullptr) {
        error = Problem(L"PLG2004", where, L"插件 “" + who + L"” 重复注册",
                        L"同一个名字只能注册一次；换名字，或删掉多余的 DLL");
        return false;
    }

    Plugin plugin;
    plugin.name = who;
    plugin.versionText = info.version != nullptr ? info.version : L"";
    if (!ParsePluginVersion(plugin.versionText, plugin.version)) {
        error = Problem(L"PLG2005", where,
                        L"插件 “" + plugin.name + L"” 的版本 “" + plugin.versionText + L"” 看不懂",
                        L"版本写成 1.2 或 1.2+（+ 表示不低于）");
        return false;
    }
    plugin.abi = info.abi;
    plugin.origin = where;
    plugin.core = core;

    for (int i = 0; i < info.entryCount; ++i) {
        const WmEntry& raw = info.entries[i];
        if (raw.name == nullptr || raw.name[0] == L'\0') {
            error = Problem(L"PLG3001", where, L"插件 “" + plugin.name + L"” 有一个扩展点没写名字",
                            L"WmEntry::name 不能为空");
            return false;
        }
        Entry entry;
        entry.name = raw.name;
        entry.kind = static_cast<Kind>(raw.kind);
        if (entry.kind == Kind::Function) {
            // The one kind that bakes nothing: a curve is a function of progress,
            // and the kernel is the side that owns the sampling clock. Demanding
            // an `expand` here would ask the plugin to duplicate rows the kernel
            // is about to write anyway.
            if (raw.curve == nullptr) {
                error = Problem(L"PLG3002", where,
                                L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                L"” 声称是 function，却没有给出曲线函数",
                                L"function 要填 WmEntry::curve，把进度映射成缓动值");
                return false;
            }
            if (raw.handler != nullptr || raw.events != nullptr || raw.eventCount != 0) {
                error = Problem(L"PLG3012", where,
                                L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                L"” 不是 handler，却给了 handler 或 events",
                                L"handler / events 只属于 handler 扩展点");
                return false;
            }
        } else if (entry.kind == Kind::Handler) {
            // A handler is the other kind that bakes nothing -- but for the
            // opposite reason: what it does is decided while playing, so there is
            // no text to write at compile time. What it must declare is the set of
            // verbs the chart may write to reach it, plus how each event behaves on
            // a seek. The numbers are not its business: the compiler hands those
            // out per file and records them in that file's handler table.
            if (raw.handler == nullptr) {
                error = Problem(L"PLG3008", where,
                                L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                L"” 声称是 handler，却没有给出回调",
                                L"handler 要填 WmEntry::handler，播放时由它执行事件");
                return false;
            }
            if (raw.expand != nullptr) {
                error = Problem(L"PLG3009", where,
                                L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                L"” 是 handler，却还给了 expand",
                                L"handler 不参与编译期展开，参数由编译器原样写进事件；"
                                L"要展开就用 statement 扩展点");
                return false;
            }
            if (raw.events == nullptr || raw.eventCount <= 0) {
                error = Problem(L"PLG3010", where,
                                L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                L"” 没有声明它答哪些事件",
                                L"填 WmEntry::events（WmEventDecl 数组：flags、动词），"
                                L"否则谱面没法写出这个事件");
                return false;
            }
            for (int v = 0; v < raw.eventCount; ++v) {
                const WmEventDecl& decl = raw.events[v];
                if (decl.verb == nullptr || decl.verb[0] == L'\0') {
                    error = Problem(L"PLG3011", where,
                                    L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                    L"” 的事件表里有一个空动词",
                                    L"events 里每一项都要是非空的动词名");
                    return false;
                }
                for (const EventDecl& seen : entry.events) {
                    if (SameName(seen.verb, decl.verb)) {
                        error = Problem(L"PLG3013", where,
                                        L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                        L"” 把动词 “" + decl.verb + L"” 写了两遍",
                                        L"一个动词只能产生一种事件：删掉重复的那一项");
                        return false;
                    }
                }
                // One word, one owner. A handler verb that already belongs to the
                // kernel or to a reducing plugin would compile fine and then never
                // be reached, with nothing anywhere saying why.
                const std::wstring taken = StatementNameTaken(decl.verb, plugin, Kind::Handler);
                if (!taken.empty()) {
                    const bool kernel = taken == L"内核的语句";
                    error = Problem(kernel ? L"PLG3022" : L"PLG3023", where,
                                    L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                        L"” 把动词命名为 “" + decl.verb + L"”，" +
                                        (kernel ? L"这是内核自己的语句" : L"这个名字已经归 " + taken),
                                    kernel ? L"内核的语句在插件之前就被认走了：改用别的动词名"
                                           : L"一个语句名只能归一层；改名，或者让出这个名字");
                    return false;
                }
                EventDecl added;
                added.flags = decl.flags;
                added.verb = decl.verb;
                // The arguments. A handler verb is the one thing in the language
                // with no expansion behind it, so the compiler has to be told how
                // to read the statement -- it cannot guess, and it must not pass
                // the raw text on (that would make every handler a parser).
                if (decl.paramCount < 0 || decl.paramCount > 16 ||
                    (decl.paramCount > 0 && decl.params == nullptr)) {
                    error = Problem(L"PLG3014", where,
                                    L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                    L"” 的 “" + decl.verb + L"” 参数表不成立",
                                    L"WmEventDecl::params 要么为空，要么有 paramCount 项（最多 16 项）");
                    return false;
                }
                bool sawNamed = false;
                for (int p = 0; p < decl.paramCount; ++p) {
                    const WmParamDecl& pd = decl.params[p];
                    if (pd.type < WM_PARAM_NUMBER || pd.type > WM_PARAM_POINT) {
                        error = Problem(L"PLG3014", where,
                                        L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                        L"” 的 “" + decl.verb + L"” 第 " +
                                        std::to_wstring(p + 1) + L" 个参数类型 " +
                                        std::to_wstring(pd.type) + L" 不认识",
                                        L"用 WmParamType 里的编号（1..7）");
                        return false;
                    }
                    EventParam param;
                    param.type = pd.type;
                    param.required = pd.required != 0;
                    if (pd.name == nullptr || pd.name[0] == L'\0') {
                        // Positional. Once a verb has named one argument, a
                        // positional one after it would be matched by "the third
                        // unnamed argument", which is not something a chart can
                        // express -- so the shape is refused here rather than
                        // silently unreachable.
                        if (sawNamed) {
                            error = Problem(L"PLG3016", where,
                                            L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                            L"” 的 “" + decl.verb +
                                            L"” 把不具名参数写在具名参数后面了",
                                            L"不具名参数按位置匹配，只能排在前面");
                            return false;
                        }
                    } else {
                        sawNamed = true;
                        param.name = pd.name;
                        for (const EventParam& seen : added.params) {
                            if (!seen.name.empty() && SameName(seen.name, param.name)) {
                                error = Problem(L"PLG3017", where,
                                                L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                                L"” 的 “" + decl.verb + L"” 有两个 “" +
                                                param.name + L"” 参数",
                                                L"同一个事件里参数名不能重复");
                                return false;
                            }
                        }
                    }
                    added.params.push_back(std::move(param));
                }
                // How it is carried out is not asked here. The plugin owns the
                // verb and what its arguments mean; which column the file records
                // -- once, tween, sample, eval -- is the compiler's to choose from
                // what the player drives, exactly like the number. It used to be a
                // bit mask in this declaration, and it never decided anything: the
                // compiler intersected it with the player's own mask anyway.
                entry.events.push_back(std::move(added));
            }
            entry.handler = raw.handler;
        } else if (entry.kind == Kind::Method) {
            // A method is a way of carrying an event out, and the only thing it has
            // to do is drive: no text to bake, no verbs of its own, no events. What
            // it must not do is take a name the kernel already uses -- a chart
            // saying `<compile=tween>` has to mean the kernel's tween on every
            // machine, installed plugins or not.
            if (raw.drive == nullptr) {
                error = Problem(L"PLG3018", where,
                                L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                L"” 声称是 method，却没有给出驱动器",
                                L"method 要填 WmEntry::drive，播放时每帧由它把这一时刻画出来");
                return false;
            }
            if (raw.expand != nullptr || raw.handler != nullptr || raw.curve != nullptr ||
                raw.events != nullptr || raw.eventCount != 0) {
                error = Problem(L"PLG3019", where,
                                L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                L"” 是 method，却给了 expand / handler / curve / events",
                                L"method 只做一件事：每帧驱动。别的一概不给");
                return false;
            }
            std::uint8_t kernelCode = 0;
            if (KernelMethodName(raw.name, kernelCode)) {
                error = Problem(L"PLG3020", where,
                                L"插件 “" + plugin.name + L"” 把方法命名为 “" + raw.name +
                                L"”，这是内核自己的走法",
                                L"once / tween / sample / eval 四个名字归内核，"
                                L"插件的方法换个名字");
                return false;
            }
            for (const Plugin& other : Table()) {
                for (const Entry& seen : other.entries) {
                    if (seen.kind == Kind::Method && SameName(seen.name, entry.name)) {
                        error = Problem(L"PLG3021", where,
                                        L"插件 “" + other.name + L"” 和插件 “" + plugin.name +
                                        L"” 都有一个编译方法叫 “" + entry.name + L"”",
                                        L"`<compile=…>` 只能写一个名字，名字必须唯一：改名，"
                                        L"或者只留一个");
                        return false;
                    }
                }
            }
            entry.drive = raw.drive;
        } else {
            // A `statement` / `track` plugin may take a kernel statement's name on
            // purpose: `motion` answers `movePosition` and `controlSize` by
            // supplying the numbers the kernel then bakes. That is the design, so
            // the kernel's names are not refused here. What is refused is taking a
            // word a handler already answers -- whichever of the two registered
            // second, one of them would be unreachable.
            if (entry.kind == Kind::Statement || entry.kind == Kind::Track) {
                const std::wstring taken = HandlerVerbTaken(entry.name, plugin);
                if (!taken.empty()) {
                    error = Problem(L"PLG3023", where,
                                    L"插件 “" + plugin.name + L"” 把 " + KindName(entry.kind) +
                                        L" 命名为 “" + entry.name + L"”，这个名字已经归 " + taken,
                                    L"一个语句名只能归一层；改名，或者让出这个名字");
                    return false;
                }
            }
            if (raw.expand == nullptr) {
                // The whole bargain rests on this: a plugin that cannot bake
                // cannot be carried into a .wmb, so it is not accepted at all.
                error = Problem(L"PLG3003", where,
                                L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                L"” 没有提供 expand（编译期烘焙），插件必须自己完成这件事",
                                L"填 WmEntry::expand；只有 function 可以只给曲线");
                return false;
            }
            if (raw.curve != nullptr) {
                error = Problem(L"PLG3004", where,
                                L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                L"” 不是 function，却给了曲线函数",
                                L"曲线只属于 function 扩展点，其余种类删掉 curve 字段");
                return false;
            }
            if (raw.handler != nullptr || raw.events != nullptr || raw.eventCount != 0) {
                // Same rule as `curve` above: a field this kind cannot use is a
                // misunderstanding, and quietly ignoring it would hide it until
                // the plugin author wonders why nothing happens.
                error = Problem(L"PLG3012", where,
                                L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                                L"” 不是 handler，却给了 handler 或 events",
                                L"handler / events 只属于 handler 扩展点");
                return false;
            }
        }
        if (entry.kind != Kind::Shape && entry.kind != Kind::Style &&
            entry.kind != Kind::Template && entry.kind != Kind::Statement &&
            entry.kind != Kind::Render && entry.kind != Kind::Function &&
            entry.kind != Kind::Track && entry.kind != Kind::Handler &&
            entry.kind != Kind::Method) {
            error = Problem(L"PLG3005", where,
                            L"插件 “" + plugin.name + L"” 的 “" + raw.name + L"” 类型编号 " +
                            std::to_wstring(raw.kind) + L" 不认识",
                            L"用 WmKind 里列出的编号");
            return false;
        }
        if (const wchar_t* why = Refusal(entry.kind); why != nullptr) {
            error = Problem(L"PLG3006", where,
                            L"插件 “" + plugin.name + L"” 提供了 " +
                            std::wstring(KindName(entry.kind)) + L"." + raw.name + L"，可是 " + why +
                            L"：这一版不收这个扩展点，免得它被接受之后永远不被调用",
                            L"删掉这个扩展点，或者等内核接上它再接插件");
            return false;
        }
        entry.user = raw.user;
        entry.expand = raw.expand;
        entry.render = raw.render;
        entry.curve = raw.curve;
        for (const Entry& seen : plugin.entries) {
            if (seen.kind == entry.kind && SameName(seen.name, entry.name)) {
                error = Problem(L"PLG3007", where,
                                L"插件 “" + plugin.name + L"” 重复提供 " +
                                std::wstring(KindName(entry.kind)) + L"." + entry.name,
                                L"同一种扩展点里名字不能重复（大小写不敏感）");
                return false;
            }
            // A verb has to name exactly one handler, or the compiler could not say
            // which entry a statement belongs to. The planner refuses such a file
            // too (PLG5006/PLG5007); catching it here names the plugin author's
            // mistake instead of the chart's. Numbers need no such check: they are
            // handed out by the compiler, one per file, so they cannot collide.
            if (entry.kind == Kind::Handler && seen.kind == Kind::Handler) {
                for (const EventDecl& decl : entry.events) {
                    for (const EventDecl& other : seen.events) {
                        if (SameName(decl.verb, other.verb)) {
                            error = Problem(L"PLG3013", where,
                                            L"插件 “" + plugin.name + L"” 的 “" + seen.name +
                                            L"” 和 “" + entry.name + L"” 都答动词 “" +
                                            decl.verb + L"”",
                                            L"一个动词只能由一个 handler 答；改名，或者合并成一个扩展点");
                            return false;
                        }
                    }
                }
            }
        }
        // And a verb is a name shared by *every* installed plugin, not only within
        // the one being registered: two plugins answering `blink` would leave the
        // compiler guessing which handler a statement means.
        if (entry.kind == Kind::Handler) {
            for (const Plugin& other : Table()) {
                for (const Entry& otherEntry : other.entries) {
                    if (otherEntry.kind != Kind::Handler) {
                        continue;
                    }
                    for (const EventDecl& mine : entry.events) {
                        for (const EventDecl& theirs : otherEntry.events) {
                            if (SameName(mine.verb, theirs.verb)) {
                                error = Problem(L"PLG3013", where,
                                                L"插件 “" + other.name + L"” 的 “" +
                                                otherEntry.name + L"” 和插件 “" + plugin.name +
                                                L"” 的 “" + entry.name + L"” 都答动词 “" +
                                                mine.verb + L"”",
                                                L"一个动词只能由一个 handler 答；改名，或者"
                                                L"把两个扩展点合并");
                                return false;
                            }
                        }
                    }
                }
            }
        }
        plugin.entries.push_back(std::move(entry));
    }
    plugin.read_chunk = info.read_chunk;

    Table().push_back(std::move(plugin));
    return true;
}

bool AddBuiltin(const WmPluginInfo& info, std::wstring& error) {
    return AddPlugin(info, L"built in", error);
}

bool AddCoreBuiltin(const WmPluginInfo& info, std::wstring& error) {
    return AddPlugin(info, L"built in", error, true);
}

void SetUnits(const WmUnits* units) { UnitService() = units; }

namespace {

std::vector<std::wstring>& Problems() {
    static std::vector<std::wstring> problems;
    return problems;
}

std::wstring TrimText(const std::wstring& text) {
    const auto isSpace = [](wchar_t ch) {
        return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n' || ch == L'\uFEFF';
    };
    std::size_t begin = 0;
    while (begin < text.size() && isSpace(text[begin])) {
        ++begin;
    }
    std::size_t end = text.size();
    while (end > begin && isSpace(text[end - 1])) {
        --end;
    }
    return text.substr(begin, end - begin);
}

// Registers the DLL named by one line of the installation list. Everything that
// can go wrong here is recorded, not fatal: a chart that names this plugin will
// say what is wrong in its own words, and a chart that never mentions it will
// not notice at all.
void InstallLine(const std::wstring& directory, const std::wstring& declared,
                 const std::wstring& file) {
    const std::wstring path = platform::JoinPath(directory, file);
    if (!platform::FileExists(path)) {
        Problems().push_back(Problem(L"PLG1001", file,
                                     L"安装单里写了 “" + file + L"”，可是 " + directory +
                                     L" 里没有这个文件",
                                     L"把 DLL 复制过去，或者删掉 plugins.txt 里的这一行"));
        return;
    }
    WmRegisterFn registration = nullptr;
    std::wstring error;
    if (!platform::LoadPluginModule(path, registration, error)) {
        Problems().push_back(Problem(L"PLG1002", file, L"载入失败：" + error,
                                     L"检查位数（x64 程序只认 x64 DLL）和依赖的 DLL"));
        return;
    }
    const WmPluginInfo* info = nullptr;
    if (registration == nullptr || registration(&info) == 0 || info == nullptr) {
        Problems().push_back(Problem(L"PLG1003", file,
                                     L"的注册函数拒绝握手（wmove_plugin_register 返回 0）",
                                     L"插件要导出一个 wmove_plugin_register，成功时返回非 0"));
        return;
    }
    if (!declared.empty() && (info->name == nullptr || declared != info->name)) {
        Problems().push_back(Problem(L"PLG1004", file,
                                     L"安装单写的是 “" + declared + L"”，但 “" + file + L"” 自称 “" +
                                     (info->name != nullptr ? std::wstring(info->name) : std::wstring()) +
                                     L"”，没有注册（可能拿错了文件）",
                                     L"把 plugins.txt 里的名字改成插件自称的那个"));
        return;
    }
    if (!AddPlugin(*info, file, error)) {
        Problems().push_back(L"“" + file + L"” 没有被接受：" + error);
    }
}

} // namespace

std::wstring InstallDirectory() {
    return platform::JoinPath(platform::ExecutableDir(), L"plugins");
}

const std::vector<std::wstring>& InstalledProblems() {
    LoadInstalled();
    return Problems();
}

void LoadInstalled() {
    static bool once = false;
    if (once) {
        return;
    }
    once = true;
    const std::wstring directory = InstallDirectory();
    const std::wstring index = platform::JoinPath(directory, L"plugins.txt");
    if (!platform::FileExists(index)) {
        return;   // nothing installed is a perfectly normal state
    }
    std::vector<char> bytes;
    std::wstring error;
    if (!platform::ReadAllBytes(index, bytes, error)) {
        Problems().push_back(Problem(L"PLG1005", L"plugins.txt", L"读不了安装单 " + index + L"：" + error,
                                     L"检查文件权限，或者删掉它（不装插件也能跑）"));
        return;
    }
    const std::wstring text = platform::DecodeText(bytes);
    std::size_t pos = 0;
    while (pos <= text.size()) {
        std::size_t end = text.find_first_of(L"\r\n", pos);
        if (end == std::wstring::npos) {
            end = text.size();
        }
        std::wstring line = text.substr(pos, end - pos);
        pos = end + 1;
        const std::size_t comment = line.find(L"//");
        if (comment != std::wstring::npos) {
            line.erase(comment);
        }
        line = TrimText(line);
        if (line.empty()) {
            continue;
        }
        std::wstring declared;
        std::wstring file = line;
        const std::size_t equals = line.find(L'=');
        if (equals != std::wstring::npos) {
            declared = TrimText(line.substr(0, equals));
            file = TrimText(line.substr(equals + 1));
        }
        if (file.size() >= 2 && file.front() == L'"' && file.back() == L'"') {
            file = file.substr(1, file.size() - 2);
        }
        if (file.empty()) {
            Problems().push_back(Problem(L"PLG1006", L"plugins.txt",
                                         L"安装单里有一行没写文件名：" + line,
                                         L"写成 名字.dll 或 插件名=名字.dll"));
            continue;
        }
        InstallLine(directory, declared, file);
    }
}

std::size_t Known() {
    LoadInstalled();
    return Table().size();
}

std::vector<Plugin> List() {
    LoadInstalled();
    return Table();
}

// `easings(1.0+)` — the requirement as the chart wrote it, for the subject of a
// diagnostic. Quoting the plugin's own name is what makes the message actionable
// without reading the line again.
std::wstring NeedText(const PluginRequirement& need) {
    std::wstring text = need.name;
    if (!need.version.empty()) {
        text += L"(" + need.version + L")";
    }
    return text;
}

bool Activate(const std::vector<PluginRequirement>& needs, std::wstring& error) {
    LoadInstalled();
    RegisterBuiltins();
    Active().clear();
    ClearChunks();
    // Usage is per activation: the same plugin declared by the next chart starts
    // from zero again.
    for (Plugin& plugin : Table()) {
        for (Entry& entry : plugin.entries) {
            entry.used = false;
        }
    }
    // Core plugins first, and without asking: they carry verbs the kernel used to
    // have in itself, so "declared or not" cannot be left to the chart. A chart
    // that never writes `movePosition` simply never uses the entry.
    for (std::size_t i = 0; i < Table().size(); ++i) {
        if (Table()[i].core) {
            Active().push_back(i);
        }
    }
    for (const PluginRequirement& need : needs) {
        const Plugin* plugin = nullptr;
        for (const Plugin& p : Table()) {
            if (SameName(p.name, need.name)) {
                plugin = &p;
                break;
            }
        }
        if (plugin == nullptr) {
            error = diag::Raise(L"PRE3006", need.line, need.column, NeedText(need),
                                L"没有安装（程序里找不到这个名字）",
                                L"把 DLL 放进 plugins\\ 并在 plugins.txt 登记，或者删掉这条声明",
                                need.file);
            return false;
        }
        PluginVersion want;
        if (!ParsePluginVersion(need.version, want)) {
            error = diag::Raise(L"PRE3004", need.line, need.column, NeedText(need),
                                L"版本只能写成 1.2 或 1.2+（+ 表示不低于）",
                                L"把括号里的版本改成 1.2 或 1.2+", need.file);
            return false;
        }
        if (!PluginVersionSatisfied(want, plugin->version)) {
            error = diag::Raise(L"PRE3007", need.line, need.column, NeedText(need),
                                L"要的是 " + DescribePluginVersion(want) + L"，装的是 " +
                                    plugin->versionText,
                                L"换上满足要求的 DLL，或者把声明的版本改成装着的那个",
                                need.file);
            return false;
        }
        std::size_t index = 0;
        for (std::size_t i = 0; i < Table().size(); ++i) {
            if (SameName(Table()[i].name, plugin->name)) {
                index = i;
                break;
            }
        }
        if (std::find(Active().begin(), Active().end(), index) == Active().end()) {
            Active().push_back(index);
        }
    }
    return true;
}

// The handler bindings point into plugin tables, so they die with them: a plugin
// replaced or switched off must not leave a callable pointer behind.
void Deactivate() {
    Active().clear();
    HandlerList().clear();
    MethodList().clear();
}

namespace {

// Bridges the shape registry's request to the plugin contract: the registry
// speaks shapegen::Param, a plugin speaks WmParam, and neither needs to know the
// other exists.
bool PluginShapeFallback(const shapegen::Request& request,
                         std::vector<platform::PathOp>& out, std::wstring& why) {
    std::vector<std::pair<std::wstring, std::wstring>> params;
    params.reserve(request.params.size());
    for (const shapegen::Param& param : request.params) {
        params.emplace_back(param.key, param.value);
    }
    return BuildShape(request.type, params, out, why);
}

} // namespace

void InstallShapeFallback() { shapegen::SetFallback(&PluginShapeFallback); }

bool IsActive(std::wstring_view name) {
    for (const std::size_t index : Active()) {
        if (SameName(Table()[index].name, name)) {
            return true;
        }
    }
    return false;
}

void ReportUnused(const std::vector<PluginRequirement>& needs) {
    for (const PluginRequirement& need : needs) {
        // Only the entry chart is judged. A library declares what its objects may
        // need, and the chart that includes it cannot edit that line: pointing at
        // it would be advice the reader has no way to take.
        if (!need.file.empty()) {
            continue;
        }
        const Plugin* plugin = FindKnown(need.name);
        if (plugin == nullptr) {
            continue;   // a name nobody provides already failed at Activate
        }
        bool used = false;
        for (const Entry& entry : plugin->entries) {
            used = used || entry.used;
        }
        if (used) {
            continue;
        }
        diag::Diagnostic dead;
        dead.code = L"PRE3008";
        dead.file = need.file;
        dead.line = need.line;
        dead.column = need.column;
        dead.subject = NeedText(need);
        dead.message = L"声明了它，这份谱面却没有用到它的任何东西";
        dead.hint = L"删掉这条 #plugin，或者补上要用它的语句";
        diag::Report(dead);
    }
}

const Entry* Find(Kind kind, std::wstring_view name) {
    for (const std::size_t index : Active()) {
        for (Entry& entry : Table()[index].entries) {
            if (entry.kind == kind && SameName(entry.name, name)) {
                entry.used = true;
                return &entry;
            }
        }
    }
    return nullptr;
}

bool ShapeProvided(std::wstring_view name) {
    for (const Plugin& plugin : Table()) {
        for (const Entry& entry : plugin.entries) {
            if (entry.kind == Kind::Shape && SameName(entry.name, name)) {
                return true;
            }
        }
    }
    return false;
}

bool StatementProvided(std::wstring_view name) {
    for (const Plugin& plugin : Table()) {
        for (const Entry& entry : plugin.entries) {
            if (entry.kind == Kind::Statement && SameName(entry.name, name)) {
                return true;
            }
        }
    }
    return false;
}

std::vector<std::wstring> ActiveStatementNames() {
    std::vector<std::wstring> names;
    for (const std::size_t index : Active()) {
        for (const Entry& entry : Table()[index].entries) {
            if (entry.kind == Kind::Statement) {
                names.push_back(entry.name);
            }
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

std::vector<std::wstring> ActiveShapeNames() {
    std::vector<std::wstring> names;
    for (const std::size_t index : Active()) {
        for (const Entry& entry : Table()[index].entries) {
            if (entry.kind == Kind::Shape) {
                names.push_back(entry.name);
            }
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool TrackProvided(std::wstring_view name) {
    for (const Plugin& plugin : Table()) {
        for (const Entry& entry : plugin.entries) {
            if (entry.kind == Kind::Track && SameName(entry.name, name)) {
                return true;
            }
        }
    }
    return false;
}

std::wstring TrackOwner(std::wstring_view name) {
    for (const Plugin& plugin : Table()) {
        for (const Entry& entry : plugin.entries) {
            if (entry.kind == Kind::Track && SameName(entry.name, name)) {
                return plugin.name;
            }
        }
    }
    return std::wstring();
}

std::vector<std::wstring> ActiveTrackNames() {
    std::vector<std::wstring> names;
    for (const std::size_t index : Active()) {
        for (const Entry& entry : Table()[index].entries) {
            if (entry.kind == Kind::Track) {
                names.push_back(entry.name);
            }
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool EventProvided(std::wstring_view verb) {
    for (const Plugin& plugin : Table()) {
        for (const Entry& entry : plugin.entries) {
            if (entry.kind != Kind::Handler) {
                continue;
            }
            for (const EventDecl& decl : entry.events) {
                if (SameName(decl.verb, verb)) {
                    return true;
                }
            }
        }
    }
    return false;
}

std::vector<std::wstring> ActiveEventNames() {
    std::vector<std::wstring> names;
    for (const std::size_t index : Active()) {
        for (const Entry& entry : Table()[index].entries) {
            if (entry.kind != Kind::Handler) {
                continue;
            }
            for (const EventDecl& decl : entry.events) {
                names.push_back(decl.verb);
            }
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool FindEvent(std::wstring_view verb, EventSource& out, std::wstring& why) {
    // Active first: that is the only case that compiles. Then a second pass over
    // everything known, so "you forgot `#plugin`" is said as such instead of
    // being reported as a verb the language never had.
    for (const std::size_t index : Active()) {
        const Plugin& plugin = Table()[index];
        for (const Entry& entry : plugin.entries) {
            if (entry.kind != Kind::Handler) {
                continue;
            }
            for (const EventDecl& decl : entry.events) {
                if (SameName(decl.verb, verb)) {
                    out.plugin = plugin.name;
                    out.version = plugin.versionText;
                    out.abi = plugin.abi;
                    out.decl = &decl;
                    return true;
                }
            }
        }
    }
    for (const Plugin& plugin : Table()) {
        for (const Entry& entry : plugin.entries) {
            if (entry.kind != Kind::Handler) {
                continue;
            }
            for (const EventDecl& decl : entry.events) {
                if (SameName(decl.verb, verb)) {
                    why = L"“" + std::wstring(verb) + L"” 是插件 “" + plugin.name +
                          L"” 的事件，谱面要先用 #plugin " + plugin.name +
                          L"(version) 把它打开";
                    return false;
                }
            }
        }
    }
    why.clear();
    return false;
}

bool KernelMethodName(std::wstring_view name, std::uint8_t& opcode) {
    const std::uint8_t code = KernelMethodOpcode(name);
    if (code == 0) {
        return false;
    }
    opcode = code;
    return true;
}

std::uint8_t KernelMethodOpcode(std::wstring_view name) {
    // The spellings the chart may write, aliases included. The first of each group
    // is the canonical one and the only one the documentation shows; the rest are
    // here because they were already accepted by <compile=…> before methods
    // existed, and dropping them now would break charts that did nothing wrong.
    // The word "auto" is not a way of carrying anything out, so it has no code.
    if (SameName(name, L"once")) {
        return static_cast<std::uint8_t>(kOpkOnce);
    }
    if (SameName(name, L"tween") || SameName(name, L"span") || SameName(name, L"interp")) {
        return static_cast<std::uint8_t>(kOpkTween);
    }
    if (SameName(name, L"sample") || SameName(name, L"table") || SameName(name, L"bake")) {
        return static_cast<std::uint8_t>(kOpkSample);
    }
    if (SameName(name, L"eval") || SameName(name, L"live") || SameName(name, L"runtime")) {
        return static_cast<std::uint8_t>(kOpkEval);
    }
    return 0;
}

std::vector<std::wstring> ActiveMethodNames() {
    std::vector<std::wstring> names;
    for (const std::size_t index : Active()) {
        for (const Entry& entry : Table()[index].entries) {
            if (entry.kind == Kind::Method) {
                names.push_back(entry.name);
            }
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool FindMethod(std::wstring_view name, MethodSource& out, std::wstring& why) {
    // The kernel's four are not in any table: they belong to the player itself.
    std::uint8_t kernelCode = 0;
    if (KernelMethodName(name, kernelCode)) {
        out.plugin.clear();
        out.version.clear();
        out.abi = WMOVE_PLUGIN_ABI;
        out.name = std::wstring(name);
        out.drive = nullptr;
        return true;
    }
    // Same two passes as FindEvent: active first, because that is the only case
    // that compiles; then everything installed, so a missing `#plugin` line is
    // said in those words. The active pass marks the entry used -- a chart whose
    // only mention of a plugin is `<compile=…>` did use it.
    for (const std::size_t index : Active()) {
        Plugin& plugin = Table()[index];
        for (Entry& entry : plugin.entries) {
            if (entry.kind == Kind::Method && SameName(entry.name, name)) {
                entry.used = true;
                out.plugin = plugin.name;
                out.version = plugin.versionText;
                out.abi = plugin.abi;
                out.name = entry.name;
                out.drive = entry.drive;
                return true;
            }
        }
    }
    for (const Plugin& plugin : Table()) {
        for (const Entry& entry : plugin.entries) {
            if (entry.kind == Kind::Method && SameName(entry.name, name)) {
                why = L"编译方法 “" + std::wstring(name) + L"” 由插件 “" + plugin.name +
                      L"” 提供，谱面要先用 #plugin " + plugin.name +
                      L"(version) 把它打开";
                return false;
            }
        }
    }
    why.clear();
    return false;
}

int PackPluginVersion(const std::wstring& text) {
    PluginVersion parsed;
    if (!ParsePluginVersion(text, parsed) || parsed.parts.empty()) {
        return 0;
    }
    const int major = parsed.parts[0];
    const int minor = parsed.parts.size() > 1 ? parsed.parts[1] : 0;
    return major * 100 + minor;
}

std::uint16_t HandlerOpcodeSupport() {
    // What the player can drive today. `once` fires the handler at its moment;
    // `tween` makes it a span -- the same handler, called once per frame inside
    // [timeMs, endMs) with the span on the clock, because the handler already has
    // its parameters in the payload and can compute any frame's value from
    // `nowMs`. That is the whole difference between the two for a plugin event.
    //
    // `eval` is not offered: for a plugin event it would mean exactly what tween
    // means, and for a kernel statement it means live mode, which has no
    // evaluator -- BIN2012 refuses such a file. `sample` is the kernel's own way
    // of reading rows and is not a way to call a handler.
    return static_cast<std::uint16_t>((1u << 1) | (1u << 2));   // once, tween
}

bool CurveProvided(std::wstring_view name) {
    const std::wstring key = CurveKey(name);
    for (const Plugin& plugin : Table()) {
        for (const Entry& entry : plugin.entries) {
            if (entry.kind == Kind::Function && CurveKey(entry.name) == key) {
                return true;
            }
        }
    }
    return false;
}

std::vector<std::wstring> ActiveCurveNames() {
    std::vector<std::wstring> names;
    for (const std::size_t index : Active()) {
        for (const Entry& entry : Table()[index].entries) {
            if (entry.kind == Kind::Function) {
                names.push_back(entry.name);
            }
        }
    }
    std::sort(names.begin(), names.end());
    return names;
}

bool BindCurve(std::wstring_view name, WmCurveFn* curve, void** user, std::wstring& why) {
    const std::wstring key = CurveKey(name);
    for (const std::size_t index : Active()) {
        for (Entry& entry : Table()[index].entries) {
            if (entry.kind == Kind::Function && CurveKey(entry.name) == key) {
                entry.used = true;
                if (curve != nullptr) {
                    *curve = entry.curve;
                }
                if (user != nullptr) {
                    *user = entry.user;
                }
                return true;
            }
        }
    }

    // Two different mistakes, two different sentences: a curve this program has
    // never heard of, and a curve that is sitting in a plugin the chart did not
    // turn on. Saying "unknown" for the second one would send the author looking
    // for a typo where there is none.
    for (const Plugin& plugin : Table()) {
        for (const Entry& candidate : plugin.entries) {
            if (candidate.kind == Kind::Function && CurveKey(candidate.name) == key) {
                why = L"缓动 “" + std::wstring(name) + L"” 由插件 “" + plugin.name +
                      L"” 提供，这份谱面没有写 #plugin " + plugin.name +
                      L"（插件装好了不等于打开了）";
                return false;
            }
        }
    }
    why = L"不认识的缓动 “" + std::wstring(name) +
          L"”：内核只有 linear，其它曲线要靠插件提供（先 #plugin 一个，再写它的名字）";
    return false;
}

std::wstring CurveKey(std::wstring_view raw) {
    std::wstring key;
    for (const wchar_t ch : raw) {
        const wchar_t lower = static_cast<wchar_t>(std::towlower(ch));
        if ((lower >= L'a' && lower <= L'z') || (lower >= L'0' && lower <= L'9')) {
            key.push_back(lower);
        }
    }
    return key;
}

namespace {

// The C sink the kernel hands to a plugin: it appends to a PathOp vector and
// keeps nothing else, so a plugin's output is pure data the moment it lands.
struct SinkState {
    std::vector<platform::PathOp>* out = nullptr;
    std::wstring plugin;                  // who to file emitted chunks under
    std::wstring text;                    // statement expansions only
    std::vector<std::vector<double>>* moves = nullptr;   // track expansions only
    std::vector<std::vector<double>>* sizes = nullptr;   // …size ramps
    std::wstring trackProblem;            // why a track was refused
};

void SinkMove(void* user, double x, double y) {
    platform::PathOp op;
    op.cmd = platform::PathCmd::Move;
    op.p[0] = platform::PathPoint{ x, y };
    static_cast<SinkState*>(user)->out->push_back(op);
}

void SinkLine(void* user, double x, double y) {
    platform::PathOp op;
    op.cmd = platform::PathCmd::Line;
    op.p[0] = platform::PathPoint{ x, y };
    static_cast<SinkState*>(user)->out->push_back(op);
}

void SinkQuad(void* user, double cx, double cy, double x, double y) {
    platform::PathOp op;
    op.cmd = platform::PathCmd::Quad;
    op.p[0] = platform::PathPoint{ cx, cy };
    op.p[1] = platform::PathPoint{ x, y };
    static_cast<SinkState*>(user)->out->push_back(op);
}

void SinkCubic(void* user, double c1x, double c1y, double c2x, double c2y, double x,
               double y) {
    platform::PathOp op;
    op.cmd = platform::PathCmd::Cubic;
    op.p[0] = platform::PathPoint{ c1x, c1y };
    op.p[1] = platform::PathPoint{ c2x, c2y };
    op.p[2] = platform::PathPoint{ x, y };
    static_cast<SinkState*>(user)->out->push_back(op);
}

void SinkClose(void* user) {
    platform::PathOp op;
    op.cmd = platform::PathCmd::Close;
    static_cast<SinkState*>(user)->out->push_back(op);
}

// `emit_number` still has no home. It was meant for style widths and template
// defaults, and both of those are refused at registration until the kernel can
// dispatch them, so nothing consults it. Accepting a number and dropping it
// would be a silent lie; a plugin that writes one gets nothing back.
void SinkNumber(void*, const wchar_t*, double) {}

std::vector<PluginChunk>& ChunkList() {
    static std::vector<PluginChunk> chunks;
    return chunks;
}

void SinkChunk(void* user, const wchar_t* name, const void* data, size_t size) {
    if (name == nullptr || data == nullptr) {
        return;
    }
    const SinkState* state = static_cast<const SinkState*>(user);
    PluginChunk chunk;
    chunk.plugin = state->plugin;
    chunk.name = name;
    const unsigned char* first = static_cast<const unsigned char*>(data);
    chunk.bytes.assign(first, first + size);
    ChunkList().push_back(std::move(chunk));
}

// The expansion text. Several calls are concatenated, so a plugin may write one
// statement at a time without keeping a buffer of its own.
void SinkText(void* user, const wchar_t* statements) {
    if (statements == nullptr) {
        return;
    }
    SinkState* state = static_cast<SinkState*>(user);
    if (!state->text.empty() && state->text.back() != L'\n') {
        state->text += L'\n';
    }
    state->text += statements;
}

// The motion sink. Numbers arrive already in the chart's units, and the channel
// says how to read them. Only the shape is checked here -- a position track
// needs two times and at least two points, a size ramp is exactly six numbers --
// because everything else (windows, reference, transform, overlap) belongs to
// the kernel, which is where the numbers are turned into rows.
void SinkMotion(void* user, int channel, const double* numbers, int count) {
    SinkState* state = static_cast<SinkState*>(user);
    if (numbers == nullptr) {
        return;
    }
    if (channel == WM_MOTION_POSITION) {
        if (state->moves == nullptr) {
            return;
        }
        if (count < 6 || (count - 2) % 2 != 0) {
            state->trackProblem =
                L"插件交上来的轨迹要写成 t1, t2, x0, y0, … （两个时间 + 至少两对坐标），现在是 " +
                std::to_wstring(count) + L" 个数";
            return;
        }
        state->moves->emplace_back(numbers, numbers + count);
        return;
    }
    if (channel == WM_MOTION_SIZE) {
        if (state->sizes == nullptr) {
            return;
        }
        if (count != 6) {
            state->trackProblem =
                L"插件交上来的尺寸要写成 t1, t2, w0, h0, w1, h1（正好六个数），现在是 " +
                std::to_wstring(count) + L" 个数";
            return;
        }
        state->sizes->emplace_back(numbers, numbers + count);
        return;
    }
    state->trackProblem = L"插件往一个内核不认识的通道里写了动作（通道 " +
                          std::to_wstring(channel) + L"）";
}

} // namespace

const std::vector<PluginChunk>& Chunks() { return ChunkList(); }

void ClearChunks() { ChunkList().clear(); }

bool Accept(const std::vector<CompiledPlugin>& manifest, std::wstring& error) {
    LoadInstalled();
    RegisterBuiltins();
    for (const CompiledPlugin& file : manifest) {
        Plugin* plugin = FindKnown(file.name);
        if (plugin == nullptr) {
            error = Problem(L"PLG5001", file.name,
                            L"这份 .wmb 用了插件 “" + file.name + L"”，但程序里没有安装",
                            L"把那个插件放进 plugins\\ 并登记，或者用不带它的版本重新编译");
            return false;
        }
        PluginVersion want;
        if (!file.version.empty()) {
            if (!ParsePluginVersion(file.version, want)) {
                error = Problem(L"PLG5002", file.name,
                                L"编译文件里插件 “" + file.name + L"” 的版本 “" + file.version +
                                L"” 看不懂",
                                L"这份 .wmb 的版本字段坏了，重新 --compile 一次");
                return false;
            }
            if (!PluginVersionSatisfied(want, plugin->version)) {
                error = Problem(L"PLG5003", file.name,
                                L"这份 .wmb 要插件 “" + file.name + L"” 的 " +
                                DescribePluginVersion(want) + L"，装的是 " + plugin->versionText,
                                L"换上满足要求的 DLL，或者用当前版本重新编译谱面");
                return false;
            }
        }
        if (file.chunks.empty()) {
            continue;
        }
        if (plugin->read_chunk == nullptr) {
            error = Problem(L"PLG5004", file.name,
                            L"这份 .wmb 带着插件 “" + file.name +
                            L"” 的数据，但这个插件没有提供读取入口",
                            L"插件要填 WmPluginInfo::read_chunk");
            return false;
        }
        for (const PluginChunk& chunk : file.chunks) {
            wchar_t message[512] = L"";
            WmError raw{ message, static_cast<int>(std::size(message)) };
            if (plugin->read_chunk(chunk.name.c_str(), chunk.bytes.data(), chunk.bytes.size(),
                                   &raw) == 0) {
                error = Problem(L"PLG5005", file.name,
                                L"插件 “" + file.name + L"” 读不懂这份 .wmb 里的数据 “" + chunk.name +
                                L"”" + (message[0] != L'\0' ? std::wstring(L"：") + message : L""),
                                L"插件的数据格式变了：用同一个版本的插件重新编译");
                return false;
            }
        }
    }
    return true;
}

namespace {

std::vector<HandlerBinding>& HandlerList() {
    static std::vector<HandlerBinding> list;
    return list;
}

std::vector<MethodBinding>& MethodList() {
    static std::vector<MethodBinding> list;
    return list;
}

// How the handler table packs a plugin version into one number: major * 100 +
// minor. The binding only cares about the first two numbers -- a patch release
// does not change what a verb means, and a file compiled against 1.2 must still
// play with 1.2.7 installed. Part three and beyond are deliberately lost, the
// same way `#plugin name(1.2)` already compares.
int VersionCode(const PluginVersion& v) {
    const int major = v.parts.empty() ? 0 : v.parts[0];
    const int minor = v.parts.size() < 2 ? 0 : v.parts[1];
    return major * 100 + minor;
}

} // namespace

bool BindHandlers(const std::vector<CompiledHandler>& table, std::wstring& error) {
    std::vector<HandlerBinding>& out = HandlerList();
    out.clear();
    for (std::size_t i = 0; i < table.size(); ++i) {
        const CompiledHandler& row = table[i];
        // The reader already refuses a table row that points into the kernel's
        // own range, so reaching this with a low code means the compiler wrote a
        // file the reader accepted: still a file that cannot mean anything.
        if (row.action < kActPluginBase) {
            error = Problem(L"BIN2013", row.plugin,
                            L"handler 表把内核码 " + std::to_wstring(row.action) +
                            L" 绑到了插件动词 “" + row.verb + L"” 上",
                            L"这是编译器的问题：重新 --compile 一次");
            return false;
        }
        // One verb, one code. Two rows naming the same plugin verb would make the
        // file ambiguous about which event a chart statement produces, and the
        // chart would play differently depending on which row the player walked
        // into first.
        for (std::size_t k = 0; k < i; ++k) {
            if (SameName(table[k].plugin, row.plugin) && SameName(table[k].verb, row.verb)) {
                error = Problem(L"PLG5007", row.plugin,
                                L"这份 .wmb 把动词 “" + row.plugin + L"." + row.verb +
                                L"” 绑到了两个码上（" + std::to_wstring(table[k].action) +
                                L" 和 " + std::to_wstring(row.action) + L"）",
                                L"一个动词只能有一个码：重新 --compile 一次");
                return false;
            }
        }
        Plugin* plugin = FindKnown(row.plugin);
        if (plugin == nullptr) {
            error = Problem(L"PLG5001", row.plugin,
                            L"这份 .wmb 把动词 “" + row.verb + L"” 交给插件 “" + row.plugin +
                            L"”，但程序里没有安装这个插件",
                            L"把那个插件放进 plugins\\ 并登记，或者重新编译一份不带它的谱面");
            return false;
        }
        const Entry* entry = nullptr;
        const EventDecl* decl = nullptr;
        for (const Entry& e : plugin->entries) {
            if (e.kind != Kind::Handler) {
                continue;
            }
            for (const EventDecl& d : e.events) {
                if (SameName(d.verb, row.verb)) {
                    entry = &e;
                    decl = &d;
                    break;
                }
            }
            if (entry != nullptr) {
                break;
            }
        }
        if (entry == nullptr || decl == nullptr || entry->handler == nullptr) {
            error = Problem(L"PLG5006", row.plugin,
                            L"这份 .wmb 要插件 “" + row.plugin + L"” 执行动词 “" + row.verb +
                            L"”，但装着的这个插件没有提供它",
                            L"换上编译时用的那个插件，或者用当前插件重新 --compile");
            return false;
        }
        if (VersionCode(plugin->version) < row.version) {
            PluginVersion want;
            want.parts.push_back(row.version / 100);
            want.parts.push_back(row.version % 100);
            want.any = false;
            error = Problem(L"PLG5003", row.plugin,
                            L"这份 .wmb 的 “" + row.verb + L"” 是按插件 “" + row.plugin + L"” 的 " +
                            DescribePluginVersion(want) + L" 编译的，装的是 " +
                            plugin->versionText,
                            L"换上满足要求的 DLL，或者用当前版本重新编译谱面");
            return false;
        }
        HandlerBinding binding;
        binding.action = row.action;
        binding.flags = decl->flags;
        binding.fn = entry->handler;
        binding.user = entry->user;
        binding.plugin = row.plugin;
        binding.verb = row.verb;
        out.push_back(std::move(binding));
    }
    return true;
}

const HandlerBinding* HandlerAt(std::uint16_t action) {
    for (const HandlerBinding& b : HandlerList()) {
        if (b.action == action) {
            return &b;
        }
    }
    return nullptr;
}

void ClearHandlers() { HandlerList().clear(); }

bool BindMethods(const std::vector<CompiledMethod>& table, std::wstring& error) {
    std::vector<MethodBinding>& out = MethodList();
    out.clear();
    for (std::size_t i = 0; i < table.size(); ++i) {
        const CompiledMethod& row = table[i];
        // The reader already refused a row below 0x10; reaching this anyway means
        // the compiler wrote a file whose method numbers reach into the kernel's.
        if (row.code < kOpkPluginBase) {
            error = Problem(L"BIN2014", row.plugin,
                            L"方法表把内核号 " + std::to_wstring(row.code) +
                            L" 绑到了插件方法 “" + row.name + L"” 上",
                            L"这是编译器的问题：重新 --compile 一次");
            return false;
        }
        for (std::size_t k = 0; k < i; ++k) {
            if (table[k].code == row.code) {
                error = Problem(L"PLG5007", row.plugin,
                                L"这份 .wmb 把两个方法绑到了同一个号 " +
                                std::to_wstring(row.code) + L" 上（“" + table[k].name +
                                L"” 和 “" + row.name + L"”）",
                                L"一个方法号只能有一个方法：重新 --compile 一次");
                return false;
            }
            if (SameName(table[k].plugin, row.plugin) && SameName(table[k].name, row.name)) {
                error = Problem(L"PLG5007", row.plugin,
                                L"这份 .wmb 把方法 “" + row.plugin + L"." + row.name +
                                L"” 绑到了两个号上（" + std::to_wstring(table[k].code) +
                                L" 和 " + std::to_wstring(row.code) + L"）",
                                L"一个方法只能有一个号：重新 --compile 一次");
                return false;
            }
        }
        Plugin* plugin = FindKnown(row.plugin);
        if (plugin == nullptr) {
            error = Problem(L"PLG5001", row.plugin,
                            L"这份 .wmb 把编译方法 “" + row.name + L"” 交给插件 “" +
                            row.plugin + L"”，但程序里没有安装这个插件",
                            L"把那个插件放进 plugins\\ 并登记，或者重新编译一份不带它的谱面");
            return false;
        }
        const Entry* entry = nullptr;
        for (const Entry& e : plugin->entries) {
            if (e.kind == Kind::Method && SameName(e.name, row.name)) {
                entry = &e;
                break;
            }
        }
        if (entry == nullptr || entry->drive == nullptr) {
            error = Problem(L"PLG5006", row.plugin,
                            L"这份 .wmb 要插件 “" + row.plugin + L"” 用方法 “" + row.name +
                            L"” 驱动事件，但装着的这个插件没有提供它",
                            L"换上编译时用的那个插件，或者用当前插件重新 --compile");
            return false;
        }
        if (VersionCode(plugin->version) < row.version) {
            PluginVersion want;
            want.parts.push_back(row.version / 100);
            want.parts.push_back(row.version % 100);
            want.any = false;
            error = Problem(L"PLG5003", row.plugin,
                            L"这份 .wmb 的 “" + row.name + L"” 是按插件 “" + row.plugin +
                            L"” 的 " + DescribePluginVersion(want) + L" 编译的，装的是 " +
                            plugin->versionText,
                            L"换上满足要求的 DLL，或者用当前版本重新编译谱面");
            return false;
        }
        MethodBinding binding;
        binding.code = row.code;
        binding.fn = entry->drive;
        binding.user = entry->user;
        binding.plugin = row.plugin;
        binding.method = row.name;
        out.push_back(std::move(binding));
    }
    return true;
}

const MethodBinding* MethodAt(std::uint8_t code) {
    for (const MethodBinding& b : MethodList()) {
        if (b.code == code) {
            return &b;
        }
    }
    return nullptr;
}

void ClearMethods() { MethodList().clear(); }

bool BuildShape(const std::wstring& name, const std::vector<std::pair<std::wstring,
                std::wstring>>& params, std::vector<platform::PathOp>& out,
                std::wstring& why) {
    const Entry* entry = Find(Kind::Shape, name);
    out.clear();
    if (entry == nullptr) {
        // Distinguish "no such shape" from "that shape belongs to a plugin the
        // chart did not declare": the second one is fixable in one line.
        for (const Plugin& plugin : Table()) {
            for (const Entry& e : plugin.entries) {
                if (e.kind == Kind::Shape && SameName(e.name, name)) {
                    why = L"形状 “" + name + L"” 由插件 “" + plugin.name +
                          L"” 提供，谱面最前面写 #plugin " + plugin.name;
                    return false;
                }
            }
        }
        why = L"不认识的形状 “" + name + L"”";
        return false;
    }

    std::vector<WmParam> raw;
    raw.reserve(params.size());
    for (const auto& p : params) {
        raw.push_back(WmParam{ p.first.c_str(), p.second.c_str() });
    }

    WmRequest request;
    request.name = entry->name.c_str();
    request.kind = static_cast<int>(Kind::Shape);
    request.params = raw.empty() ? nullptr : raw.data();
    request.paramCount = static_cast<int>(raw.size());
    request.stepMs = kDefaultStepMs;

    SinkState state;
    state.out = &out;
    state.plugin = OwnerOf(Kind::Shape, name);
    WmSink sink{};
    sink.user = &state;
    sink.move_to = &SinkMove;
    sink.line_to = &SinkLine;
    sink.quad_to = &SinkQuad;
    sink.cubic_to = &SinkCubic;
    sink.close_path = &SinkClose;
    sink.emit_number = &SinkNumber;
    sink.emit_chunk = &SinkChunk;
    sink.emit_text = nullptr;

    wchar_t message[512] = L"";
    WmError error{ message, static_cast<int>(std::size(message)) };

    const int ok = entry->expand(entry->user, &request, &sink, &error);
    if (ok == 0) {
        why = message[0] != L'\0' ? std::wstring(message)
                                  : L"形状 “" + name + L"” 的插件报告失败但没说原因";
        out.clear();
        return false;
    }
    if (out.empty()) {
        why = L"形状 “" + name + L"” 的插件没有画出任何东西";
        return false;
    }
    return true;
}

bool ExpandStatement(std::wstring_view name,
                     const std::vector<std::pair<std::wstring, std::wstring>>& params,
                     std::wstring& text, std::wstring& why) {
    text.clear();
    const Entry* entry = Find(Kind::Statement, name);
    if (entry == nullptr) {
        for (const Plugin& plugin : Table()) {
            for (const Entry& e : plugin.entries) {
                if (e.kind == Kind::Statement && SameName(e.name, name)) {
                    why = L"语句 “" + std::wstring(name) + L"” 由插件 “" + plugin.name +
                          L"” 提供，谱面最前面写 #plugin " + plugin.name;
                    return false;
                }
            }
        }
        why = L"不认识的语句 “" + std::wstring(name) + L"”";
        return false;
    }

    // The plugin gets the arguments as written: it owns this verb's syntax, so
    // the kernel does not try to be clever about which names are legal.
    std::vector<WmParam> raw;
    raw.reserve(params.size());
    for (const auto& p : params) {
        raw.push_back(WmParam{ p.first.c_str(), p.second.c_str() });
    }

    WmRequest request;
    request.name = entry->name.c_str();
    request.kind = static_cast<int>(Kind::Statement);
    request.params = raw.empty() ? nullptr : raw.data();
    request.paramCount = static_cast<int>(raw.size());
    request.stepMs = kDefaultStepMs;

    SinkState state;
    state.plugin = OwnerOf(Kind::Statement, name);
    WmSink sink{};
    sink.user = &state;
    sink.move_to = &SinkMove;
    sink.line_to = &SinkLine;
    sink.quad_to = &SinkQuad;
    sink.cubic_to = &SinkCubic;
    sink.close_path = &SinkClose;
    sink.emit_number = &SinkNumber;
    sink.emit_chunk = &SinkChunk;
    sink.emit_text = &SinkText;

    wchar_t message[512] = L"";
    WmError error{ message, static_cast<int>(std::size(message)) };

    const int ok = entry->expand(entry->user, &request, &sink, &error);
    if (ok == 0) {
        why = message[0] != L'\0' ? std::wstring(message)
                                  : L"语句 “" + std::wstring(name) +
                                        L"” 的插件报告失败但没说原因";
        return false;
    }
    if (state.text.empty()) {
        why = L"语句 “" + std::wstring(name) + L"” 的插件什么也没展开（它得写出等价的语句）";
        return false;
    }
    text = std::move(state.text);
    return true;
}

bool ExpandTrack(std::wstring_view name,
                 const std::vector<std::pair<std::wstring, std::wstring>>& params,
                 double stepMs, std::vector<std::vector<double>>& moves,
                 std::vector<std::vector<double>>& sizes, std::wstring& why,
                 std::wstring& code) {
    moves.clear();
    sizes.clear();
    why.clear();
    code.clear();
    const Entry* entry = Find(Kind::Track, name);
    if (entry == nullptr) {
        const std::wstring owner = TrackOwner(name);
        if (!owner.empty()) {
            why = L"语句 “" + std::wstring(name) + L"” 由插件 “" + owner +
                  L"” 提供，谱面最前面写 #plugin " + owner;
        } else {
            why = L"不认识的语句 “" + std::wstring(name) + L"”";
        }
        return false;
    }

    std::vector<WmParam> raw;
    raw.reserve(params.size());
    for (const auto& p : params) {
        raw.push_back(WmParam{ p.first.c_str(), p.second.c_str() });
    }

    WmRequest request;
    request.name = entry->name.c_str();
    request.kind = static_cast<int>(Kind::Track);
    request.params = raw.empty() ? nullptr : raw.data();
    request.paramCount = static_cast<int>(raw.size());
    // The table resolution belongs to the kernel; a plugin that emits one row per
    // step reads it here instead of picking its own number.
    request.stepMs = (stepMs > 0.0) ? stepMs : kDefaultStepMs;
    // The chart's own unit rules, so a track verb can take `4s` and `120px`
    // without re-implementing `Units`, `BPM` and `CoordUnits`.
    request.units = UnitService();

    SinkState state;
    state.moves = &moves;
    state.sizes = &sizes;
    state.plugin = OwnerOf(Kind::Track, name);
    WmSink sink{};
    sink.user = &state;
    sink.emit_motion = &SinkMotion;

    wchar_t message[512] = L"";
    WmError error{ message, static_cast<int>(std::size(message)), nullptr };

    const int ok = entry->expand(entry->user, &request, &sink, &error);
    if (ok == 0) {
        why = message[0] != L'\0' ? std::wstring(message)
                                  : L"语句 “" + std::wstring(name) +
                                        L"” 的插件报告失败但没说原因";
        // A plugin may name the code it fails under, but only from the kernel's
        // table: quoting "WM3002" keeps a moved verb reporting as it always did,
        // while an invented code is dropped rather than printed.
        if (error.code != nullptr && diag::FindCode(error.code) != nullptr) {
            code = error.code;
        }
        moves.clear();
        sizes.clear();
        return false;
    }
    if (!state.trackProblem.empty()) {
        why = state.trackProblem;
        moves.clear();
        sizes.clear();
        return false;
    }
    if (moves.empty() && sizes.empty()) {
        why = L"语句 “" + std::wstring(name) + L"” 的插件没有交出任何动作";
        return false;
    }
    return true;
}

} // namespace wmove::plugins