#include "plugins.h"

#include <algorithm>
#include <cwchar>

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

bool SameName(std::wstring_view a, std::wstring_view b) { return a == b; }

Plugin* FindKnown(std::wstring_view name) {
    for (Plugin& p : Table()) {
        if (SameName(p.name, name)) {
            return &p;
        }
    }
    return nullptr;
}

std::wstring Where(const PluginRequirement& need) {
    std::wstring where = L"“" + need.name + L"”";
    if (!need.file.empty()) {
        where += L"（" + need.file;
        if (need.line != 0) {
            where += L":" + std::to_wstring(need.line);
        }
        where += L"）";
    }
    return where;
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
    }
    return L"?";
}

bool AddBuiltin(const WmPluginInfo& info, std::wstring& error) {
    if (info.abi != WMOVE_PLUGIN_ABI) {
        error = L"插件 ABI 版本不对（插件是 " + std::to_wstring(info.abi) + L"，程序是 " +
                std::to_wstring(WMOVE_PLUGIN_ABI) + L"）";
        return false;
    }
    if (info.name == nullptr || info.name[0] == L'\0') {
        error = L"插件没有名字";
        return false;
    }
    if (info.entries == nullptr || info.entryCount <= 0) {
        error = L"插件 “" + std::wstring(info.name) + L"” 没有提供任何扩展点";
        return false;
    }
    if (FindKnown(info.name) != nullptr) {
        error = L"插件 “" + std::wstring(info.name) + L"” 重复注册";
        return false;
    }

    Plugin plugin;
    plugin.name = info.name;
    plugin.versionText = info.version != nullptr ? info.version : L"";
    if (!ParsePluginVersion(plugin.versionText, plugin.version)) {
        error = L"插件 “" + plugin.name + L"” 的版本 “" + plugin.versionText + L"” 看不懂";
        return false;
    }
    plugin.abi = info.abi;
    plugin.origin = L"built in";

    for (int i = 0; i < info.entryCount; ++i) {
        const WmEntry& raw = info.entries[i];
        if (raw.name == nullptr || raw.name[0] == L'\0') {
            error = L"插件 “" + plugin.name + L"” 有一个扩展点没写名字";
            return false;
        }
        if (raw.expand == nullptr) {
            // The whole bargain rests on this: a plugin that cannot bake cannot
            // be carried into a .wmb, so it is not accepted at all.
            error = L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                    L"” 没有提供 expand（编译期烘焙），插件必须自己完成这件事";
            return false;
        }
        Entry entry;
        entry.name = raw.name;
        entry.kind = static_cast<Kind>(raw.kind);
        if (entry.kind != Kind::Shape && entry.kind != Kind::Style &&
            entry.kind != Kind::Template && entry.kind != Kind::Statement &&
            entry.kind != Kind::Render) {
            error = L"插件 “" + plugin.name + L"” 的 “" + raw.name + L"” 类型编号 " +
                    std::to_wstring(raw.kind) + L" 不认识";
            return false;
        }
        if (entry.kind == Kind::Render && raw.render == nullptr) {
            error = L"插件 “" + plugin.name + L"” 的 “" + raw.name +
                    L"” 声明成 render 却没有 render 函数";
            return false;
        }
        entry.user = raw.user;
        entry.expand = raw.expand;
        entry.render = raw.render;
        for (const Entry& seen : plugin.entries) {
            if (seen.kind == entry.kind && SameName(seen.name, entry.name)) {
                error = L"插件 “" + plugin.name + L"” 重复提供 " +
                        std::wstring(KindName(entry.kind)) + L"." + entry.name;
                return false;
            }
        }
        plugin.entries.push_back(std::move(entry));
    }
    plugin.read_chunk = info.read_chunk;

    Table().push_back(std::move(plugin));
    return true;
}

std::size_t Known() { return Table().size(); }

std::vector<Plugin> List() { return Table(); }

bool Activate(const std::vector<PluginRequirement>& needs, std::wstring& error) {
    RegisterBuiltins();
    Active().clear();
    ClearChunks();
    for (const PluginRequirement& need : needs) {
        const Plugin* plugin = nullptr;
        for (const Plugin& p : Table()) {
            if (SameName(p.name, need.name)) {
                plugin = &p;
                break;
            }
        }
        if (plugin == nullptr) {
            error = L"插件 " + Where(need) + L" 没有安装（程序里找不到这个名字）";
            return false;
        }
        PluginVersion want;
        if (!ParsePluginVersion(need.version, want)) {
            error = L"插件 " + Where(need) + L" 的版本 “" + need.version + L"” 看不懂";
            return false;
        }
        if (!PluginVersionSatisfied(want, plugin->version)) {
            error = L"插件 " + Where(need) + L" 要的是 " + DescribePluginVersion(want) +
                    L"，装的是 " + plugin->versionText;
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

void Deactivate() { Active().clear(); }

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

const Entry* Find(Kind kind, std::wstring_view name) {
    for (const std::size_t index : Active()) {
        for (const Entry& entry : Table()[index].entries) {
            if (entry.kind == kind && SameName(entry.name, name)) {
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

namespace {

// The C sink the kernel hands to a plugin: it appends to a PathOp vector and
// keeps nothing else, so a plugin's output is pure data the moment it lands.
struct SinkState {
    std::vector<platform::PathOp>* out = nullptr;
    std::wstring plugin;                  // who to file emitted chunks under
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

// `emit_number` has no home yet: a shape contributes geometry, and styles do not
// exist. Accepting and ignoring it would be a silent lie, so it is a no-op that
// the first style plugin will replace with a real channel.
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

} // namespace

const std::vector<PluginChunk>& Chunks() { return ChunkList(); }

void ClearChunks() { ChunkList().clear(); }

bool Accept(const std::vector<CompiledPlugin>& manifest, std::wstring& error) {
    RegisterBuiltins();
    for (const CompiledPlugin& file : manifest) {
        Plugin* plugin = FindKnown(file.name);
        if (plugin == nullptr) {
            error = L"这份 .wmb 用了插件 “" + file.name + L"”，但程序里没有安装";
            return false;
        }
        PluginVersion want;
        if (!file.version.empty()) {
            if (!ParsePluginVersion(file.version, want)) {
                error = L"编译文件里插件 “" + file.name + L"” 的版本 “" + file.version +
                        L"” 看不懂";
                return false;
            }
            if (!PluginVersionSatisfied(want, plugin->version)) {
                error = L"这份 .wmb 要插件 “" + file.name + L"” 的 " +
                        DescribePluginVersion(want) + L"，装的是 " + plugin->versionText;
                return false;
            }
        }
        if (file.chunks.empty()) {
            continue;
        }
        if (plugin->read_chunk == nullptr) {
            error = L"这份 .wmb 带着插件 “" + file.name +
                    L"” 的数据，但这个插件没有提供读取入口";
            return false;
        }
        for (const PluginChunk& chunk : file.chunks) {
            wchar_t message[512] = L"";
            WmError raw{ message, static_cast<int>(std::size(message)) };
            if (plugin->read_chunk(chunk.name.c_str(), chunk.bytes.data(), chunk.bytes.size(),
                                   &raw) == 0) {
                error = L"插件 “" + file.name + L"” 读不懂这份 .wmb 里的数据 “" + chunk.name +
                        L"”" + (message[0] != L'\0' ? std::wstring(L"：") + message : L"");
                return false;
            }
        }
    }
    return true;
}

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

} // namespace wmove::plugins