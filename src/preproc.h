#pragma once

// The chart language front end, part 0: a text-level preprocessor that runs
// before the statement parser.
//
// A chart is a little program, not a data file, so it needs the same boring
// infrastructure every language has — ways to split a program across files, and
// ways to name things:
//
//   #module core                     this file belongs to module `core`
//   #include "util.wmc"               include, relative to the including file
//   #include <core>                   include, searched on the library path
//   #define purple=createColor(…)       declare an object named `purple`
//   #plugin glow(1.2+)               this file needs plugin `glow`
//   using namespace core;            drop the `core::` prefix
//   using core::purple;              drop it for exactly one name
//   using core as c;                 alias a module
//
// Conventions and preprocessing are always written with `#`; comments are C/C++
// style only (`//` and `/* ... */`), so a stray `#` is an error rather than a
// silently dropped line.
//
// `#define name=generateFunction(…)` is *not* a C++ macro. It declares one
// object: `name` becomes a member of the module, and the generator call says
// what kind of object it is (a colour, a window, an object, …). The library
// therefore holds finished objects, exactly like a header holds declarations —
// the chart's own `color[0]` / `window[1]` numbering stays a chart-local
// concern and never leaks into a module.
//
// This layer only resolves *names*: it flattens includes, canonicalises
// `core::purple` (aliases and `using` included), and hands the object
// definitions up to the layer that can actually build objects. It does not
// expand anything into statements.

#include <string>
#include <vector>

#include "plugin.h"

namespace wmove {
namespace preproc {

// Where one line of the flattened text came from. `file` is empty for the entry
// chart (the one the user opened), otherwise the path as written in `#include`.
struct Origin {
    std::wstring file;
    std::size_t  line = 0;
};

// One `#define` — an object a module offers.
struct ObjectDef {
    std::wstring name;        // as written in the module: "purple"
    std::wstring fullName;    // canonical: "core::purple" (bare when module-less)
    std::wstring module;      // empty for objects defined by the entry chart
    std::wstring generator;   // "createColor", "createObject", …
    std::wstring args;        // the text inside the parentheses, verbatim
    std::wstring file;        // where it was written, for messages
    std::size_t  line = 0;
};

struct Result {
    std::wstring              text;      // flattened statements, ready for the parser
    std::vector<Origin>       origins;   // origins[i] describes line i+1 of `text`
    std::vector<std::wstring> included;  // every file that was pulled in
    std::vector<ObjectDef>    objects;   // every #define, in declaration order
    // Every `#plugin` of the entry chart and of the modules it pulled in: the
    // union is what has to be present before this chart can be built.
    std::vector<PluginRequirement> plugins;
};

// Flattens `entryPath` and everything it includes. On failure `error` explains
// which file and line broke, in the same "第 N 行：" shape the parser uses.
bool Run(const std::wstring& entryPath, Result& out, std::wstring& error);

// Same, for source already in memory. `entryPath` is only used for includes and
// for naming the entry file in messages.
bool RunText(const std::wstring& text, const std::wstring& entryPath,
             Result& out, std::wstring& error);

} // namespace preproc
} // namespace wmove