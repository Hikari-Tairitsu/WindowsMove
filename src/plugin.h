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

namespace wmove {

// One entry of `#plugin name(version), name`. `version` is kept verbatim
// ("1.2", ">=1.0", "1.0+"); empty means "any version".
struct PluginRequirement {
    std::wstring name;
    std::wstring version;
    std::wstring file;      // where it was written; empty = the entry chart
    std::size_t  line = 0;
};

} // namespace wmove