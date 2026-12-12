// path-move -- motion the kernel's own verbs cannot spell.
//
// `animateParameter` moves through its two end values in a straight line: it
// passes through points, it does not curve. `movePosition` does curve, and it is
// itself a plugin verb now (`motion`, a core one), so this file is the same
// channel used for a path with its own shape -- a cubic Bezier -- with its own
// verb, landing in the .wmb as a trajectory:
//
//   bezierMove(t1, t2, x0, y0, c1x, c1y, c2x, c2y, x1, y1)
//      two times, then 2 to 4 points in the chart's own units
//      (same units, reference windows and transform blocks as movePosition)
//
// The plugin writes the numbers; the kernel writes the row. Nothing here knows
// how the table is sampled -- `request->stepMs` is the kernel's answer when a
// plugin needs it (this one emits a continuous curve, so it does not).

#include "wmove_plugin.h"
#include "wmove_plugin_util.h"

#include <string>
#include <vector>

namespace {

using namespace wmove::plugin;

int ExpandBezierMove(void*, const WmRequest* request, const WmSink* sink, WmError* error) {
    if (sink == nullptr || sink->emit_motion == nullptr) {
        SetError(error, L"内核没有提供写轨迹的通道");
        return 0;
    }
    const std::vector<std::wstring> parts = SplitArgs(RawArgs(request));
    if (parts.size() < 6 || parts.size() > 10 || parts.size() % 2 != 0) {
        SetError(error, L"bezierMove 要写成 bezierMove(t1, t2, x0, y0[, x1, y1 …])，"
                        L"时间两个、坐标 2 到 4 对");
        return 0;
    }

    std::vector<double> numbers;
    numbers.reserve(parts.size());
    for (const std::wstring& part : parts) {
        double value = 0.0;
        if (!ParseNumber(part, value)) {
            SetError(error, L"bezierMove 的 “" + part + L"” 不是数字");
            return 0;
        }
        numbers.push_back(value);
    }
    if (numbers[1] <= numbers[0]) {
        SetError(error, L"bezierMove 的结束时间要大于开始时间");
        return 0;
    }

    sink->emit_motion(sink->user, WM_MOTION_POSITION, numbers.data(),
                      static_cast<int>(numbers.size()));
    return 1;
}

const WmEntry kEntries[] = {
    // A trajectory: times and control points, resolved by the kernel exactly as
    // `movePosition` resolves them, then sampled into the .wmb at the kernel's
    // own step.
    { L"bezierMove", WM_ENTRY_TRACK, nullptr, &ExpandBezierMove, nullptr },
};

const WmPluginInfo kInfo{
    WMOVE_PLUGIN_ABI,
    L"path-move",
    L"1.0",
    kEntries,
    static_cast<int>(sizeof(kEntries) / sizeof(kEntries[0])),
    nullptr,   // never emits chunks, so it owes no reader
};

} // namespace

extern "C" WMOVE_PLUGIN_EXPORT int wmove_plugin_register(const WmPluginInfo** out) {
    if (out == nullptr) {
        return 0;
    }
    *out = &kInfo;
    return 1;
}