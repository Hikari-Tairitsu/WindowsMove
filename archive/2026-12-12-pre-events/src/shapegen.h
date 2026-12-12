#pragma once

// Parametric shape generators -- the plug-in seam of the shape system.
//
// A chart writes a shape by name (`type: star, points: 5, inner: 0.38`) and the
// compiler asks this registry to turn the parameters into path commands. The
// compiler itself knows nothing about `star` or `gear`: it only knows how to
// hand a Request over and, if nobody claims the name, how to complain.
//
// Registering a generator is a one-liner in any translation unit, so a new shape
// family can live entirely in its own .cpp:
//
//     namespace { shapegen::Registrar gStar(L"star", &BuildStar); }
//
// Coordinates use the same 0..1 box space as `path:` and `points:`, with
// (0,0) at the top-left corner, so a generator automatically follows the
// object's size and scale.

#include <string>
#include <string_view>
#include <vector>

#include "platform/canvas.h"

namespace wmove::shapegen {

struct Param {
    std::wstring key;
    std::wstring value;
};

struct Request {
    std::wstring       type;
    std::vector<Param> params;

    // Raw text of `key`, or an empty string when absent.
    std::wstring Get(std::wstring_view key) const;

    // Numbers only: `"0.38"`, `"5"`, `"-12"`. `out` untouched when absent.
    bool Take(const wchar_t* key, double& out) const;

    // Fraction in 0..1 (`0.38` or `38%`). Reports why when out of range.
    bool TakeFraction(const wchar_t* key, double& out, std::wstring& why) const;

    // Whole number >= 1 (a vertex count, a tooth count...).
    bool TakeCount(const wchar_t* key, int& out, std::wstring& why) const;

    // Literal name such as `type: star, mode: thin`.
    std::wstring TakeWord(const wchar_t* key) const;
};

// Returns false with `why` filled when the parameters do not describe a shape.
// `out` must be replaced, not appended to, so it is cleared first.
using Builder = bool (*)(const Request& request, std::vector<platform::PathOp>& out,
                         std::wstring& why);

bool Register(std::wstring_view type, Builder builder);
bool Has(std::wstring_view type);
Builder Find(std::wstring_view type);

// Runs the registered builder for `request.type`. When nobody registered the
// name, the fallback (installed by the plugin host) gets a chance: a shape may
// come from a `#plugin` the chart declared rather than from the program itself.
bool Build(const Request& request, std::vector<platform::PathOp>& out, std::wstring& why);

// Installed once by the plugin host. Kept as a function pointer so this file does
// not have to know what a plugin is.
using Fallback = bool (*)(const Request& request, std::vector<platform::PathOp>& out,
                          std::wstring& why);
void SetFallback(Fallback fallback);

// All registered names, alphabetically, for error messages.
std::vector<std::wstring> Types();

// Convenience for static registration inside an anonymous namespace.
struct Registrar {
    Registrar(std::wstring_view type, Builder builder) { Register(type, builder); }
};

} // namespace wmove::shapegen