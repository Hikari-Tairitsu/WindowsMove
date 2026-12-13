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

#include <cstdint>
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
                  Render = WM_ENTRY_RENDER, Function = WM_ENTRY_FUNCTION,
                  Track = WM_ENTRY_TRACK, Handler = WM_ENTRY_HANDLER,
                  Method = WM_ENTRY_METHOD };

// Prefix used when a kind is spelled in a message or a registry key.
const wchar_t* KindName(Kind kind);

// One argument a handler verb takes, as the plugin declared it. The compiler is
// the side that reads a statement against this list -- the plugin never parses
// chart text -- so `type` is a promise about what will arrive, not a suggestion.
struct EventParam {
    std::wstring name;             // empty = positional
    std::uint8_t type = 0;         // WmParamType
    bool         required = false;
};

// One event a Kind::Handler entry answers: the chart verb that produces it, the
// arguments it takes, and how it survives a seek (kEventFlags). The number is the
// compiler's to hand out per file, so it is deliberately absent here -- and so is
// the opcode, for the same reason: which column the file records is a decision
// about the file, not a fact about the plugin.
//
// The remaining two are part of the same promise. A handler verb is the one thing
// in the language with no other layer behind it -- nothing reduces it to kernel
// statements -- so a declaration that names a verb but not its arguments is a
// hole the compiler would otherwise fall into at playback time.
struct EventDecl {
    std::uint8_t  flags = 0;
    std::wstring  verb;
    std::vector<EventParam> params;
};

struct Entry {
    std::wstring name;      // bare name, e.g. "pentagram"
    Kind         kind = Kind::Shape;
    void*        user = nullptr;
    WmExpandFn   expand = nullptr;
    WmExpandFn   render = nullptr;
    WmCurveFn    curve = nullptr;   // Kind::Function only
    // Kind::Handler only: the callback and the events it answers. The number is
    // the plugin's own, and the verb is the whole spelling the chart writes,
    // compared case-insensitively like every other plugin name.
    WmHandlerFn  handler = nullptr;
    std::vector<EventDecl> events;
    // Kind::Method only: how an event is carried out when the kernel's four ways
    // are not it. The entry's name is what a chart writes in `<compile=…>`.
    WmDriveFn    drive = nullptr;
    // Set the moment the parser looks this entry up, which is the moment it is
    // about to use it. A plugin with no used entry was declared for nothing.
    bool         used = false;
};

struct Plugin {
    std::wstring  name;
    std::wstring  versionText;   // as the plugin states it, "1.0"
    PluginVersion version;
    int           abi = 0;
    std::wstring  origin;        // "built in" or the DLL path
    // A core plugin is on for every chart, declared or not: it carries a part of
    // the language the kernel no longer keeps in itself (`motion`, which reads
    // `movePosition`). Only built-ins can be core -- a DLL can be removed from
    // disk, and a language verb that disappears with a file is not a language.
    bool          core = false;
    std::vector<Entry> entries;
    // Playback side of the plugin's own bytes; null means "never emits chunks".
    int (*read_chunk)(const wchar_t* name, const void* data, size_t size, WmError* error) =
        nullptr;
};

// Registers a plugin described by the C contract. Built-ins and DLLs both come
// through here, so the checks -- abi, empty names, duplicate entries, an entry
// whose kind this kernel cannot dispatch -- are the same for either.
// `origin` is what the listing shows: "built in", or the DLL's file name.
bool AddPlugin(const WmPluginInfo& info, const std::wstring& origin, std::wstring& error,
               bool core = false);
bool AddBuiltin(const WmPluginInfo& info, std::wstring& error);
// Same, but the plugin is a core one: activated by presence alone (see
// Plugin::core). Only for entries the language would otherwise lose.
bool AddCoreBuiltin(const WmPluginInfo& info, std::wstring& error);

// Installs the plugins listed in <exe>\plugins\plugins.txt: one `name = file.dll`
// per line, `//` comments. Loaded once, on first use.
//
// Loading is installation, not activation. A DLL is pulled in (its DllMain runs,
// its table is read) because the user put it on the list, but nothing it offers
// is reachable until a chart says `#plugin`. Removing the file and its line
// uninstalls it with no trace left in a chart.
//
// A broken plugin is remembered, not fatal: a chart that never mentions it must
// still play.
void LoadInstalled();
const std::vector<std::wstring>& InstalledProblems();

// Registers the plugins that ship inside the program, then the installed DLLs.
// Idempotent; called by Activate() so no caller has to remember an ordering.
void RegisterBuiltins();

// The directory plugins are installed into: <exe>\plugins.
std::wstring InstallDirectory();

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

// Advice after a successful parse: a declared plugin that no statement, shape,
// track or curve ever touched is dead weight in the manifest, and the chart
// author is the only one who can say whether it was meant to be used.
void ReportUnused(const std::vector<PluginRequirement>& needs);

// Lookup among active plugins only; nullptr when the plugin is off or absent.
const Entry* Find(Kind kind, std::wstring_view name);

// True when some known plugin (active or not) provides shape.<name>. The parser
// uses it to tell "no such shape" apart from "that shape needs a plugin".
bool ShapeProvided(std::wstring_view name);

// Names of active shape entries, for the "可以用：…" list.
std::vector<std::wstring> ActiveShapeNames();

// True when some known plugin (active or not) provides statement.<name>, and the
// names of the active ones. A statement entry is a verb of the plugin's own: the
// parser finds no such verb in the kernel, asks here, and replaces the statement
// with whatever text the plugin writes back.
bool StatementProvided(std::wstring_view name);
std::vector<std::wstring> ActiveStatementNames();

// True when some known plugin (active or not) provides handler verb `name`. A
// handler verb is a statement the kernel cannot reduce, so the parser asks this
// before it reports "no such function": the difference between a typo and a
// missing `#plugin` line is the difference between two very different messages.
bool EventProvided(std::wstring_view verb);
std::vector<std::wstring> ActiveEventNames();

// One handler verb, resolved to the plugin that answers it. `decl` points into
// the plugin table and stays valid until the table is rebuilt (Deactivate).
struct EventSource {
    std::wstring      plugin;
    std::wstring      version;   // as the plugin states it, for the manifest
    int               abi = 0;
    const EventDecl*  decl = nullptr;
};

// Looks a handler verb up among the *active* plugins. False when it is unknown or
// its plugin is off; `why` then says which, so the parser can report a missing
// `#plugin` line differently from a typo.
bool FindEvent(std::wstring_view verb, EventSource& out, std::wstring& why);

// One method -- a way of carrying an event out -- resolved to the plugin that
// provides it. `name` is the chart's spelling; the plugin's entry is the whole
// definition, because a method has no verbs and no arguments of its own.
struct MethodSource {
    std::wstring   plugin;
    std::wstring   version;
    int            abi = 0;
    std::wstring   name;      // as the plugin spells it
    WmDriveFn      drive = nullptr;
};

// The four ways the kernel carries an event out, spelled the way a chart writes
// them in `<compile=…>`. 1..4 are these, and no plugin may take their names: a
// chart saying `<compile=tween>` has to mean the same thing whether or not some
// plugin happens to be installed.
bool KernelMethodName(std::wstring_view name, std::uint8_t& opcode);
std::uint8_t KernelMethodOpcode(std::wstring_view name);   // 0 when not one of them

// Looks a method name up among the *active* plugins. False when nobody provides
// it, or when the provider is installed but off -- `why` says which, so the
// parser can tell a typo from a missing `#plugin` line.
bool FindMethod(std::wstring_view name, MethodSource& out, std::wstring& why);
std::vector<std::wstring> ActiveMethodNames();

// How a plugin version is written into a compiled file: major * 100 + minor,
// the same packing `CompiledHandler::version` carries. The chart needs it because
// the handler table is built from the declarations while the chart is parsed.
int PackPluginVersion(const std::wstring& text);

// What the player can actually drive, as bits of (1 << EventOpcode). The plugin
// has no say in it: an event the file carries is one the player itself either
// knows how to run or does not, and the compile step writes only what this mask
// allows. One number, one place -- a chart that asks for a way outside it is told
// the player cannot drive it.
std::uint16_t HandlerOpcodeSupport();

// Expands statement.<name>(params) into chart text. Fails with `why` when the
// plugin is off, does not provide it, or reports a failure of its own.
bool ExpandStatement(std::wstring_view name,
                     const std::vector<std::pair<std::wstring, std::wstring>>& params,
                     std::wstring& text, std::wstring& why);

// Bakes shape.<name> through the active plugin. Returns false with `why` when
// the plugin is off, missing, or reports a failure.
bool BuildShape(const std::wstring& name, const std::vector<std::pair<std::wstring,
                std::wstring>>& params, std::vector<platform::PathOp>& out,
                std::wstring& why);

// True when some known plugin (active or not) provides track.<name>, and the
// names of the active ones. A track entry is a verb of the plugin's own that
// writes motion instead of text: the dispatcher, which is the only place the
// statement's clock, windows, group, reference and transform are known, asks
// here before reporting an unknown verb.
bool TrackProvided(std::wstring_view name);
// The plugin that provides track.<name>, active or not; empty when nobody does.
// Used to tell "no such verb" apart from "that verb needs a #plugin line".
std::wstring TrackOwner(std::wstring_view name);
std::vector<std::wstring> ActiveTrackNames();

// Runs track.<name>(params) and collects the motion it emits. Each trajectory is
// the same list of numbers `movePosition` takes -- t1, t2, x0, y0, ... in the
// chart's units -- and each size ramp the same six `controlSize` takes; the
// caller resolves units, reference and transform exactly as for a hand-written
// statement, so the channel decides which of the kernel's numeric verbs the
// numbers become. `stepMs` is the kernel's table resolution, handed to the
// plugin because it belongs to the kernel and a plugin must ask.
bool ExpandTrack(std::wstring_view name,
                 const std::vector<std::pair<std::wstring, std::wstring>>& params,
                 double stepMs, std::vector<std::vector<double>>& moves,
                 std::vector<std::vector<double>>& sizes, std::wstring& why,
                 std::wstring& code);

// The kernel's own literal reader, offered to plugins through `WmRequest::units`
// (see `WmUnits` in wmove_plugin.h). The chart parser installs it before the
// statements are walked, so a plugin verb reads `0.5s` and `120px` exactly as a
// hand-written statement would. Pass NULL to withdraw the service.
void SetUnits(const WmUnits* units);

// True when some known plugin (active or not) provides function.<name>. The
// kernel has one curve of its own (linear); everything else in `tangent(mod: …)`
// has to come from a plugin, so the parser asks which of the two it is looking
// at before it decides what the error message should say.
bool CurveProvided(std::wstring_view name);
std::vector<std::wstring> ActiveCurveNames();

// How a curve name is compared: lowercase, every character that is not a letter
// or a digit dropped. The kernel uses this to recognise its own `linear`, and
// both sides of a plugin lookup go through it, so a plugin may register the name
// spelled for humans -- "cubic-out" -- and a chart may write "Cubic Out".
std::wstring CurveKey(std::wstring_view text);

// Binds function.<name> for the compiler: the curve's function and the `user`
// pointer to hand it. On failure `why` explains, in the chart's words, whether
// the name is unknown or merely needs a `#plugin` line. A curve is sampled
// during compilation and never stored, so nothing here reaches the .wmb.
bool BindCurve(std::wstring_view name, WmCurveFn* curve, void** user, std::wstring& why);

// The chunks plugins emitted while the chart was being baked. Opaque bytes the
// kernel only files under the owning plugin.
const std::vector<PluginChunk>& Chunks();
void ClearChunks();

// Playback side: loads the manifest of a compiled file and hands every chunk to
// the plugin that wrote it. A missing plugin, a version that no longer matches,
// or a plugin that refuses its own bytes is an error -- the file is not played
// with a plugin's part silently missing.
bool Accept(const std::vector<CompiledPlugin>& manifest, std::wstring& error);

// One row of a compiled file's handler table after it has been resolved: the
// action number the events carry, the function that answers it, and who that is
// (for messages when the handler fails at playback). The action came from the
// compiler, so the binding never compares numbers against the plugin -- only the
// verb, which is the part a plugin actually declares.
struct HandlerBinding {
    std::uint16_t action = 0;
    std::uint8_t  flags = 0;      // as the plugin declared it: pure / stateful / external
    WmHandlerFn   fn = nullptr;
    void*         user = nullptr;
    std::wstring  plugin;
    std::wstring  verb;
};

// Resolves the handler table of a compiled file against the installed plugins.
//
// The file says "action 0x0102 is plugin.verb of plugin X at version V"; the
// kernel is what turns that into a callable pointer, once, before playback, so a
// frame never looks a name up -- and never depends on the order the plugins
// happened to load, because the table carries the number the compiler gave.
// Three things can be wrong and each is fatal to the load rather than to the moment
// the event would have fired: the plugin is not installed (PLG5001), it does not
// offer that verb (PLG5006), or it is older than the compile used (PLG5003).
//
// The bindings stay valid until Deactivate(), so the player holds no pointer into
// a plugin table. A plugin that is unloaded or replaced invalidates them all:
// call this again after every Activate().
bool BindHandlers(const std::vector<CompiledHandler>& table, std::wstring& error);

// The binding for one plugin action, or nullptr when this file bound nothing to
// it. Playback calls this once per event row that carries a plugin action.
const HandlerBinding* HandlerAt(std::uint16_t action);

// Drops every binding. Part of Deactivate(), exposed because a self-test wants to
// bind without an activation in between.
void ClearHandlers();

// One row of a compiled file's method table, resolved. `code` is what the events
// carry (0x10 upward); the method belongs to the plugin, the number to the file.
struct MethodBinding {
    std::uint8_t code = 0;
    WmDriveFn    fn = nullptr;
    void*        user = nullptr;
    std::wstring plugin;
    std::wstring method;
};

// Resolves a compiled file's method table the way BindHandlers resolves its
// handler table, and for the same reason: a frame must not look a name up, and
// the order the plugins loaded in must not decide what a method number means.
// A missing plugin (PLG5001), a plugin that no longer offers the method
// (PLG5006), a version older than the compile (PLG5003) or a number used twice
// (PLG5007) stops the load instead of the frame where the event would have run.
bool BindMethods(const std::vector<CompiledMethod>& table, std::wstring& error);

// The binding for one method number, or nullptr when this file bound nothing to
// it. Playback asks once per span event it starts driving.
const MethodBinding* MethodAt(std::uint8_t code);

void ClearMethods();

// Converts a plugin's C sink output into the kernel's path commands. Exposed for
// tests; plugins never see this type.
struct PathSink {
    std::vector<platform::PathOp> ops;
};

} // namespace wmove::plugins