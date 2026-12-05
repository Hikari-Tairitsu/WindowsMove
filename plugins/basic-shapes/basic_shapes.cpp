// basic-shapes -- the four parametric shapes WindowsMove used to compile in.
//
// They live here now, as a plugin, on purpose: a chart that wants `star`,
// `ngon`, `arrow` or `cross` has to say `#plugin basic-shapes(1.0+)` at the top,
// and a program without this DLL refuses that chart with a line about the
// missing plugin instead of quietly drawing nothing.
//
// Nothing in this file knows what a chart is, what a .wmb is, or that a kernel
// exists. It is the C contract plus the convenience header: read parameters,
// emit a polygon, return.
//
// It also carries one *statement*, `basicRow`, which is the other half of the
// contract: a plugin may add syntax, but it has to write that syntax out in words
// the kernel already understands. See BasicRow below.

#include <cmath>
#include <string>
#include <utility>
#include <vector>

#include "wmove_plugin.h"
#include "wmove_plugin_util.h"

namespace {

namespace p = wmove::plugin;

// `star` -- N spikes alternating between the full radius and `inner`.
//   type: star, points: 5, inner: 0.38, start: 0
int Star(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    int points = 5;
    bool wrote = false;
    if (!p::TryCount(request, L"points", points, wrote, error) && wrote) {
        return 0;
    }
    double inner = 0.38;
    if (!p::TryFraction(request, L"inner", inner, wrote, error) && wrote) {
        return 0;
    }
    double start = 0.0;
    const std::wstring startText = p::Param(request, L"start");
    if (!startText.empty()) {
        p::ParseNumber(startText, start);   // a bad `start` keeps the default
    }

    std::vector<std::pair<double, double>> ring;
    ring.reserve(static_cast<std::size_t>(points) * 2);
    for (int i = 0; i < points * 2; ++i) {
        const double radius = (i % 2 == 0) ? 0.5 : 0.5 * inner;
        const double turns =
            start - 0.25 + static_cast<double>(i) / (static_cast<double>(points) * 2.0);
        ring.push_back(p::OnCircle(0.5, 0.5, radius, radius, turns));
    }
    p::Polygon(sink, ring);
    return 1;
}

// `ngon` -- a regular polygon, handy as a soft alternative to a circle.
//   type: ngon, sides: 6, rotate: 0
int Ngon(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    int sides = 6;
    bool wrote = false;
    if (!p::TryCount(request, L"sides", sides, wrote, error) && wrote) {
        return 0;
    }
    double rotate = 0.0;
    const std::wstring rotateText = p::Param(request, L"rotate");
    if (!rotateText.empty()) {
        p::ParseNumber(rotateText, rotate);
    }

    std::vector<std::pair<double, double>> ring;
    ring.reserve(static_cast<std::size_t>(sides));
    for (int i = 0; i < sides; ++i) {
        const double turns =
            rotate - 0.25 + static_cast<double>(i) / static_cast<double>(sides);
        ring.push_back(p::OnCircle(0.5, 0.5, 0.5, 0.5, turns));
    }
    p::Polygon(sink, ring);
    return 1;
}

// `arrow` -- a right-pointing block arrow.
//   type: arrow, shaft: 0.45, head: 0.36
int Arrow(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    double shaft = 0.45;
    bool wrote = false;
    if (!p::TryFraction(request, L"shaft", shaft, wrote, error) && wrote) {
        return 0;
    }
    double head = 0.36;
    if (!p::TryFraction(request, L"head", head, wrote, error) && wrote) {
        return 0;
    }
    if (shaft <= 0.0 || head <= 0.0 || head >= 1.0) {
        p::SetError(error, L"arrow 的 shaft 和 head 都要大于 0，head 还要小于 1");
        return 0;
    }
    const double top = (1.0 - shaft) * 0.5;
    const double bottom = 1.0 - top;
    const double neck = 1.0 - head;

    p::Polygon(sink, {
        { 0.0, top },
        { neck, top },
        { neck, 0.0 },
        { 1.0, 0.5 },
        { neck, 1.0 },
        { neck, bottom },
        { 0.0, bottom },
    });
    return 1;
}

// `cross` -- a plus sign, for markers and buttons.
//   type: cross, arm: 0.34
int Cross(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    double arm = 0.34;
    bool wrote = false;
    if (!p::TryFraction(request, L"arm", arm, wrote, error) && wrote) {
        return 0;
    }
    const double low = (1.0 - arm) * 0.5;
    const double high = 1.0 - low;

    p::Polygon(sink, {
        { low, 0.0 },
        { high, 0.0 },
        { high, low },
        { 1.0, low },
        { 1.0, high },
        { high, high },
        { high, 1.0 },
        { low, 1.0 },
        { low, high },
        { 0.0, high },
        { 0.0, low },
        { low, low },
    });
    return 1;
}

// `basicRow` -- a statement, not a shape. One line of chart text becomes the four
// shapes this plugin already provides, each in its own object:
//
//   basicRow(index: 10, object: 20, y: 0.5, size: 0.2, gap: 0.05, color: 1)
//
// The kernel never learns the word `basicRow`: it parses the text written below
// in place of this statement, so everything downstream -- animation, the
// compiler, the .wmb -- keeps working with no idea a plugin was involved. That
// is the whole point of the statement channel: a plugin may add syntax, and it
// owes the kernel an equivalent in words the kernel already speaks.
int BasicRow(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    int baseShape = 0;
    int baseObject = 0;
    int color = 0;
    int window = 0;
    double y = 0.5;
    double size = 0.2;
    double gap = 0.05;

    const std::vector<std::wstring> args = p::SplitArgs(p::RawArgs(request));
    for (const std::wstring& piece : args) {
        std::wstring key;
        std::wstring value;
        if (!p::SplitNamed(piece, key, value)) {
            p::SetError(error, L"basicRow 的参数要写成 名字: 值，多出来的是 “" + piece + L"”");
            return 0;
        }
        double number = 0.0;
        if (!p::ParseNumber(value, number)) {
            p::SetError(error, L"basicRow 的 “" + key + L"” 要写数字，现在写的是 “" + value + L"”");
            return 0;
        }
        const long long whole = static_cast<long long>(std::llround(number));
        if (key == L"index" || key == L"shape") {
            baseShape = static_cast<int>(whole);
        } else if (key == L"object") {
            baseObject = static_cast<int>(whole);
        } else if (key == L"color") {
            color = static_cast<int>(whole);
        } else if (key == L"window") {
            window = static_cast<int>(whole);
        } else if (key == L"y") {
            y = number;
        } else if (key == L"size" || key == L"height") {
            size = number;
        } else if (key == L"gap") {
            gap = number;
        } else {
            p::SetError(error, L"basicRow 不认识参数 “" + key +
                                   L"”（可以用 index / object / y / size / gap / color / window）");
            return 0;
        }
    }
    if (baseShape < 0 || baseObject < 0) {
        p::SetError(error, L"basicRow 的 index 和 object 要是 0 或更大的整数");
        return 0;
    }
    if (size <= 0.0 || size > 1.0) {
        p::SetError(error, L"basicRow 的 size 要大于 0，最多 1");
        return 0;
    }
    if (gap < 0.0) {
        p::SetError(error, L"basicRow 的 gap 不能是负数");
        return 0;
    }
    if (y < 0.0 || y > 1.0) {
        p::SetError(error, L"basicRow 的 y 是 0 到 1 之间的位置");
        return 0;
    }

    static const wchar_t* const kTypes[4] = {
        L"star, points: 5, inner: 0.42",
        L"ngon, sides: 6",
        L"arrow, shaft: 0.42, head: 0.36",
        L"cross, arm: 0.32",
    };

    std::wstring text;
    wchar_t line[512];
    for (int i = 0; i < 4; ++i) {
        const int shape = baseShape + i;
        const int object = baseObject + i;
        const double width = i == 2 ? size * 1.4 : size;   // the arrow is longer
        const double x = 0.03 + static_cast<double>(i) * (size + gap);
        std::swprintf(line, 512, L"createShape(index: %d, type: %ls)", shape, kTypes[i]);
        text += line;
        text += L'\n';
        std::swprintf(line, 512,
                      L"createObject(index: %d, shape: %d, size: (width: %.4f, height: %.4f),"
                      L" position: (x: %.4f, y: %.4f, layer: 0),"
                      L" fill: (type: color, color: %d), space: view, window: %d)",
                      object, shape, width, size, x, y, color, window);
        text += line;
        text += L'\n';
    }
    p::EmitText(sink, text);
    return 1;
}

const WmEntry kEntries[] = {
    { L"star", WM_ENTRY_SHAPE, nullptr, &Star, nullptr },
    { L"ngon", WM_ENTRY_SHAPE, nullptr, &Ngon, nullptr },
    { L"arrow", WM_ENTRY_SHAPE, nullptr, &Arrow, nullptr },
    { L"cross", WM_ENTRY_SHAPE, nullptr, &Cross, nullptr },
    { L"basicRow", WM_ENTRY_STATEMENT, nullptr, &BasicRow, nullptr },
};

const WmPluginInfo kInfo = {
    WMOVE_PLUGIN_ABI,
    L"basic-shapes",
    L"1.1",
    kEntries,
    static_cast<int>(sizeof(kEntries) / sizeof(kEntries[0])),
    nullptr,   // writes no bytes of its own into a .wmb
};

} // namespace

// The one symbol the kernel looks for. Written inside `extern "C"` because the
// definition, unlike the typedef in the header, would otherwise be mangled and
// the loader would see a name it does not know.
extern "C" WMOVE_PLUGIN_EXPORT int wmove_plugin_register(const WmPluginInfo** out) {
    if (out == nullptr) {
        return 0;
    }
    *out = &kInfo;
    return 1;
}