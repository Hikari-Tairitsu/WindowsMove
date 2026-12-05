#pragma once

// The plugin host: what the kernel knows about plugins.
//
// A plugin is described by the C contract in `include/wmove_plugin.h` -- the very
// same table a DLL would hand over through `wmove_plugin_register`. Built-in
// plugins are registered through that contract too, so there is exactly one code
// path from "declared in the chart" to "entry called", and a built-in can later
// be moved into a DLL without touching the caller.
//
// Loading is governed by the chart: `#plugin name(version)` is what turns a
// plugin on. Nothing else is loaded, nothing undeclared can be reached, and a
// name nobody provides is an error that says where it was asked for.

#include <string>
#include <string_view>
#include <vector>

#include "plugin.h"
#include "compiled.h"
#include "platform/canvas.h"
#include "wmove_plugin.h"

namespace wmove::plugins {

enum class Kind { Shape = WM_ENTRY_SHAPE, Style = WM_ENTRY_STYLE,
                  Template = WM_ENTRY_TEMPLATE, Statement = WM_ENTRY_STATEMENT,
                  Render = WM_ENTRY_RENDER };

// Prefix used when a kind is spelled in a message or a registry key.
const wchar_t* KindName(Kind kind);

struct Entry {
    std::wstring name;      // bare name, e.g. "pentagram"
    Kind         kind = Kind::Shape;
    void*        user = nullptr;
    WmExpandFn   expand = nullptr;
    WmExpandFn   render = nullptr;
};

struct Plugin {
    std::wstring  name;
    std::wstring  versionText;   // as the plugin states it, "1.0"
    PluginVersion version;
    int           abi = 0;
    std::wstring  origin;        // "built in" or the DLL path
    std::vector<Entry> entries;
    // Playback side of the plugin's own bytes; null means "never emits chunks".
    int (*read_chunk)(const wchar_t* name, const void* data, size_t size, WmError* error) =
        nullptr;
};

// Registers a plugin described by the C contract. Used for built-ins today and
// for DLLs once the loader exists; the checks are the same either way (abi,
// empty names, duplicate entries, a render entry without a bake).
bool AddBuiltin(const WmPluginInfo& info, std::wstring& error);

// Registers the plugins that ship inside the program. Idempotent; called by
// Activate() so no caller has to remember an ordering.
void RegisterBuiltins();

// Teaches the shape registry to ask this host when a name is not built in, so an
// animated plugin shape re-bakes through the same path as a static one.
void InstallShapeFallback();

// Why the last RegisterBuiltins() failed, empty when everything registered. A
// built-in is code, so this being non-empty is a bug in the program itself.
const std::wstring& BuiltinProblem();

// Number of plugins the program knows about, active or not.
std::size_t Known();

// Every known plugin, for `--info` style listings.
std::vector<Plugin> List();

// Turns exactly the requested plugins on, replacing whatever was on before.
// Unknown names and unsatisfied versions fail with the file and line that asked.
bool Activate(const std::vector<PluginRequirement>& needs, std::wstring& error);
void Deactivate();

bool IsActive(std::wstring_view name);

// Lookup among active plugins only; nullptr when the plugin is off or absent.
const Entry* Find(Kind kind, std::wstring_view name);

// True when some known plugin (active or not) provides shape.<name>. The parser
// uses it to tell "no such shape" apart from "that shape needs a plugin".
bool ShapeProvided(std::wstring_view name);

// Names of active shape entries, for the "可以用：…" list.
std::vector<std::wstring> ActiveShapeNames();

// Bakes shape.<name> through the active plugin. Returns false with `why` when
// the plugin is off, missing, or reports a failure.
bool BuildShape(const std::wstring& name, const std::vector<std::pair<std::wstring,
                std::wstring>>& params, std::vector<platform::PathOp>& out,
                std::wstring& why);

// The chunks plugins emitted while the chart was being baked. Opaque bytes the
// kernel only files under the owning plugin.
const std::vector<PluginChunk>& Chunks();
void ClearChunks();

// Playback side: loads the manifest of a compiled file and hands every chunk to
// the plugin that wrote it. A missing plugin, a version that no longer matches,
// or a plugin that refuses its own bytes is an error -- the file is not played
// with a plugin's part silently missing.
bool Accept(const std::vector<CompiledPlugin>& manifest, std::wstring& error);

// Converts a plugin's C sink output into the kernel's path commands. Exposed for
// tests; plugins never see this type.
struct PathSink {
    std::vector<platform::PathOp> ops;
};

} // namespace wmove::plugins