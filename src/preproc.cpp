#include "preproc.h"

#include "comments.h"
#include "diagnostics.h"
#include "platform/file.h"
#include "platform/system.h"

#include <algorithm>
#include <cwctype>
#include <map>
#include <set>

namespace wmove {
namespace preproc {
namespace {

// ---- small text helpers ---------------------------------------------------

void Trim(std::wstring& s) {
    size_t b = 0;
    while (b < s.size() && std::iswspace(s[b]) != 0) {
        ++b;
    }
    size_t e = s.size();
    while (e > b && std::iswspace(s[e - 1]) != 0) {
        --e;
    }
    s = s.substr(b, e - b);
}

std::wstring Trimmed(const std::wstring& s) {
    std::wstring r = s;
    Trim(r);
    return r;
}

std::wstring Lower(const std::wstring& s) {
    std::wstring r = s;
    for (wchar_t& c : r) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return r;
}

bool IsIdentStart(wchar_t c) {
    return (c >= L'a' && c <= L'z') || (c >= L'A' && c <= L'Z') || c == L'_';
}

bool IsIdentChar(wchar_t c) {
    return IsIdentStart(c) || (c >= L'0' && c <= L'9');
}

bool IsIdentifier(const std::wstring& s) {
    if (s.empty() || !IsIdentStart(s[0])) {
        return false;
    }
    for (wchar_t c : s) {
        if (!IsIdentChar(c)) {
            return false;
        }
    }
    return true;
}

std::wstring DirOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? std::wstring() : path.substr(0, slash);
}

// A plugin name is a name, not a language identifier: `star-pack` and
// `studio.glow` are both fine, they only have to start like an identifier so a
// name can never be confused with a number or an operator.
bool IsPluginName(const std::wstring& s) {
    if (s.empty() || !IsIdentStart(s[0])) {
        return false;
    }
    for (wchar_t c : s) {
        if (!IsIdentChar(c) && c != L'-' && c != L'.') {
            return false;
        }
    }
    return true;
}

// Splits a `#plugin` list on the commas that are not inside "( … )", so a
// version like (>=1.0) stays one entry.
std::vector<std::wstring> SplitPluginList(const std::wstring& s) {
    std::vector<std::wstring> parts;
    std::wstring cur;
    int depth = 0;
    for (wchar_t ch : s) {
        if (ch == L'(') {
            ++depth;
        } else if (ch == L')' && depth > 0) {
            --depth;
        }
        if (ch == L',' && depth == 0) {
            parts.push_back(cur);
            cur.clear();
            continue;
        }
        cur.push_back(ch);
    }
    if (!Trimmed(cur).empty() || !parts.empty()) {
        parts.push_back(cur);
    }
    return parts;
}

std::wstring NameOf(const std::wstring& path) {
    const size_t slash = path.find_last_of(L"\\/");
    return (slash == std::wstring::npos) ? path : path.substr(slash + 1);
}

bool IsAbsolute(const std::wstring& path) {
    if (path.size() >= 2 && (path[0] == L'\\' || path[0] == L'/') &&
        (path[1] == L'\\' || path[1] == L'/')) {
        return true;
    }
    return path.size() >= 3 && path[1] == L':' &&
           (path[2] == L'\\' || path[2] == L'/');
}

// Comments are C/C++ style only (see comments.h); `#` starts a directive.
std::wstring StripComment(const std::wstring& s) {
    std::wstring line = s;
    CommentScanner scanner;
    scanner.Strip(line);
    return line;
}

std::vector<std::wstring> SplitLines(const std::wstring& text) {
    std::vector<std::wstring> lines;
    size_t pos = 0;
    while (true) {
        const size_t nl = text.find(L'\n', pos);
        std::wstring line = text.substr(pos, (nl == std::wstring::npos)
                                                 ? std::wstring::npos
                                                 : nl - pos);
        if (!line.empty() && line.back() == L'\r') {
            line.pop_back();
        }
        lines.push_back(std::move(line));
        if (nl == std::wstring::npos) {
            break;
        }
        pos = nl + 1;
    }
    return lines;
}

// ---- preprocessor state ---------------------------------------------------

// One `using` line. `member` empty means the whole module is in scope.
struct UsingEntry {
    std::wstring module;
    std::wstring member;
};

struct Scope {
    std::vector<UsingEntry> usings;
    std::vector<std::pair<std::wstring, std::wstring>> aliases;   // alias -> module
};

struct Ctx {
    Result                                out;
    std::map<std::wstring, ObjectDef>     objects;      // key: "name" or "module::name"
    std::map<std::wstring, std::wstring>  modulePaths;  // module -> absolute path
    std::set<std::wstring>                included;     // absolute paths already inlined
    std::vector<Scope>                    scopes;       // [0] = file scope
    std::vector<std::wstring>             libDirs;
    std::vector<std::wstring>             stack;        // include chain, for cycles
    std::wstring                          entryPath;
};

std::wstring Err(const Origin& origin, const std::wstring& what) {
    const std::wstring where = origin.file.empty() ? std::wstring() : origin.file + L" ";
    return where + L"第 " + std::to_wstring(origin.line) + L" 行：" + what;
}

void Emit(Ctx& c, const std::wstring& line, const Origin& origin) {
    c.out.text += line;
    c.out.text.push_back(L'\n');
    c.out.origins.push_back(origin);
}

// ---- name resolution ------------------------------------------------------

std::wstring ResolveModule(const Ctx& c, const std::wstring& name) {
    for (auto it = c.scopes.rbegin(); it != c.scopes.rend(); ++it) {
        for (auto a = it->aliases.rbegin(); a != it->aliases.rend(); ++a) {
            if (a->first == name) {
                return a->second;
            }
        }
    }
    return name;
}

const ObjectDef* FindQualified(const Ctx& c, const std::wstring& module,
                               const std::wstring& member) {
    const auto it = c.objects.find(module + L"::" + member);
    return (it == c.objects.end()) ? nullptr : &it->second;
}

// A bare name: the innermost `using` wins, then the module-less table. C++
// resolves names the same way, which is what makes `using` predictable.
const ObjectDef* FindBare(const Ctx& c, const std::wstring& name) {
    for (auto it = c.scopes.rbegin(); it != c.scopes.rend(); ++it) {
        for (auto u = it->usings.rbegin(); u != it->usings.rend(); ++u) {
            if (!u->member.empty() && u->member != name) {
                continue;
            }
            if (const ObjectDef* d = FindQualified(c, u->module, name)) {
                return d;
            }
        }
    }
    const auto it = c.objects.find(name);
    return (it == c.objects.end()) ? nullptr : &it->second;
}

// Rewrites every object reference in `line` into its canonical `module::name`
// form, so the layers above only ever see one spelling per object. Text inside
// string literals is never touched. Inside a module file, a bare name also
// resolves to that module's own objects, the way a class sees its own members.
std::wstring Qualify(Ctx& c, const std::wstring& line, const std::wstring& homeModule,
                     bool& changed) {
    std::wstring out;
    size_t i = 0;
    changed = false;
    while (i < line.size()) {
        const wchar_t ch = line[i];
        if (ch == L'"' || ch == L'\'') {
            const wchar_t quote = ch;
            out.push_back(ch);
            ++i;
            while (i < line.size()) {
                out.push_back(line[i]);
                if (line[i] == L'\\' && i + 1 < line.size()) {
                    out.push_back(line[i + 1]);
                    i += 2;
                    continue;
                }
                if (line[i] == quote) {
                    ++i;
                    break;
                }
                ++i;
            }
            continue;
        }
        if (!IsIdentStart(ch)) {
            out.push_back(ch);
            ++i;
            continue;
        }

        const size_t nameStart = i;
        while (i < line.size() && IsIdentChar(line[i])) {
            ++i;
        }
        const std::wstring first = line.substr(nameStart, i - nameStart);

        // `module::name` — the module part may be an alias.
        if (i + 1 < line.size() && line[i] == L':' && line[i + 1] == L':') {
            size_t k = i + 2;
            while (k < line.size() && IsIdentChar(line[k])) {
                ++k;
            }
            const std::wstring member = line.substr(i + 2, k - (i + 2));
            const std::wstring module = ResolveModule(c, first);
            if (!member.empty() && FindQualified(c, module, member) != nullptr) {
                out += module + L"::" + member;
                changed = true;
                i = k;
                continue;
            }
            out += first + L"::" + member;
            i = k;
            continue;
        }

        if (const ObjectDef* d = FindBare(c, first)) {
            out += d->fullName;
            changed = true;
            continue;
        }
        if (!homeModule.empty()) {
            if (const ObjectDef* own = FindQualified(c, homeModule, first)) {
                out += own->fullName;
                changed = true;
                continue;
            }
        }
        out += first;
    }
    return out;
}

// ---- directives -----------------------------------------------------------

// Unbalanced parentheses mean a definition continues on the next line, exactly
// like the multi-line `createObject(…)` calls a chart is allowed to write.
int ParenDepth(const std::wstring& s) {
    int depth = 0;
    bool inQuote = false;
    for (wchar_t ch : s) {
        if (ch == L'"') {
            inQuote = !inQuote;
        } else if (!inQuote && ch == L'(') {
            ++depth;
        } else if (!inQuote && ch == L')') {
            --depth;
        }
    }
    return depth;
}

// `#define name=generateFunction(args…)` — one object, not a macro.
bool ParseDefine(const std::wstring& rest, std::wstring& name,
                 std::wstring& generator, std::wstring& args) {
    const size_t eq = rest.find(L'=');
    if (eq == std::wstring::npos) {
        return false;
    }
    name = Trimmed(rest.substr(0, eq));
    if (!IsIdentifier(name)) {
        return false;
    }
    const std::wstring call = Trimmed(StripComment(rest.substr(eq + 1)));
    const size_t open = call.find(L'(');
    if (open == std::wstring::npos || call.empty() || call.back() != L')') {
        return false;
    }
    generator = Trimmed(call.substr(0, open));
    if (!IsIdentifier(generator)) {
        return false;
    }
    args = Trimmed(call.substr(open + 1, call.size() - open - 2));
    return true;
}

bool ResolveInclude(Ctx& c, const std::wstring& spec, bool angled,
                    const std::wstring& fromDir, std::wstring& path) {
    std::vector<std::wstring> names{ spec };
    if (NameOf(spec).find(L'.') == std::wstring::npos) {
        names.push_back(spec + L".wmc");
    }
    if (IsAbsolute(spec)) {
        for (const std::wstring& n : names) {
            const std::wstring candidate = platform::AbsolutePath(n);
            if (platform::FileExists(candidate)) {
                path = candidate;
                return true;
            }
        }
        return false;
    }
    std::vector<std::wstring> dirs;
    if (!angled) {
        dirs.push_back(fromDir);
    }
    for (const std::wstring& d : c.libDirs) {
        dirs.push_back(d);
    }
    for (const std::wstring& d : dirs) {
        for (const std::wstring& n : names) {
            const std::wstring candidate =
                platform::AbsolutePath(platform::JoinPath(d, n));
            if (platform::FileExists(candidate)) {
                path = candidate;
                return true;
            }
        }
    }
    return false;
}

// `using namespace core;` / `using core::purple;` / `using core as c;`
bool ParseUsing(Ctx& c, const std::wstring& rest, const Origin& origin,
                std::wstring& error) {
    std::wstring body = Trimmed(StripComment(rest));
    if (body.empty()) {
        error = Err(origin, L"using 后面要写 namespace 模块 / 模块::名字 / 模块 as 别名");
        return false;
    }
    Scope& scope = c.scopes.back();

    const std::wstring lowered = Lower(body);
    if (lowered.rfind(L"namespace", 0) == 0 &&
        (body.size() > 9 && std::iswspace(body[9]) != 0)) {
        std::wstring module = Trimmed(body.substr(9));
        const size_t semi = module.find(L';');
        if (semi != std::wstring::npos) {
            module = Trimmed(module.substr(0, semi));
        }
        const std::wstring resolved = ResolveModule(c, module);
        if (c.modulePaths.find(resolved) == c.modulePaths.end()) {
            error = Err(origin, L"没有这个模块：“" + module + L"”");
            return false;
        }
        scope.usings.push_back(UsingEntry{ resolved, L"" });
        return true;
    }

    const size_t asPos = lowered.find(L" as ");
    if (asPos != std::wstring::npos) {
        std::wstring module = Trimmed(body.substr(0, asPos));
        std::wstring alias = Trimmed(body.substr(asPos + 4));
        const size_t semi = alias.find(L';');
        if (semi != std::wstring::npos) {
            alias = Trimmed(alias.substr(0, semi));
        }
        if (!IsIdentifier(alias)) {
            error = Err(origin, L"using as 的别名要是一个标识符");
            return false;
        }
        const std::wstring resolved = ResolveModule(c, module);
        if (c.modulePaths.find(resolved) == c.modulePaths.end()) {
            error = Err(origin, L"没有这个模块：“" + module + L"”");
            return false;
        }
        scope.aliases.emplace_back(alias, resolved);
        return true;
    }

    const size_t sep = body.find(L"::");
    if (sep == std::wstring::npos) {
        error = Err(origin, L"using 后面要写 namespace 模块、模块::名字，或者 模块 as 别名");
        return false;
    }
    std::wstring module = Trimmed(body.substr(0, sep));
    std::wstring member = Trimmed(body.substr(sep + 2));
    const size_t semi = member.find(L';');
    if (semi != std::wstring::npos) {
        member = Trimmed(member.substr(0, semi));
    }
    const std::wstring resolved = ResolveModule(c, module);
    if (c.modulePaths.find(resolved) == c.modulePaths.end()) {
        error = Err(origin, L"没有这个模块：“" + module + L"”");
        return false;
    }
    if (FindQualified(c, resolved, member) == nullptr) {
        error = Err(origin, L"模块 “" + resolved + L"” 里没有 “" + member + L"”");
        return false;
    }
    scope.usings.push_back(UsingEntry{ resolved, member });
    return true;
}

// ---- file walking ---------------------------------------------------------

bool ProcessText(Ctx& c, const std::wstring& text, const std::wstring& absPath,
                 const std::wstring& display, bool isEntry, std::wstring& error) {
    c.stack.push_back(absPath);
    c.scopes.push_back(Scope{});
    const size_t scopeBase = c.scopes.size();

    std::wstring moduleName;
    bool seenStatement = false;
    std::vector<std::wstring> lines = SplitLines(text);
    // Comments are cut here, once, so a directive is recognised on what is left
    // and the parser below never sees a comment at all.
    CommentScanner comments;

    for (size_t n = 0; n < lines.size(); ++n) {
        const Origin origin{ isEntry ? std::wstring() : display, n + 1 };
        comments.Strip(lines[n]);
        const std::wstring trimmed = Trimmed(lines[n]);

        if (!trimmed.empty() && trimmed[0] == L'#') {
            std::wstring rest = trimmed.substr(1);
            const size_t sep = rest.find_first_of(L" \t");
            const std::wstring keyword =
                Lower(Trimmed(sep == std::wstring::npos ? rest : rest.substr(0, sep)));
            const std::wstring args =
                (sep == std::wstring::npos) ? std::wstring() : Trimmed(rest.substr(sep));

            if (keyword == L"module") {
                std::wstring name = Trimmed(args);
                if (!IsIdentifier(name)) {
                    error = Err(origin, L"#module 后面要跟一个模块名");
                    return false;
                }
                if (!moduleName.empty()) {
                    error = Err(origin, L"这个文件已经声明过 #module " + moduleName);
                    return false;
                }
                if (seenStatement) {
                    error = Err(origin, L"#module 必须写在文件最前面（任何语句之前）");
                    return false;
                }
                const auto it = c.modulePaths.find(name);
                if (it != c.modulePaths.end() && it->second != absPath) {
                    error = Err(origin, L"模块名 “" + name + L"” 已经被占用了");
                    return false;
                }
                c.modulePaths[name] = absPath;
                moduleName = name;
                Emit(c, L"", origin);
                continue;
            }

            if (keyword == L"include") {
                std::wstring spec = Trimmed(StripComment(args));
                bool angled = false;
                if (spec.size() >= 2 && spec.front() == L'"' && spec.back() == L'"') {
                    spec = spec.substr(1, spec.size() - 2);
                } else if (spec.size() >= 2 && spec.front() == L'<' && spec.back() == L'>') {
                    spec = spec.substr(1, spec.size() - 2);
                    angled = true;
                } else {
                    error = Err(origin,
                                L"#include 要写成 #include \"文件名\" 或 #include <库名>");
                    return false;
                }
                std::wstring path;
                if (!ResolveInclude(c, spec, angled, DirOf(absPath), path)) {
                    error = Err(origin, angled
                                           ? L"库目录里找不到 “" + spec + L"”"
                                           : L"找不到文件 “" + spec + L"”（相对于 " +
                                                 display + L"）");
                    return false;
                }
                if (std::find(c.stack.begin(), c.stack.end(), path) != c.stack.end()) {
                    error = Err(origin, L"循环包含：“" + spec + L"”");
                    return false;
                }
                Emit(c, L"", origin);
                if (c.included.count(path) != 0) {
                    continue;   // include-once, like a header guard
                }
                c.included.insert(path);
                std::vector<char> bytes;
                std::wstring readError;
                if (!platform::ReadAllBytes(path, bytes, readError)) {
                    error = Err(origin, L"打不开文件：" + path);
                    return false;
                }
                const std::wstring included = platform::DecodeText(bytes);
                if (included.empty()) {
                    error = Err(origin, L"“" + spec + L"” 无法按 UTF-8 或本地编码解码");
                    return false;
                }
                c.out.included.push_back(spec);
                if (!ProcessText(c, included, path, spec, false, error)) {
                    return false;
                }
                continue;
            }

            if (keyword == L"define") {
                std::wstring spec = args;
                size_t consumed = 0;
                while (ParenDepth(StripComment(spec)) > 0 && n + consumed + 1 < lines.size()) {
                    ++consumed;
                    spec += L" " + Trimmed(StripComment(lines[n + consumed]));
                }
                if (ParenDepth(StripComment(spec)) != 0) {
                    error = Err(origin, L"#define 的括号没有闭合");
                    return false;
                }
                std::wstring name;
                std::wstring generator;
                std::wstring callArgs;
                if (!ParseDefine(spec, name, generator, callArgs)) {
                    error = Err(origin, L"#define 要写成 #define 名字=生成函数(参数…)，"
                                        L"例如 #define purple=createColor(type: pure, rgb: \"#A78BFA\")");
                    return false;
                }
                ObjectDef def;
                def.name = name;
                // The generators are `createColor` / `createObject` / `createShape` /
                // `createWindow` / `createClock`; the old `addXxx` spelling is gone.
                const std::wstring gen = Lower(generator);
                if (gen.rfind(L"add", 0) == 0 &&
                    (gen == L"add" || gen == L"addcolor" || gen == L"add_color" ||
                     gen == L"addobject" || gen == L"add_object" || gen == L"addshape" ||
                     gen == L"add_shape" || gen == L"addwindow" || gen == L"add_window" ||
                     gen == L"addclock" || gen == L"add_clock")) {
                    error = Err(origin, L"生成函数改名了：#define 里写 createColor / "
                                         L"createObject / createShape / createWindow / "
                                         L"createClock，不再是 add 开头");
                    return false;
                }
                def.module = moduleName;
                def.fullName = moduleName.empty() ? name : moduleName + L"::" + name;
                def.generator = generator;
                // Names inside the definition are resolved where the definition
                // lives, not where it is used.
                bool qualified = false;
                def.args = Qualify(c, callArgs, moduleName, qualified);
                def.file = display;
                def.line = n + 1;
                if (c.objects.count(def.fullName) != 0) {
                    error = Err(origin, L"“" + def.fullName + L"” 重复定义了");
                    return false;
                }
                c.out.objects.push_back(def);
                c.objects[def.fullName] = def;
                for (size_t k = 0; k <= consumed; ++k) {
                    Emit(c, L"", Origin{ origin.file, origin.line + k });
                }
                n += consumed;
                continue;
            }

            if (keyword == L"using") {
                if (!ParseUsing(c, args, origin, error)) {
                    return false;
                }
                Emit(c, L"", origin);
                continue;
            }

            if (keyword == L"plugin") {
                // `#plugin glow(1.2+), star-pack` — one line may name several.
                // The version text is kept verbatim; whether it is satisfied is
                // the loader's business, because only the loader knows what is
                // installed. Declaring is what makes a plugin loadable at all.
                //
                // Every message here carries the column the author has to look
                // at: the `#`, or the name inside the list, never the whole line.
                size_t indent = 0;
                while (indent < lines[n].size() && std::iswspace(lines[n][indent]) != 0) {
                    ++indent;
                }
                size_t cursor = indent;
                if (seenStatement) {
                    error = diag::Raise(L"PRE3001", origin.line, indent + 1, L"#plugin",
                                        L"#plugin 要写在文件最前面（任何语句之前）",
                                        L"把这条挪到 #module 之后、第一条语句之前",
                                        origin.file);
                    return false;
                }
                if (Trimmed(args).empty()) {
                    error = diag::Raise(L"PRE3002", origin.line, indent + 1, L"#plugin",
                                        L"这里没有写插件名",
                                        L"写成 #plugin glow(1.2+)，几个插件就用逗号隔开",
                                        origin.file);
                    return false;
                }
                for (const std::wstring& raw : SplitPluginList(args)) {
                    const std::wstring entry = Trimmed(raw);
                    size_t at = lines[n].find(entry, cursor);
                    if (at == std::wstring::npos) {
                        at = cursor;
                    }
                    cursor = at + entry.size();
                    if (entry.empty()) {
                        error = diag::Raise(L"PRE3002", origin.line, at + 1,
                                            L"#plugin 的列表", L"列表里有一个空项，逗号后面什么都没写",
                                            L"删掉多余的逗号，或者补上插件名", origin.file);
                        return false;
                    }
                    PluginRequirement need;
                    need.file = origin.file;
                    need.line = origin.line;
                    need.column = at + 1;
                    const size_t paren = entry.find(L'(');
                    if (paren == std::wstring::npos) {
                        need.name = entry;
                    } else {
                        if (entry.back() != L')') {
                            error = diag::Raise(L"PRE3004", origin.line, at + 1, entry,
                                                L"版本只能写成 1.2 或 1.2+（+ 表示不低于）",
                                                L"把括号补上：glow(1.2)", origin.file);
                            return false;
                        }
                        need.name = Trimmed(entry.substr(0, paren));
                        need.version = Trimmed(entry.substr(paren + 1,
                                                           entry.size() - paren - 2));
                    }
                    if (!IsPluginName(need.name)) {
                        error = diag::Raise(L"PRE3003", origin.line, at + 1, need.name,
                                            L"插件名要以字母开头，只能有字母、数字、下划线、"
                                            L"短横线和点",
                                            L"例如 glow、star-pack", origin.file);
                        return false;
                    }
                    // A version that does not parse is a typo, and the line that
                    // wrote it is the only place that can say so cheaply.
                    PluginVersion parsed;
                    if (!ParsePluginVersion(need.version, parsed)) {
                        error = diag::Raise(L"PRE3004", origin.line, at + 1, entry,
                                            L"版本只能写成 1.2 或 1.2+（+ 表示不低于）",
                                            L"把括号里的版本改成 1.2 或 1.2+", origin.file);
                        return false;
                    }
                    for (const PluginRequirement& seen : c.out.plugins) {
                        if (seen.name == need.name) {
                            error = diag::Raise(L"PRE3005", origin.line, at + 1, need.name,
                                                L"这个插件已经声明过了",
                                                L"删掉重复的那一条", origin.file);
                            return false;
                        }
                    }
                    c.out.plugins.push_back(need);
                }
                Emit(c, L"", origin);
                continue;
            }

            // `#` no longer starts a comment. Anything left over is a typo, and
            // silently dropping it would delete a statement instead of saying so.
            error = Err(origin, L"未知的 # 指令 “#" + keyword +
                                    L"”；可用的是 #module / #include / #define / #plugin / "
                                    L"#using，注释请用 // 或 /* */");
            return false;
        }

        // `using` is a keyword of the language itself, so it is written without `#`.
        {
            const size_t wordEnd = trimmed.find_first_of(L" \t");
            const std::wstring word =
                Lower(Trimmed(wordEnd == std::wstring::npos ? trimmed
                                                            : trimmed.substr(0, wordEnd)));
            if (word == L"using") {
                const std::wstring rest =
                    (wordEnd == std::wstring::npos) ? std::wstring()
                                                    : trimmed.substr(wordEnd);
                if (!ParseUsing(c, rest, origin, error)) {
                    return false;
                }
                Emit(c, L"", origin);
                continue;
            }
        }

        if (!trimmed.empty()) {
            seenStatement = true;
            if (!isEntry) {
                error = Err(origin, L"被包含的文件只能写 #module / #include / #define / using，"
                                    L"不能写谱面语句");
                return false;
            }
        }

        // Braces open and close `using` scopes, exactly like C++ blocks.
        if (trimmed == L"}") {
            if (c.scopes.size() > scopeBase) {
                c.scopes.pop_back();
            }
            Emit(c, lines[n], origin);
            continue;
        }
        if (trimmed == L"{") {
            c.scopes.push_back(Scope{});
            Emit(c, lines[n], origin);
            continue;
        }
        if (trimmed == L"}~>{") {
            if (c.scopes.size() > scopeBase) {
                c.scopes.pop_back();
            }
            c.scopes.push_back(Scope{});
            Emit(c, lines[n], origin);
            continue;
        }

        bool changed = false;
        const std::wstring line = Qualify(c, lines[n], moduleName, changed);
        Emit(c, line, origin);
    }

    if (!isEntry && moduleName.empty()) {
        Origin o{ display, 1 };
        error = Err(o, L"被包含的文件必须以 #module 模块名 开头");
        return false;
    }

    c.scopes.pop_back();
    c.stack.pop_back();
    return true;
}

void BuildLibraryPath(Ctx& c) {
    const std::wstring exeDir = platform::ExecutableDir();
    if (!exeDir.empty()) {
        c.libDirs.push_back(platform::JoinPath(exeDir, L"lib"));
    }
    const std::wstring entryDir = DirOf(c.entryPath);
    if (!entryDir.empty()) {
        c.libDirs.push_back(platform::JoinPath(entryDir, L"lib"));
    }
    const std::wstring env = platform::EnvironmentVariable(L"WINDOWS_MOVE_PATH");
    size_t pos = 0;
    while (pos < env.size()) {
        size_t sep = env.find(L';', pos);
        if (sep == std::wstring::npos) {
            sep = env.size();
        }
        const std::wstring dir = Trimmed(env.substr(pos, sep - pos));
        if (!dir.empty()) {
            c.libDirs.push_back(dir);
        }
        pos = sep + 1;
    }
}

} // namespace

bool RunText(const std::wstring& text, const std::wstring& entryPath,
             Result& out, std::wstring& error) {
    Ctx c;
    c.entryPath = entryPath.empty() ? std::wstring(L"chart.wmc")
                                    : platform::AbsolutePath(entryPath);
    // Diagnostics quote `第 N 行` today and a path plus a caret tomorrow; only
    // this knows which file is the entry chart after includes were flattened.
    diag::SetEntryFile(platform::FileExists(c.entryPath) ? c.entryPath : std::wstring(),
                       NameOf(c.entryPath));
    BuildLibraryPath(c);
    c.included.insert(c.entryPath);

    if (!ProcessText(c, text, c.entryPath, NameOf(c.entryPath), true, error)) {
        return false;
    }
    out = c.out;
    out.included.insert(out.included.begin(), NameOf(c.entryPath));
    return true;
}

bool Run(const std::wstring& entryPath, Result& out, std::wstring& error) {
    Ctx c;
    c.entryPath = platform::AbsolutePath(entryPath);
    diag::SetEntryFile(c.entryPath, NameOf(c.entryPath));
    BuildLibraryPath(c);
    c.included.insert(c.entryPath);

    std::vector<char> bytes;
    std::wstring readError;
    if (!platform::ReadAllBytes(c.entryPath, bytes, readError)) {
        Origin o{ L"", 0 };
        error = Err(o, L"打不开谱面：" + entryPath);
        return false;
    }
    const std::wstring text = platform::DecodeText(bytes);
    if (text.empty()) {
        Origin o{ L"", 0 };
        error = Err(o, L"文件内容无法按 UTF-8 或本地编码解码");
        return false;
    }
    if (!ProcessText(c, text, c.entryPath, NameOf(c.entryPath), true, error)) {
        return false;
    }
    out = c.out;
    out.included.insert(out.included.begin(), NameOf(c.entryPath));
    return true;
}

} // namespace preproc
} // namespace wmove