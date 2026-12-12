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
#include <string>
#include <vector>

#include "plugins.h"
#include "wmove_plugin.h"
#include "wmove_plugin_util.h"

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

// motion -- the verbs that write a track, kept out of the kernel.
//
// `movePosition` (and its short form `move`), `controlSize` and `controlState`
// used to be parsed by the kernel: it read the arguments, resolved `ms` / `s` /
// `m` / `bt` and `px` / `pt`, and wrote the segments. The text side is now here,
// so the kernel only ever sees numbers. What stayed in the kernel is what the
// kernel owns anyway -- the clock's time base, `<reference>`, `<transform>`, the
// pair bookkeeping and the rows in the .wmb -- and the unit suffixes are not
// re-implemented either: `request->units` is the kernel's own reader, so `0.5s`
// means here exactly what it means in any other statement.
//
// This entry is core: it is active for every chart without a `#plugin` line. A
// language verb cannot depend on a file that somebody may not have copied.
int ExpandMovePosition(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    if (request == nullptr || sink == nullptr || sink->emit_motion == nullptr) {
        return 0;
    }
    const std::vector<std::wstring> parts =
        wmove::plugin::SplitArgs(wmove::plugin::RawArgs(request));
    if (parts.size() < 6 || (parts.size() - 2) % 2 != 0) {
        wmove::plugin::SetCode(error, L"WM1006");
        wmove::plugin::SetError(
            error, L"movePosition 需要写成 movePosition(t1, t2, x0, y0, x1, y1[, ...])，坐标至少两组");
        return 0;
    }
    std::vector<double> numbers;
    numbers.reserve(parts.size());
    for (std::size_t i = 0; i < parts.size(); ++i) {
        double value = 0.0;
        std::wstring why;
        const bool ok = (i < 2)
                            ? wmove::plugin::ParseTime(request, parts[i], value, why)
                            : wmove::plugin::ParseCoord(request, parts[i], ((i - 2) % 2) == 0,
                                                        value, why);
        if (!ok) {
            wmove::plugin::SetCode(error, L"WM3002");
            wmove::plugin::SetError(
                error, L"movePosition 的“" + parts[i] +
                           L"”不是数字，或单位不对（时间可用 ms/s/m/bt，坐标可用 px/pt）");
            return 0;
        }
        numbers.push_back(value);
    }
    sink->emit_motion(sink->user, WM_MOTION_POSITION, numbers.data(),
                      static_cast<int>(numbers.size()));
    return 1;
}

// controlSize(t1, t2, w0, h0, w1, h1) -- one window size ramp. Same division of
// labour as `movePosition`: the text side is here, the six numbers go back, and
// the kernel builds the segment (positive sizes, the 20000 cap, overlap checks,
// the row in the .wmb).
int ExpandControlSize(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    if (request == nullptr || sink == nullptr || sink->emit_motion == nullptr) {
        return 0;
    }
    const std::vector<std::wstring> parts =
        wmove::plugin::SplitArgs(wmove::plugin::RawArgs(request));
    if (parts.size() != 6) {
        wmove::plugin::SetCode(error, L"WM1006");
        wmove::plugin::SetError(
            error, L"controlSize 需要写成 controlSize(t1, t2, w0, h0, w1, h1)，宽高固定两组");
        return 0;
    }
    std::vector<double> numbers;
    numbers.reserve(parts.size());
    for (std::size_t i = 0; i < parts.size(); ++i) {
        double value = 0.0;
        std::wstring why;
        const bool ok = (i < 2)
                            ? wmove::plugin::ParseTime(request, parts[i], value, why)
                            : wmove::plugin::ParseCoord(request, parts[i], ((i - 2) % 2) == 0,
                                                        value, why);
        if (!ok) {
            wmove::plugin::SetCode(error, L"WM3002");
            wmove::plugin::SetError(
                error, L"controlSize 的“" + parts[i] +
                           L"”不是数字，或单位不对（时间可用 ms/s/m/bt，坐标可用 px/pt）");
            return 0;
        }
        numbers.push_back(value);
    }
    sink->emit_motion(sink->user, WM_MOTION_SIZE, numbers.data(),
                      static_cast<int>(numbers.size()));
    return 1;
}

// controlState(t1, t2, position: (…), size: (…)) -- the sugar that used to be a
// kernel branch writing two segments by hand. Now it is two channels out of one
// statement: the position track and the size ramp share the times, and because
// both calls carry the statement's own scope (group, operation, reference,
// windows) the pair still starts and stops together.
int ExpandControlState(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    if (request == nullptr || sink == nullptr || sink->emit_motion == nullptr) {
        return 0;
    }
    const std::vector<std::wstring> parts =
        wmove::plugin::SplitArgs(wmove::plugin::RawArgs(request));

    double t1 = 0.0;
    double t2 = 0.0;
    std::size_t positional = 0;
    std::vector<double> posNums;
    std::vector<double> sizeNums;
    bool hasPos = false;
    bool hasSize = false;

    for (const std::wstring& arg : parts) {
        std::wstring name;
        std::wstring value;
        if (!wmove::plugin::SplitNamed(arg, name, value)) {
            double n = 0.0;
            std::wstring why;
            if (!wmove::plugin::ParseTime(request, arg, n, why)) {
                wmove::plugin::SetCode(error, L"WM2001");
                wmove::plugin::SetError(error,
                                        L"“" + arg + L"” 不是时间（可用 ms / s / m / bt）");
                return 0;
            }
            if (positional == 0) {
                t1 = n;
            } else if (positional == 1) {
                t2 = n;
            } else {
                wmove::plugin::SetCode(error, L"WM1006");
                wmove::plugin::SetError(error, L"controlState 前两个参数是时间，之后要写成 "
                                               L"position: (…) / size: (…)");
                return 0;
            }
            ++positional;
            continue;
        }

        if (name != L"position" && name != L"pos" && name != L"move" && name != L"size" &&
            name != L"controlsize") {
            wmove::plugin::SetCode(error, L"WM1005");
            wmove::plugin::SetError(error, L"controlState 不支持参数 “" + name +
                                               L"”（目前只有 position / size）");
            return 0;
        }
        if (value.size() < 2 || value.front() != L'(' || value.back() != L')') {
            wmove::plugin::SetCode(error, L"WM1006");
            wmove::plugin::SetError(error, L"controlState 的 " + name + L" 要写成 (…)");
            return 0;
        }

        std::vector<double> nums;
        std::size_t axis = 0;
        for (const std::wstring& piece :
             wmove::plugin::SplitArgs(value.substr(1, value.size() - 2))) {
            double n = 0.0;
            std::wstring why;
            if (!wmove::plugin::ParseCoord(request, piece, (axis % 2) == 0, n, why)) {
                wmove::plugin::SetCode(error, L"WM1006");
                wmove::plugin::SetError(error, L"controlState 的 " + name +
                                                   L" 里有不是坐标的 “" + piece +
                                                   L"”（可用 px / pt）");
                return 0;
            }
            nums.push_back(n);
            ++axis;
        }
        if (name == L"position" || name == L"pos" || name == L"move") {
            posNums = nums;
            hasPos = true;
        } else {
            sizeNums = nums;
            hasSize = true;
        }
    }

    if (positional < 2) {
        wmove::plugin::SetCode(error, L"WM1006");
        wmove::plugin::SetError(error, L"controlState 需要写成 "
                                       L"controlState(t1, t2, position: (…), size: (…))");
        return 0;
    }
    if (!hasPos && !hasSize) {
        wmove::plugin::SetCode(error, L"WM7009");
        wmove::plugin::SetError(error, L"controlState 至少要有 position 或 size 其中一项");
        return 0;
    }
    if (hasPos && (posNums.size() < 4 || posNums.size() % 2 != 0)) {
        wmove::plugin::SetCode(error, L"WM7009");
        wmove::plugin::SetError(error,
                                L"controlState 的 position 至少要两组 x, y，数量必须是偶数");
        return 0;
    }
    if (hasSize && sizeNums.size() != 4) {
        wmove::plugin::SetCode(error, L"WM1006");
        wmove::plugin::SetError(error,
                                L"controlState 的 size 要写成 (w0, h0, w1, h1)，固定两组宽高");
        return 0;
    }

    if (hasPos) {
        std::vector<double> track;
        track.reserve(posNums.size() + 2);
        track.push_back(t1);
        track.push_back(t2);
        track.insert(track.end(), posNums.begin(), posNums.end());
        sink->emit_motion(sink->user, WM_MOTION_POSITION, track.data(),
                          static_cast<int>(track.size()));
    }
    if (hasSize) {
        const double ramp[6] = { t1, t2, sizeNums[0], sizeNums[1], sizeNums[2], sizeNums[3] };
        sink->emit_motion(sink->user, WM_MOTION_SIZE, ramp, 6);
    }
    return 1;
}

const WmEntry kMotionEntries[] = {
    { L"movePosition", WM_ENTRY_TRACK, nullptr, &ExpandMovePosition, nullptr },
    { L"move", WM_ENTRY_TRACK, nullptr, &ExpandMovePosition, nullptr },
    { L"controlSize", WM_ENTRY_TRACK, nullptr, &ExpandControlSize, nullptr },
    { L"size", WM_ENTRY_TRACK, nullptr, &ExpandControlSize, nullptr },
    { L"controlState", WM_ENTRY_TRACK, nullptr, &ExpandControlState, nullptr },
    { L"state", WM_ENTRY_TRACK, nullptr, &ExpandControlState, nullptr },
};

const WmPluginInfo kMotion = {
    WMOVE_PLUGIN_ABI,
    L"motion",
    L"1.1",
    kMotionEntries,
    static_cast<int>(sizeof(kMotionEntries) / sizeof(kMotionEntries[0])),
    nullptr,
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
    // `motion` first: it is core, so a failure here is the more serious one and
    // the message kept for the self test should be about the verb the language
    // cannot lose.
    if (!AddCoreBuiltin(kMotion, error)) {
        g_problem = error;
    }
    if (!AddBuiltin(kStarPack, error)) {
        // A built-in failing its own contract is a programming error. It is kept
        // instead of printed so the self test can fail on it; a user never sees a
        // console message from a library translation unit.
        g_problem = error;
    }
}

const std::wstring& BuiltinProblem() { return g_problem; }

} // namespace wmove::plugins