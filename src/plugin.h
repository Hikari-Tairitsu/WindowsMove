#pragma once

// What a chart says about the plugins it needs, and (later) the shape of a
// plugin itself.
//
// The rule this type serves: a chart or a module names its plugins up front, the
// program loads only those, and the compiled table records the set. A chart that
// uses a plugin-provided name without declaring the plugin is an error that says
// who would provide it -- never a silent fallback.

#include <cstddef>
#include <string>
#include <vector>

namespace wmove {

// One entry of `#plugin name(version), name`. `version` is kept verbatim
// ("1.2", "1.2+"); empty means "any version".
struct PluginRequirement {
    std::wstring name;
    std::wstring version;
    std::wstring file;      // where it was written; empty = the entry chart
    std::size_t  line = 0;
    std::size_t  column = 0;   // 1-based character index of the name; 0 = unknown
};

// A plugin's own bytes for the compiled file: opaque to the kernel, produced by
// `emit_chunk` during the bake and read back by the plugin's `read_chunk` at
// load. The kernel only knows whose bytes they are.
struct PluginChunk {
    std::wstring plugin;
    std::wstring name;
    std::vector<unsigned char> bytes;
};

// A version is a dotted list of numbers with an optional trailing '+'.
//
//   1.2     exactly 1.2
//   1.2+    1.2 or newer
//   1       exactly 1.0
//   (none)  any version
//
// Nothing else: no ">=", no ranges, no wildcards. One bracket, one grammar.
struct PluginVersion {
    std::vector<int> parts;    // {1, 2} for "1.2"
    bool atLeast = false;      // trailing '+'
    bool any = true;           // nothing was written
};

// Parses the text between the parentheses. An empty string is a valid "any".
// Returns false for anything outside the grammar above, so a typo shows up at
// the line that wrote it rather than at load time.
bool ParsePluginVersion(const std::wstring& text, PluginVersion& out);

// `have` satisfies `need`. Missing trailing numbers count as 0, so 1.2 and
// 1.2.0 are the same version, and 1 == 1.0.
bool PluginVersionSatisfied(const PluginVersion& need, const PluginVersion& have);

// For messages: "any version", "1.2+", "1.2".
std::wstring DescribePluginVersion(const PluginVersion& v);

} // namespace wmove