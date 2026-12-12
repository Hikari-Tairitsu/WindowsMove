// Built-in plugins.
//
// These are written against `include/wmove_plugin.h` exactly like a DLL would be:
// plain C function pointers, no kernel headers, no std::. That is the point --
// if the contract is good enough for code shipped inside the program, it is good
// enough for code shipped separately, and a built-in can be moved out later by
// changing one registration line into a LoadLibrary call.

#include <cmath>
#include <cwchar>
#include <cwctype>

#include "plugins.h"
#include "wmove_plugin.h"

namespace wmove::plugins {
namespace {

// Trimmed numeric parameter, or `fallback` when the chart did not write it.
double NumberParam(const WmRequest* request, const wchar_t* key, double fallback) {
    for (int i = 0; i < request->paramCount; ++i) {
        const WmParam& p = request->params[i];
        if (p.key == nullptr || std::wcscmp(p.key, key) != 0 || p.value == nullptr) {
            continue;
        }
        const wchar_t* text = p.value;
        while (*text != L'\0' && std::iswspace(*text) != 0) {
            ++text;
        }
        wchar_t* end = nullptr;
        const double value = std::wcstod(text, &end);
        if (end == text) {
            return fallback;
        }
        while (*end != L'\0' && std::iswspace(*end) != 0) {
            ++end;
        }
        const bool percent = *end == L'%';
        if (*end != L'\0' && !percent) {
            return fallback;
        }
        return percent ? value / 100.0 : value;
    }
    return fallback;
}

void Fail(WmError* error, const wchar_t* text) {
    if (error == nullptr || error->text == nullptr || error->capacity <= 2) {
        return;
    }
    int i = 0;
    while (text[i] != L'\0' && i < error->capacity - 1) {
        error->text[i] = text[i];
        ++i;
    }
    error->text[i] = L'\0';
}

// shape.pentagram — a straight-edged star: `spikes` tips, `inner` as a fraction
// of the outer radius. Everything is emitted through the sink, in box space.
int ExpandPentagram(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    if (request == nullptr || sink == nullptr) {
        return 0;
    }
    const double spikes = NumberParam(request, L"spikes", 5.0);
    if (spikes < 3.0 || spikes > 64.0 || std::fabs(spikes - std::floor(spikes)) > 1e-6) {
        Fail(error, L"pentagram 的 spikes 要写 3 到 64 之间的整数");
        return 0;
    }
    const double inner = NumberParam(request, L"inner", 0.382);
    if (inner <= 0.0 || inner >= 1.0) {
        Fail(error, L"pentagram 的 inner 是内外半径比，要写在 0 到 1 之间");
        return 0;
    }

    const int n = static_cast<int>(spikes);
    const double pi = 3.14159265358979323846;
    for (int i = 0; i < n * 2; ++i) {
        const double angle = -pi / 2.0 + static_cast<double>(i) * pi / static_cast<double>(n);
        const double radius = 0.5 * ((i % 2) == 0 ? 1.0 : inner);
        const double x = 0.5 + radius * std::cos(angle);
        const double y = 0.5 + radius * std::sin(angle);
        if (i == 0) {
            sink->move_to(sink->user, x, y);
        } else {
            sink->line_to(sink->user, x, y);
        }
    }
    sink->close_path(sink->user);
    // The plugin also leaves a note in the compiled file: the two numbers that
    // define the star. The kernel will not read it -- it only carries the bytes
    // and calls ReadPentagram() back at load time, so the file states what it was
    // drawn with even though nothing else needs those values.
    if (sink->emit_chunk != nullptr) {
        const double payload[2] = { spikes, inner };
        sink->emit_chunk(sink->user, L"pentagram", payload, sizeof(payload));
    }
    return 1;
}

// Playback side of those bytes. Refusing bad data is the point: a .wmb whose
// payload this plugin cannot vouch for must not play with a silent hole in it.
int ReadPentagram(const wchar_t* name, const void* data, size_t size, WmError* error) {
    if (name == nullptr || std::wcscmp(name, L"pentagram") != 0) {
        Fail(error, L"star-pack 不认识这份谱面数据");
        return 0;
    }
    if (data == nullptr || size != sizeof(double) * 2) {
        Fail(error, L"pentagram 的数据长度不对，可能是别的版本写下的");
        return 0;
    }
    const double* values = static_cast<const double*>(data);
    if (values[0] < 3.0 || values[0] > 64.0 || values[1] <= 0.0 || values[1] >= 1.0) {
        Fail(error, L"pentagram 的数据越界");
        return 0;
    }
    return 1;
}

const WmEntry kStarPackEntries[] = {
    { L"pentagram", WM_ENTRY_SHAPE, nullptr, &ExpandPentagram, nullptr },
};

const WmPluginInfo kStarPack = {
    WMOVE_PLUGIN_ABI,
    L"star-pack",
    L"1.1",
    kStarPackEntries,
    static_cast<int>(sizeof(kStarPackEntries) / sizeof(kStarPackEntries[0])),
    &ReadPentagram,
};

bool g_registered = false;
std::wstring g_problem;

} // namespace

void RegisterBuiltins() {
    if (g_registered) {
        return;
    }
    g_registered = true;
    InstallShapeFallback();
    std::wstring error;
    if (!AddBuiltin(kStarPack, error)) {
        // A built-in failing its own contract is a programming error. It is kept
        // instead of printed so the self test can fail on it; a user never sees a
        // console message from a library translation unit.
        g_problem = error;
    }
}

const std::wstring& BuiltinProblem() { return g_problem; }

} // namespace wmove::plugins