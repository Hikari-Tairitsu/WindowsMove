#pragma once

// Writing a WindowsMove plugin: the small conveniences the contract itself
// cannot offer.
//
// `wmove_plugin.h` is C and stays that way -- a plugin may be built by another
// compiler, in another language. This header is the C++ side: parameter
// reading, numbers with units, and emitting a closed polygon. It is header-only
// and links against nothing, so a plugin that includes it needs no import
// library and does not have to be rebuilt when the kernel changes.
//
// Everything here is a *convenience*, never a requirement: a plugin that only
// speaks the C contract loses nothing but typing.

#ifndef WMOVE_PLUGIN_UTIL_H
#define WMOVE_PLUGIN_UTIL_H

#include <cmath>
#include <cstddef>
#include <cwchar>
#include <string>
#include <utility>
#include <vector>

#include "wmove_plugin.h"

namespace wmove {
namespace plugin {

// ---- messages ---------------------------------------------------------------

// Writes one line into the kernel's error buffer. Truncates rather than failing:
// a message that does not fit is still better than "failed, no reason".
inline void SetError(WmError* error, const std::wstring& text) {
    if (error == nullptr || error->text == nullptr || error->capacity <= 0) {
        return;
    }
    const std::size_t room = static_cast<std::size_t>(error->capacity) - 1;
    const std::size_t count = text.size() < room ? text.size() : room;
    for (std::size_t i = 0; i < count; ++i) {
        error->text[i] = text[i];
    }
    error->text[count] = L'\0';
}

inline void SetError(WmError* error, const wchar_t* text) {
    SetError(error, std::wstring(text));
}

// Names the code this failure should be reported under -- a row of the kernel's
// own table, "WM3002" for instance. The kernel ignores a code it does not know,
// so this is never a way to invent a layer: it is how a plugin that is stood in
// for a kernel verb (`motion` and `movePosition`) keeps reporting under the code
// the language already documents.
inline void SetCode(WmError* error, const wchar_t* code) {
    if (error == nullptr) {
        return;
    }
    error->code = code;
}

// ---- parameters -------------------------------------------------------------

inline std::wstring TrimCopy(const wchar_t* text) {
    if (text == nullptr) {
        return std::wstring();
    }
    std::wstring s(text);
    const auto isSpace = [](wchar_t ch) {
        return ch == L' ' || ch == L'\t' || ch == L'\r' || ch == L'\n';
    };
    std::size_t begin = 0;
    while (begin < s.size() && isSpace(s[begin])) {
        ++begin;
    }
    std::size_t end = s.size();
    while (end > begin && isSpace(s[end - 1])) {
        --end;
    }
    return s.substr(begin, end - begin);
}

// The value of `key` as written, trimmed; empty when the chart did not write it.
// The last occurrence wins, so a repeated key behaves like an override.
inline std::wstring Param(const WmRequest* request, const wchar_t* key) {
    std::wstring value;
    if (request == nullptr || key == nullptr) {
        return value;
    }
    for (int i = 0; i < request->paramCount; ++i) {
        const wchar_t* k = request->params[i].key;
        if (k != nullptr && std::wcscmp(k, key) == 0) {
            value = TrimCopy(request->params[i].value);
        }
    }
    return value;
}

inline bool Written(const WmRequest* request, const wchar_t* key) {
    return !Param(request, key).empty();
}

// Parses a plain number. Returns false for anything else, including "5px": this
// is the bare form, unit suffixes belong to the kernel's own chart syntax.
inline bool ParseNumber(const std::wstring& text, double& out) {
    if (text.empty()) {
        return false;
    }
    wchar_t* end = nullptr;
    const double value = std::wcstod(text.c_str(), &end);
    if (end == nullptr || *end != L'\0') {
        return false;
    }
    out = value;
    return true;
}

// ---- numbers with the chart's units -----------------------------------------

// A time literal as the chart would read it (`0.5s`, `4bt`, a bare `220`). The
// kernel does the reading; this only forwards, with the two fallbacks a plugin
// should have: no unit service means bare numbers, and a failed read leaves the
// kernel's own reason in `why`.
inline bool ParseTime(const WmRequest* request, const std::wstring& text, double& out,
                      std::wstring& why) {
    out = 0.0;
    why.clear();
    if (request != nullptr && request->units != nullptr && request->units->time != nullptr) {
        const wchar_t* reason = nullptr;
        if (request->units->time(request->units->user, text.c_str(), &out, &reason) != 0) {
            return true;
        }
        why = (reason != nullptr) ? std::wstring(reason) : std::wstring(L"时间不对");
        return false;
    }
    if (ParseNumber(text, out)) {
        return true;
    }
    why = L"“" + text + L"” 不是数字";
    return false;
}

// A coordinate literal (`120px`, `40pt`, a bare number), read by the kernel.
inline bool ParseCoord(const WmRequest* request, const std::wstring& text, bool xAxis,
                       double& out, std::wstring& why) {
    out = 0.0;
    why.clear();
    if (request != nullptr && request->units != nullptr && request->units->coord != nullptr) {
        const wchar_t* reason = nullptr;
        if (request->units->coord(request->units->user, text.c_str(), xAxis ? 1 : 0, &out,
                                   &reason) != 0) {
            return true;
        }
        why = (reason != nullptr) ? std::wstring(reason) : std::wstring(L"坐标不对");
        return false;
    }
    if (ParseNumber(text, out)) {
        return true;
    }
    why = L"“" + text + L"” 不是数字";
    return false;
}

// Reads `key` when the chart wrote it. `wrote` reports presence so a caller can
// tell "absent, keep my default" from "present but wrong".
inline bool TryNumber(const WmRequest* request, const wchar_t* key, double& out, bool& wrote,
                      WmError* error) {
    const std::wstring text = Param(request, key);
    wrote = !text.empty();
    if (!wrote) {
        return false;
    }
    if (!ParseNumber(text, out)) {
        SetError(error, std::wstring(L"“") + key + L"” 要写数字，现在写的是 “" + text + L"”");
        return false;
    }
    return true;
}

// A fraction of something: `0.38` or `38%`. Outside 0..1 is an error, not a
// clamp -- the caller's geometry would otherwise lie about what was asked for.
inline bool TryFraction(const WmRequest* request, const wchar_t* key, double& out,
                        bool& wrote, WmError* error) {
    std::wstring text = Param(request, key);
    wrote = !text.empty();
    if (!wrote) {
        return false;
    }
    bool percent = false;
    if (text.back() == L'%') {
        percent = true;
        text.pop_back();
    }
    if (!ParseNumber(text, out)) {
        SetError(error, std::wstring(L"“") + key + L"” 要写数字，现在写的是 “" +
                            Param(request, key) + L"”");
        return false;
    }
    if (percent) {
        out /= 100.0;
    }
    if (out < -0.001 || out > 1.001) {
        SetError(error, std::wstring(L"“") + key + L"” 是比例，要写在 0 到 1 之间（或写成 38%）");
        return false;
    }
    out = out < 0.0 ? 0.0 : (out > 1.0 ? 1.0 : out);
    return true;
}

// A whole number of things (spikes, sides, teeth): 1..512.
inline bool TryCount(const WmRequest* request, const wchar_t* key, int& out, bool& wrote,
                     WmError* error) {
    double value = 0.0;
    if (!TryNumber(request, key, value, wrote, error)) {
        return false;
    }
    if (value < 1.0 || value > 512.0 || std::fabs(value - std::floor(value)) > 0.0001) {
        SetError(error, std::wstring(L"“") + key + L"” 要写 1 到 512 之间的整数");
        return false;
    }
    out = static_cast<int>(std::lround(value));
    return true;
}

// ---- arguments of a statement -------------------------------------------------

// A statement entry is handed its argument list exactly as the chart wrote it:
// one param, empty key, everything between the parentheses. What "a: 1, 2" means
// is the plugin's business, so the kernel does not split it.
inline std::wstring RawArgs(const WmRequest* request) {
    if (request == nullptr || request->paramCount < 1) {
        return std::wstring();
    }
    return TrimCopy(request->params[0].value);
}

// Splits on commas that are not inside parentheses, brackets or quotes. Empty
// pieces are dropped, which is what a hand-written argument list wants.
inline std::vector<std::wstring> SplitArgs(const std::wstring& text) {
    std::vector<std::wstring> out;
    std::wstring piece;
    int depth = 0;
    wchar_t quote = L'\0';
    for (const wchar_t ch : text) {
        if (quote != L'\0') {
            piece.push_back(ch);
            if (ch == quote) {
                quote = L'\0';
            }
            continue;
        }
        if (ch == L'"' || ch == L'\'') {
            quote = ch;
            piece.push_back(ch);
            continue;
        }
        if (ch == L'(' || ch == L'[') {
            ++depth;
        } else if (ch == L')' || ch == L']') {
            --depth;
        } else if (ch == L',' && depth == 0) {
            const std::wstring trimmed = TrimCopy(piece.c_str());
            if (!trimmed.empty()) {
                out.push_back(trimmed);
            }
            piece.clear();
            continue;
        }
        piece.push_back(ch);
    }
    const std::wstring trimmed = TrimCopy(piece.c_str());
    if (!trimmed.empty()) {
        out.push_back(trimmed);
    }
    return out;
}

// Splits "key: value". False when the piece has no colon at nesting depth 0, so
// a positional argument is reported as one and the plugin can decide whether it
// accepts that.
inline bool SplitNamed(const std::wstring& piece, std::wstring& key, std::wstring& value) {
    int depth = 0;
    for (std::size_t i = 0; i < piece.size(); ++i) {
        const wchar_t ch = piece[i];
        if (ch == L'(' || ch == L'[') {
            ++depth;
        } else if (ch == L')' || ch == L']') {
            --depth;
        } else if (ch == L':' && depth == 0) {
            key = TrimCopy(piece.substr(0, i).c_str());
            value = TrimCopy(piece.substr(i + 1).c_str());
            return !key.empty();
        }
    }
    return false;
}

// ---- text --------------------------------------------------------------------

// Writes the statements this entry stands for. `statements` is chart text: one
// statement per line, using only verbs the kernel already has.
inline void EmitText(const WmSink* sink, const std::wstring& statements) {
    if (sink == nullptr || sink->emit_text == nullptr) {
        return;
    }
    sink->emit_text(sink->user, statements.c_str());
}

// ---- geometry ---------------------------------------------------------------

// Emits a closed polygon through the sink. Points are in the 0..1 box space the
// contract describes; the sink appends them in order and closes the loop, so a
// plugin never has to think about the command stream that follows.
inline void Polygon(const WmSink* sink, const std::vector<std::pair<double, double>>& points) {
    if (sink == nullptr || points.size() < 2) {
        return;
    }
    sink->move_to(sink->user, points[0].first, points[0].second);
    for (std::size_t i = 1; i < points.size(); ++i) {
        sink->line_to(sink->user, points[i].first, points[i].second);
    }
    sink->close_path(sink->user);
}

// A point on an ellipse inscribed in the box, `turns` around it (0.25 = the
// bottom because y grows downwards, which is why generators usually subtract
// 0.25 to start at the top).
inline std::pair<double, double> OnCircle(double cx, double cy, double rx, double ry,
                                          double turns) {
    constexpr double kTwoPi = 6.283185307179586476925;
    return { cx + rx * std::cos(turns * kTwoPi), cy + ry * std::sin(turns * kTwoPi) };
}

} // namespace plugin
} // namespace wmove

#endif // WMOVE_PLUGIN_UTIL_H