#include "chart.h"

#include "comments.h"
#include "diagnostics.h"

#include "framesource.h"
#include "platform/file.h"
#include "platform/system.h"
#include "platform/window.h"
#include "preproc.h"
#include "plugins.h"
#include "shapegen.h"
#include "shapepath.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>
#include <iostream>
#include <cwctype>
#include <functional>
#include <map>
#include <set>
#include <string>
#include <utility>
#include <vector>

namespace wmove {
namespace {

constexpr double kMsPerMinute = 60000.0;

struct RawLine {
    size_t       number = 0;
    std::wstring text;
};

// ---- text helpers ---------------------------------------------------------

// File reading, text decoding and path canonicalisation are OS services; the
// chart layer only parses text.
using platform::DecodeText;
using platform::ReadAllBytes;

void Trim(std::wstring& s) {
    size_t b = 0;
    while (b < s.size() && std::iswspace(s[b]) != 0) {
        ++b;
    }
    size_t e = s.size();
    while (e > b && std::iswspace(s[e - 1]) != 0) {
        --e;
    }
    s = s.substr(b, e - b);
}

std::wstring Lower(const std::wstring& s) {
    std::wstring r = s;
    for (wchar_t& c : r) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return r;
}

// Cuts the comments out of a line the way the language defines them: `//` to the
// end of the line and `/* ... */`, with "..." left alone so a label may contain
// those characters. `#` is a directive marker, never a comment.
void StripComment(std::wstring& s) {
    CommentScanner scanner;
    scanner.Strip(s);
}

// Splits on commas that are neither nested inside parentheses nor inside "...".
std::vector<std::wstring> SplitArgs(const std::wstring& s) {
    std::vector<std::wstring> parts;
    std::wstring cur;
    int depth = 0;
    bool inQuote = false;
    for (wchar_t ch : s) {
        if (ch == L'"') {
            inQuote = !inQuote;
        }
        if (!inQuote && ch == L'(') {
            ++depth;
        } else if (!inQuote && ch == L')') {
            if (depth > 0) {
                --depth;
            }
        } else if (!inQuote && ch == L',' && depth == 0) {
            Trim(cur);
            parts.push_back(cur);
            cur.clear();
            continue;
        }
        cur.push_back(ch);
    }
    Trim(cur);
    parts.push_back(cur);
    return parts;
}

// "number: 1" -> name "number", value "1". False when the argument is positional.
bool SplitNamed(const std::wstring& arg, std::wstring& name, std::wstring& value) {
    int depth = 0;
    for (size_t i = 0; i < arg.size(); ++i) {
        const wchar_t ch = arg[i];
        if (ch == L'(') {
            ++depth;
        } else if (ch == L')') {
            if (depth > 0) {
                --depth;
            }
        } else if (ch == L':' && depth == 0) {
            name = Lower(arg.substr(0, i));
            Trim(name);
            value = arg.substr(i + 1);
            Trim(value);
            return !name.empty();
        }
    }
    return false;
}

bool ParseNumber(const std::wstring& text, double& value) {
    if (text.empty() || std::iswspace(text[0]) != 0) {
        return false;
    }
    wchar_t* end = nullptr;
    value = std::wcstod(text.c_str(), &end);
    if (end == text.c_str()) {
        return false;
    }
    while (end && *end && std::iswspace(*end) != 0) {
        ++end;
    }
    if (!end || *end != L'\0') {
        return false;
    }
    return std::isfinite(value);
}

// A number plus an optional inline unit suffix. `InlineUnit::Chart` means the
// suffix was omitted and the chart-wide Units / CoordUnits still applies.
struct NumberLiteral {
    double     value = 0.0;
    InlineUnit unit = InlineUnit::Chart;
};

bool ParseLiteral(const std::wstring& text, NumberLiteral& out) {
    if (text.empty() || std::iswspace(text[0]) != 0) {
        return false;
    }
    wchar_t* end = nullptr;
    out.value = std::wcstod(text.c_str(), &end);
    if (end == text.c_str() || !std::isfinite(out.value)) {
        return false;
    }
    std::wstring suffix = text.substr(end - text.c_str());
    Trim(suffix);
    suffix = Lower(suffix);
    if (suffix.empty()) {
        out.unit = InlineUnit::Chart;
        return true;
    }
    if (suffix == L"ms" || suffix == L"millisecond" || suffix == L"milliseconds") {
        out.unit = InlineUnit::Milliseconds;
    } else if (suffix == L"s" || suffix == L"sec" || suffix == L"secs" ||
               suffix == L"second" || suffix == L"seconds") {
        out.unit = InlineUnit::Seconds;
    } else if (suffix == L"m" || suffix == L"min" || suffix == L"mins" ||
               suffix == L"minute" || suffix == L"minutes") {
        out.unit = InlineUnit::Minutes;
    } else if (suffix == L"bt" || suffix == L"beat" || suffix == L"beats" ||
               suffix == L"b") {
        out.unit = InlineUnit::Beats;
    } else if (suffix == L"px" || suffix == L"pixel" || suffix == L"pixels") {
        out.unit = InlineUnit::Pixels;
    } else if (suffix == L"pt" || suffix == L"pct" || suffix == L"percent" ||
               suffix == L"%") {
        out.unit = InlineUnit::Percent;
    } else {
        return false;
    }
    return true;
}

// Colour literals: "#RRGGBB" / "#AARRGGBB", "rgb(r,g,b)" / "rgba(r,g,b,a)", or
// one of a few common names. A quoted value is accepted because the score lexer
// treats an unquoted '#' as a comment start.
bool HexDigit(wchar_t c, int& value) {
    if (c >= L'0' && c <= L'9') {
        value = static_cast<int>(c - L'0');
        return true;
    }
    if (c >= L'a' && c <= L'f') {
        value = static_cast<int>(c - L'a') + 10;
        return true;
    }
    if (c >= L'A' && c <= L'F') {
        value = static_cast<int>(c - L'A') + 10;
        return true;
    }
    return false;
}

bool ParseColorText(const std::wstring& text, uint8_t& r, uint8_t& g, uint8_t& b, uint8_t& a) {
    std::wstring t = text;
    Trim(t);
    if (t.size() >= 2 && t.front() == L'"' && t.back() == L'"') {
        t = t.substr(1, t.size() - 2);
    }
    Trim(t);
    const std::wstring low = Lower(t);

    struct Named { const wchar_t* name; int r; int g; int b; int a; };
    static const Named kNamed[] = {
        { L"black", 0, 0, 0, 255 },       { L"white", 255, 255, 255, 255 },
        { L"red", 255, 64, 64, 255 },     { L"green", 64, 200, 120, 255 },
        { L"blue", 64, 128, 255, 255 },   { L"cyan", 80, 220, 230, 255 },
        { L"magenta", 230, 90, 210, 255 },{ L"yellow", 245, 220, 90, 255 },
        { L"orange", 255, 150, 60, 255 }, { L"purple", 160, 110, 235, 255 },
        { L"pink", 255, 130, 170, 255 },  { L"gray", 140, 145, 155, 255 },
        { L"grey", 140, 145, 155, 255 },  { L"transparent", 0, 0, 0, 0 },
    };
    for (const Named& n : kNamed) {
        if (low == n.name) {
            r = static_cast<uint8_t>(n.r);
            g = static_cast<uint8_t>(n.g);
            b = static_cast<uint8_t>(n.b);
            a = static_cast<uint8_t>(n.a);
            return true;
        }
    }

    if (low.compare(0, 3, L"rgb") == 0 && low.find(L'(') != std::wstring::npos &&
        low.back() == L')') {
        const size_t open = low.find(L'(');
        const std::wstring inner = low.substr(open + 1, low.size() - open - 2);
        std::vector<std::wstring> parts = SplitArgs(inner);
        if (parts.size() == 3 || parts.size() == 4) {
            double v[4] = {0.0, 0.0, 0.0, 255.0};
            for (size_t i = 0; i < parts.size(); ++i) {
                if (!ParseNumber(parts[i], v[i])) {
                    return false;
                }
            }
            for (int i = 0; i < 3; ++i) {
                if (v[i] < -0.0 || v[i] > 255.0) {
                    return false;
                }
            }
            if (parts.size() == 4 && v[3] < 0.0) {
                return false;
            }
            if (parts.size() == 4 && v[3] > 1.0 && v[3] <= 255.0) {
                v[3] = v[3];   // already 0..255
            } else if (parts.size() == 4) {
                v[3] = v[3] * 255.0;
            }
            r = static_cast<uint8_t>(std::lround(v[0]));
            g = static_cast<uint8_t>(std::lround(v[1]));
            b = static_cast<uint8_t>(std::lround(v[2]));
            a = static_cast<uint8_t>(std::lround(std::clamp(v[3], 0.0, 255.0)));
            return true;
        }
        return false;
    }

    if (low.size() >= 2 && low[0] == L'0' && low[1] == L'x') {
        t = t.substr(2);
    } else if (!t.empty() && t[0] == L'#') {
        t = t.substr(1);
    } else {
        return false;
    }
    if (t.size() != 6 && t.size() != 8) {
        return false;
    }
    int digits[8] = {0};
    for (size_t i = 0; i < t.size(); ++i) {
        if (!HexDigit(t[i], digits[i])) {
            return false;
        }
    }
    if (t.size() == 8) {
        // #AARRGGBB, matching Windows' COLORREF-style ordering of alpha first.
        a = static_cast<uint8_t>((digits[0] << 4) | digits[1]);
        r = static_cast<uint8_t>((digits[2] << 4) | digits[3]);
        g = static_cast<uint8_t>((digits[4] << 4) | digits[5]);
        b = static_cast<uint8_t>((digits[6] << 4) | digits[7]);
    } else {
        a = 255;
        r = static_cast<uint8_t>((digits[0] << 4) | digits[1]);
        g = static_cast<uint8_t>((digits[2] << 4) | digits[3]);
        b = static_cast<uint8_t>((digits[4] << 4) | digits[5]);
    }
    return true;
}

bool ParseShapeKind(const std::wstring& text, ObjectShapeKind& kind) {
    const std::wstring v = Lower(text);
    if (v == L"rectangle" || v == L"rect" || v == L"square" || v == L"box") {
        kind = ObjectShapeKind::Rectangle;
        return true;
    }
    if (v == L"round" || v == L"circle" || v == L"ellipse" || v == L"oval") {
        kind = ObjectShapeKind::Round;
        return true;
    }
    if (v == L"rounded" || v == L"roundrect" || v == L"round_rectangle" ||
        v == L"rounded_rectangle" || v == L"round-rect") {
        kind = ObjectShapeKind::Rounded;
        return true;
    }
    return false;
}

bool ParseInteger(const std::wstring& text, int& value);

// animateParameter path support: `window[0].x`, `object[1].scale`,
// `object.shape.radius`, `object[1].shape.width`. Numbering is written as an
// array index. A path without an index still records which namespace it wants,
// so `object.shape.radius` can rely on the `object: obj(N)` target.
enum class ParamTargetKind { None, Window, Object, Clock };

struct ParamPath {
    bool             valid = false;
    bool             hasTarget = false;   // an explicit [index] was written
    ParamTargetKind  kind = ParamTargetKind::None;
    int              index = -1;
    std::wstring     prop;                // lower-case, dots kept
    bool             extended = false;    // not one of the old x/y/w/h/bpm slots
};

bool ParseIndexedName(const std::wstring& token, ParamTargetKind& kind, int& index,
                      bool& hasIndex, std::wstring& bare) {
    std::wstring t = Lower(token);
    Trim(t);
    const size_t lb = t.find(L'[');
    bare = t;
    hasIndex = false;
    if (lb == std::wstring::npos) {
        if (t == L"window" || t == L"windows" || t == L"win" || t == L"w") {
            kind = ParamTargetKind::Window;
            return true;
        }
        if (t == L"object" || t == L"objects" || t == L"obj") {
            kind = ParamTargetKind::Object;
            return true;
        }
        if (t == L"clock" || t == L"timers" || t == L"timer" || t == L"c") {
            kind = ParamTargetKind::Clock;
            return true;
        }
        return false;
    }
    if (t.back() != L']') {
        return false;
    }
    bare = t.substr(0, lb);
    const std::wstring inside = t.substr(lb + 1, t.size() - lb - 2);
    int value = 0;
    if (!ParseInteger(inside, value) || value < 0 || value > 65535) {
        return false;
    }
    if (bare == L"window" || bare == L"windows" || bare == L"win" || bare == L"w") {
        kind = ParamTargetKind::Window;
    } else if (bare == L"object" || bare == L"objects" || bare == L"obj") {
        kind = ParamTargetKind::Object;
    } else if (bare == L"clock" || bare == L"timers" || bare == L"timer" || bare == L"c") {
        kind = ParamTargetKind::Clock;
    } else {
        return false;
    }
    hasIndex = true;
    index = value;
    return true;
}

bool ParseParamPath(const std::wstring& raw, ParamPath& out) {
    std::wstring text = Lower(raw);
    Trim(text);
    if (text.empty()) {
        return false;
    }
    std::vector<std::wstring> parts;
    std::wstring piece;
    for (wchar_t ch : text) {
        if (ch == L'.') {
            if (piece.empty()) {
                return false;
            }
            parts.push_back(piece);
            piece.clear();
        } else {
            piece.push_back(ch);
        }
    }
    if (piece.empty()) {
        return false;
    }
    parts.push_back(piece);

    ParamTargetKind kind = ParamTargetKind::None;
    int index = -1;
    bool hasIndex = false;
    std::wstring bare;
    if (ParseIndexedName(parts[0], kind, index, hasIndex, bare)) {
        out.kind = kind;
        out.hasTarget = hasIndex;
        out.index = index;
        parts.erase(parts.begin());
    }
    if (parts.empty()) {
        return false;   // `window[0]` alone has no property
    }
    std::wstring prop;
    for (size_t i = 0; i < parts.size(); ++i) {
        if (parts[i].find(L'[') != std::wstring::npos) {
            return false;
        }
        if (i != 0) {
            prop += L".";
        }
        prop += parts[i];
    }
    out.prop = prop;
    out.valid = true;
    out.extended = !(prop == L"x" || prop == L"left" || prop == L"y" || prop == L"top" ||
                     prop == L"width" || prop == L"w" || prop == L"height" || prop == L"h" ||
                     prop == L"bpm" || prop == L"speed");
    return true;
}

// Shape radius: bare / chart-unit numbers follow CoordUnits (fraction in
// percent charts, pixels otherwise); `px` is absolute; `pt` and `%` are a
// fraction of the shorter object side.
bool ParseShapeRadius(const std::wstring& text, bool chartPercent, double& value,
                      bool& percent) {
    NumberLiteral lit;
    if (!ParseLiteral(text, lit)) {
        return false;
    }
    switch (lit.unit) {
    case InlineUnit::Chart:
        value = lit.value;
        percent = chartPercent;
        return true;
    case InlineUnit::Pixels:
        value = lit.value;
        percent = false;
        return true;
    case InlineUnit::Percent:
        value = lit.value;
        percent = true;
        return true;
    default:
        return false;
    }
}

bool ParseShapeRadiusLiteral(const NumberLiteral& lit, bool defaultPercent, double& value,
                             bool& percent) {
    switch (lit.unit) {
    case InlineUnit::Chart:
        value = lit.value;
        percent = defaultPercent;
        return true;
    case InlineUnit::Pixels:
        value = lit.value;
        percent = false;
        return true;
    case InlineUnit::Percent:
        value = lit.value;
        percent = true;
        return true;
    default:
        return false;
    }
}


// Window reference anchor, as a fraction of the window box. `center` (default)
// is (0.5, 0.5); `top-left` is (0, 0); a pair `(0.25, 0.75)` is accepted too.
bool ParseAnchor(const std::wstring& text, double& ax, double& ay) {
    std::wstring t = text;
    Trim(t);
    const std::wstring low = Lower(t);
    if (low == L"center" || low == L"centre" || low == L"middle") {
        ax = 0.5;
        ay = 0.5;
        return true;
    }
    if (low == L"top-left" || low == L"topleft" || low == L"left-top" ||
        low == L"lefttop") {
        ax = 0.0;
        ay = 0.0;
        return true;
    }
    if (low == L"top-right" || low == L"topright" || low == L"right-top" ||
        low == L"righttop") {
        ax = 1.0;
        ay = 0.0;
        return true;
    }
    if (low == L"bottom-left" || low == L"bottomleft" || low == L"left-bottom" ||
        low == L"leftbottom") {
        ax = 0.0;
        ay = 1.0;
        return true;
    }
    if (low == L"bottom-right" || low == L"bottomright" || low == L"right-bottom" ||
        low == L"rightbottom") {
        ax = 1.0;
        ay = 1.0;
        return true;
    }
    if (low == L"top") { ax = 0.5; ay = 0.0; return true; }
    if (low == L"bottom") { ax = 0.5; ay = 1.0; return true; }
    if (low == L"left") { ax = 0.0; ay = 0.5; return true; }
    if (low == L"right") { ax = 1.0; ay = 0.5; return true; }

    if (t.size() >= 2 && t.front() == L'(' && t.back() == L')') {
        const std::vector<std::wstring> pair = SplitArgs(t.substr(1, t.size() - 2));
        if (pair.size() != 2) {
            return false;
        }
        NumberLiteral lx;
        NumberLiteral ly;
        if (!ParseLiteral(pair[0], lx) || !ParseLiteral(pair[1], ly)) {
            return false;
        }
        // A pair is a fraction, not a coordinate: 0..1 only, no px/pt suffix.
        if (lx.unit == InlineUnit::Chart && ly.unit == InlineUnit::Chart &&
            lx.value >= 0.0 && lx.value <= 1.0 &&
            ly.value >= 0.0 && ly.value <= 1.0) {
            ax = lx.value;
            ay = ly.value;
            return true;
        }
    }
    return false;
}

// Inline time value -> the chart's own time unit (the caller still multiplies by
// timeScale). `bt` needs a BPM; ms / s / m convert directly.
bool LiteralToChartTime(const NumberLiteral& lit, double timeScale, double bpm,
                        double& out, const wchar_t*& why) {
    why = nullptr;
    switch (lit.unit) {
    case InlineUnit::Chart:
        out = lit.value;
        return true;
    case InlineUnit::Milliseconds:
        out = lit.value / timeScale;
        return true;
    case InlineUnit::Seconds:
        out = lit.value * 1000.0 / timeScale;
        return true;
    case InlineUnit::Minutes:
        out = lit.value * 60000.0 / timeScale;
        return true;
    case InlineUnit::Beats:
        if (bpm <= 0.0) {
            why = L"bt 需要先给出 BPM";
            return false;
        }
        out = lit.value * (60000.0 / bpm) / timeScale;
        return true;
    default:
        why = L"时间不能用 px / pt";
        return false;
    }
}

// Inline coordinate value -> the chart's own coordinate unit (the caller still
// applies toX / toY). `pt` is a fraction, `px` is a pixel count; either can be
// used even when the chart-wide CoordUnits is the other one.
bool LiteralToChartCoord(const NumberLiteral& lit, bool xAxis, bool chartPercent,
                         double vw, double vh, double& out, const wchar_t*& why) {
    why = nullptr;
    const double span = xAxis ? vw : vh;
    switch (lit.unit) {
    case InlineUnit::Chart:
        out = lit.value;
        return true;
    case InlineUnit::Pixels:
        out = chartPercent ? (lit.value / span) : lit.value;
        return true;
    case InlineUnit::Percent:
        out = chartPercent ? lit.value : (lit.value * span);
        return true;
    default:
        why = L"坐标不能用 ms / s / m / bt";
        return false;
    }
}


// The chart's unit rules, offered to plugins while this chart is being walked
// (`WmUnits` in wmove_plugin.h). It is deliberately the same two functions the
// parser calls for a hand-written statement, so a plugin verb cannot drift from
// the language: `0.5s` is read once, here, and never re-implemented.
struct UnitsState {
    double timeScale = 1.0;   // ms per chart time unit
    double bpm = 0.0;
    bool   percent = false;   // CoordUnits: percent?
    double vw = 0.0;          // what a percent means, from the virtual screen
    double vh = 0.0;
};

UnitsState g_units;

int UnitsTime(void*, const wchar_t* text, double* out, const wchar_t** why) {
    if (text == nullptr || out == nullptr) {
        if (why != nullptr) {
            *why = L"时间不是数字";
        }
        return 0;
    }
    NumberLiteral lit;
    if (!ParseLiteral(std::wstring(text), lit)) {
        if (why != nullptr) {
            *why = L"时间不是数字";
        }
        return 0;
    }
    const wchar_t* reason = nullptr;
    if (!LiteralToChartTime(lit, g_units.timeScale, g_units.bpm, *out, reason)) {
        if (why != nullptr) {
            *why = reason != nullptr ? reason : L"时间单位不对";
        }
        return 0;
    }
    return 1;
}

int UnitsCoord(void*, const wchar_t* text, int xAxis, double* out, const wchar_t** why) {
    if (text == nullptr || out == nullptr) {
        if (why != nullptr) {
            *why = L"坐标不是数字";
        }
        return 0;
    }
    NumberLiteral lit;
    if (!ParseLiteral(std::wstring(text), lit)) {
        if (why != nullptr) {
            *why = L"坐标不是数字";
        }
        return 0;
    }
    const wchar_t* reason = nullptr;
    if (!LiteralToChartCoord(lit, xAxis != 0, g_units.percent, g_units.vw, g_units.vh, *out,
                             reason)) {
        if (why != nullptr) {
            *why = reason != nullptr ? reason : L"坐标单位不对";
        }
        return 0;
    }
    return 1;
}

const WmUnits kUnits = { nullptr, &UnitsTime, &UnitsCoord };

bool ParseInteger(const std::wstring& text, int& value) {
    double v = 0.0;
    if (!ParseNumber(text, v)) {
        return false;
    }
    if (v != std::floor(v) || v < -1000000.0 || v > 1000000.0) {
        return false;
    }
    value = static_cast<int>(v);
    return true;
}

// "(200,100)" -> 200 and 100.
bool ParsePair(const std::wstring& text, double& a, double& b) {
    std::wstring t = text;
    Trim(t);
    if (t.size() < 4 || t.front() != L'(' || t.back() != L')') {
        return false;
    }
    std::vector<std::wstring> parts = SplitArgs(t.substr(1, t.size() - 2));
    return parts.size() == 2 && ParseNumber(parts[0], a) && ParseNumber(parts[1], b);
}

// The preprocessor flattens includes into one text; this table maps a merged
// line back to the file and line the author actually wrote, so an error inside
// lib/core.wmc does not claim to be on line 412 of the chart.
const std::vector<preproc::Origin>* g_lineOrigins = nullptr;

std::wstring AtLine(size_t line, const std::wstring& what) {
    if (g_lineOrigins != nullptr && line >= 1 && line <= g_lineOrigins->size()) {
        const preproc::Origin& origin = (*g_lineOrigins)[line - 1];
        if (!origin.file.empty()) {
            return origin.file + L" 第 " + std::to_wstring(origin.line) + L" 行：" + what;
        }
        return L"第 " + std::to_wstring(origin.line) + L" 行：" + what;
    }
    return L"第 " + std::to_wstring(line) + L" 行：" + what;
}

// AtLine() with a code, for the statements that have been given one. Everything
// reaching here is a chart-language diagnostic, so the layer is always WM: the
// caller only says which segment and which serial.
std::wstring AtCode(const wchar_t* code, size_t line, const std::wstring& what) {
    if (g_lineOrigins != nullptr && line >= 1 && line <= g_lineOrigins->size()) {
        const preproc::Origin& origin = (*g_lineOrigins)[line - 1];
        return diag::Raise(code, origin.line, 0, std::wstring(), what, std::wstring(),
                           origin.file);
    }
    return diag::Raise(code, line, 0, std::wstring(), what, std::wstring(), std::wstring());
}

// AtCode() for the complaints that belong to the file as a whole rather than to
// one statement: no line, no caret, just the entry chart's name and the number.
std::wstring AtFile(const wchar_t* code, const std::wstring& what) {
    return diag::Raise(code, 0, 0, std::wstring(), what, std::wstring(), std::wstring());
}

bool ParseBool(const std::wstring& value, bool& out) {
    std::wstring v = Lower(value);
    if (v == L"1" || v == L"true" || v == L"yes" || v == L"on") {
        out = true;
        return true;
    }
    if (v == L"0" || v == L"false" || v == L"no" || v == L"off" || v.empty()) {
        out = false;
        return true;
    }
    return false;
}

bool ParseUnits(const std::wstring& value, ChartUnits& out) {
    std::wstring v = Lower(value);
    if (v == L"ms" || v == L"millisecond" || v == L"milliseconds" || v == L"time") {
        out = ChartUnits::Milliseconds;
        return true;
    }
    if (v == L"beat" || v == L"beats" || v == L"bpm") {
        out = ChartUnits::Beats;
        return true;
    }
    return false;
}

bool ParseCoordUnits(const std::wstring& value, CoordUnits& out) {
    std::wstring v = Lower(value);
    if (v == L"px" || v == L"pixel" || v == L"pixels" || v == L"absolute") {
        out = CoordUnits::Pixels;
        return true;
    }
    if (v == L"percent" || v == L"ratio" || v == L"relative" || v == L"normalized") {
        out = CoordUnits::Percent;
        return true;
    }
    return false;
}

void SkipSpaces(const std::wstring& s, size_t& p) {
    while (p < s.size() && std::iswspace(s[p]) != 0) {
        ++p;
    }
}

bool IsClockStart(const std::wstring& text) {
    std::wstring low = Lower(text);
    return low.size() >= 5 && low.compare(0, 5, L"clock") == 0;
}

// How a statement is meant to reach the compiled file. The .wmb carries events,
// and an animation can be expressed several ways: baked into the sample table
// (`sample`), or written as a span the player interpolates (`tween`), or left to
// run-time evaluation (`eval`). This is what `<compile=…>` chooses.
//
// Auto is not "something else": it is "you decide", and the compiler then takes
// the highest-priority way it actually implements. Today that is sample, and the
// order below is the priority order -- when a faster-to-play or smaller way is
// finished, it moves up, and charts that said nothing start using it.
enum class CompileMode { Auto = 0, Sample = 1, Tween = 2, Eval = 3 };

// "<clock=2>" -> 2
// "<clock=N>" or "<clock=N, window=(A,B,C)>": scopes the next statement (or the
// next block) to a clock and to a set of createWindow indices.
struct ClockMark {
    int              clock = 0;
    bool             hasClock = false;
    std::vector<int> windows;     // as written; empty when the mark has none
    int              reference = 0;      // <reference=N>: local frame of window N
    bool             hasReference = false;
    bool             hasTransform = false;   // <transform:(A,B)>
    CoordSystem      fromCoord{};
    CoordSystem      toCoord{};
    bool             hasOverlay = false;   // transform-pair blend width
    double           overlay = 0.25;
    bool             hasOffset = false;    // transform-pair blend position
    double           offset = 0.5;
    CompileMode      compile = CompileMode::Auto;   // <compile=…>
    bool             hasCompile = false;
    // <compile=…> naming a plugin method instead of one of the kernel's four
    // ways. The two are exclusive: a name is either `sample`/`tween`/`eval`/`auto`
    // (the kernel's) or somebody's method (a plugin's), never both.
    std::wstring     compileName;
};

// "(window, 2)" / "(object, 5)" / "window(1)" / "object(3)" / "screen"
bool ParseCoordSystem(const std::wstring& text, CoordSystem& out) {
    std::wstring t = text;
    Trim(t);
    const std::wstring low = Lower(t);
    if (low == L"screen" || low == L"abs" || low == L"absolute" || low == L"world") {
        out = CoordSystem{};
        return true;
    }

    std::wstring kind;
    std::wstring inner;
    if (!t.empty() && t.front() == L'(') {
        if (t.back() != L')') {
            return false;
        }
        const std::vector<std::wstring> parts = SplitArgs(t.substr(1, t.size() - 2));
        if (parts.size() != 2) {
            return false;
        }
        kind = Lower(parts[0]);
        Trim(kind);
        inner = parts[1];
    } else {
        const size_t lp = t.find(L'(');
        if (lp == std::wstring::npos || t.back() != L')') {
            return false;
        }
        kind = Lower(t.substr(0, lp));
        Trim(kind);
        inner = t.substr(lp + 1, t.size() - lp - 2);
    }

    int number = 0;
    if (!ParseInteger(inner, number)) {
        return false;
    }
    if (kind == L"window" || kind == L"win" || kind == L"w") {
        if (number == -1) {
            out = CoordSystem{};   // window(-1) == screen, origin top-left
            return true;
        }
        if (number < 0 || number > 255) {
            return false;
        }
        out.kind = CoordKind::Window;
        out.index = number;
        return true;
    }
    if (kind == L"object" || kind == L"obj" || kind == L"shape" || kind == L"o") {
        if (number < 0 || number > 65535) {
            return false;
        }
        out.kind = CoordKind::Object;
        out.index = number;
        return true;
    }
    return false;
}

// "transform: (screen, (window,1))" -> two coordinate systems.
bool ParseTransformPair(const std::wstring& value, CoordSystem& from, CoordSystem& to,
                        size_t line, std::wstring& error) {
    std::wstring t = value;
    Trim(t);
    if (t.size() < 3 || t.front() != L'(' || t.back() != L')') {
        error = AtCode(L"WM1006", line, L"<transform:(…)> 要写成 <transform:(起点坐标系, 终点坐标系)>");
        return false;
    }
    const std::vector<std::wstring> parts = SplitArgs(t.substr(1, t.size() - 2));
    if (parts.size() != 2) {
        error = AtCode(L"WM6008", line, L"<transform:(…)> 里要正好写两个坐标系，例如 (screen, (window,1))");

        return false;
    }
    if (!ParseCoordSystem(parts[0], from) || !ParseCoordSystem(parts[1], to)) {
        error = AtCode(L"WM1007", line, L"坐标系要写成 screen / (window,N) / (object,N)");
        return false;
    }
    return true;
}

// Splits "key=value" (also accepts "key: value"), at the first separator that
// is not inside parentheses.
bool SplitMarkPart(const std::wstring& part, std::wstring& name, std::wstring& value) {
    int depth = 0;
    for (size_t i = 0; i < part.size(); ++i) {
        const wchar_t ch = part[i];
        if (ch == L'(') {
            ++depth;
        } else if (ch == L')') {
            if (depth > 0) {
                --depth;
            }
        } else if ((ch == L'=' || ch == L':') && depth == 0) {
            name = Lower(part.substr(0, i));
            Trim(name);
            value = part.substr(i + 1);
            Trim(value);
            return !name.empty();
        }
    }
    return false;
}

bool ParseMark(const std::wstring& inside, ClockMark& mark, size_t line, std::wstring& error) {
    std::wstring t = inside;
    Trim(t);
    if (t.empty()) {
        error = AtCode(L"WM1006", line, L"尖括号里要写 <clock=N> / <window=(A,B,…)> / <reference=N> / "
                            L"<transform:(…)> / overlay / offset / compile / group");
        return false;
    }

    for (const std::wstring& part : SplitArgs(t)) {
        if (part.empty()) {
            continue;
        }
        std::wstring name;
        std::wstring value;
        if (!SplitMarkPart(part, name, value)) {
            error = AtCode(L"WM1006", line, L"尖括号里要写 name=value，例如 <clock=1, window=(2,3)>");
            return false;
        }
        if (name == L"clock" || name == L"c" || name == L"timer" || name == L"t") {
            int number = 0;
            if (!ParseInteger(value, number) || number < 0 || number > 64) {
                error = AtCode(L"WM3004", line, L"<clock=N> 的 N 要在 0 到 64 之间");
                return false;
            }
            mark.clock = number;
            mark.hasClock = true;
        } else if (name == L"window" || name == L"windows" || name == L"win" || name == L"w") {
            std::vector<std::wstring> items;
            std::wstring list = value;
            if (!list.empty() && list.front() == L'(') {
                if (list.back() != L')') {
                    error = AtCode(L"WM1008", line, L"window=(…) 的括号没有闭合");
                    return false;
                }
                items = SplitArgs(list.substr(1, list.size() - 2));
            } else {
                items.push_back(list);
            }
            std::vector<int> numbers;
            for (const std::wstring& piece : items) {
                if (piece.empty()) {
                    continue;
                }
                int index = 0;
                if (!ParseInteger(piece, index) || index < 0 || index > 255) {
                    error = AtCode(L"WM3004", line, L"window=(…) 里的每一项都要是 0 到 255 的整数（0 是默认窗口）");
                    return false;
                }
                numbers.push_back(index);
            }
            if (numbers.empty()) {
                error = AtCode(L"WM7009", line, L"window=(…) 里至少要写一个窗口编号");
                return false;
            }
            mark.windows = numbers;
        } else if (name == L"reference" || name == L"ref") {
            std::wstring v = value;
            Trim(v);
            const std::wstring lv = Lower(v);
            int number = 0;
            if (lv == L"screen" || lv == L"world" || lv == L"abs" || lv == L"absolute") {
                number = kScreenRef;
            } else if (!ParseInteger(v, number) || number < -1 || number > 255) {
                error = AtCode(L"WM3004", line, L"<reference=N> 的 N 要是 0 到 255 的窗口编号，"
                                     L"或者 screen / -1 表示屏幕");
                return false;
            }
            if (number == -1) {
                number = kScreenRef;   // -1 和 screen 同义，锚点都是虚拟屏左上角
            }
            mark.reference = number;
            mark.hasReference = true;
        } else if (name == L"transform" || name == L"coord" || name == L"coords" ||
                   name == L"space") {
            CoordSystem from{};
            CoordSystem to{};
            if (!ParseTransformPair(value, from, to, line, error)) {
                return false;
            }
            mark.hasTransform = true;
            mark.fromCoord = from;
            mark.toCoord = to;
        } else if (name == L"overlay" || name == L"blend") {
            double number = 0.0;
            if (!ParseNumber(value, number) || number < 0.0 || number > 1.0) {
                error = AtCode(L"WM3005", line, L"overlay 要是 0 到 1 之间的数字");
                return false;
            }
            mark.overlay = number;
            mark.hasOverlay = true;
        } else if (name == L"offset" || name == L"at" || name == L"pos") {
            double number = 0.0;
            if (!ParseNumber(value, number) || number < 0.0 || number > 1.0) {
                error = AtCode(L"WM3005", line, L"offset 要是 0 到 1 之间的数字");
                return false;
            }
            mark.offset = number;
            mark.hasOffset = true;
        } else if (name == L"compile" || name == L"mode" || name == L"bake") {
            // How this statement (or block) should be compiled into the .wmb.
            // The names are the event opcodes the file can carry, because that
            // is what the choice really is -- not a style hint.
            std::wstring v = Lower(value);
            Trim(v);
            if (v.empty() || v == L"auto" || v == L"default" || v == L"once") {
                mark.compile = CompileMode::Auto;
                mark.compileName.clear();
            } else if (v == L"sample" || v == L"table" || v == L"bake") {
                mark.compile = CompileMode::Sample;
                mark.compileName.clear();
            } else if (v == L"tween" || v == L"span" || v == L"interp") {
                mark.compile = CompileMode::Tween;
                mark.compileName.clear();
            } else if (v == L"eval" || v == L"live" || v == L"runtime") {
                mark.compile = CompileMode::Eval;
                mark.compileName.clear();
            } else {
                // Not one of the kernel's four, so it is a name a plugin gave its
                // own way of carrying an event out. Resolved here rather than at
                // compile time so the error carries the line that wrote it, and so
                // "needs a #plugin line" is told apart from "no such method".
                plugins::MethodSource source;
                std::wstring why;
                std::wstring trimmed = value;
                Trim(trimmed);
                if (!plugins::FindMethod(trimmed, source, why)) {
                    std::wstring names;
                    for (const std::wstring& one : plugins::ActiveMethodNames()) {
                        if (!names.empty()) names += L", ";
                        names += one;
                    }
                    error = AtCode(L"WM1007", line,
                                   L"<compile=…> 只认 auto / sample / tween / eval 和插件提供的编译"
                                   L"方法，“" + value + L"” 不在其中" +
                                       (why.empty() ? std::wstring() : L"：" + why) +
                                       (names.empty() ? std::wstring()
                                                      : L"（现在可用的方法：" + names + L"）"));
                    return false;
                }
                mark.compile = CompileMode::Auto;
                mark.compileName = source.name;
            }
            mark.hasCompile = true;
        } else {
            error = AtCode(L"WM1005", line, L"尖括号里不认识 “" + name +
                                                  L"”，目前只有 clock / window / reference / transform / "
                                                  L"overlay / offset / compile；group 和 operation 写在行尾的 =[…] 里");

            return false;
        }
    }

    if (mark.hasTransform && mark.hasReference) {
        error = AtCode(L"WM6009", line, L"<transform:(…)> 和 <reference=N> 只能二选一");
        return false;
    }
    if (!mark.hasClock && mark.windows.empty() && !mark.hasReference && !mark.hasTransform &&
        !mark.hasCompile) {
        error = AtCode(L"WM1006", line, L"尖括号里要写 <clock=N> / <window=(A,B,…)> / <reference=N> / "
                            L"<transform:(…)> / overlay / offset / compile");
        return false;
    }
    return true;
}

// Trailing "=[group:2]" tags a statement (or the "}" that closes a block), and
// "=[group:2, 1000, 2000]" additionally declares the group's own timeline.
//
// "=[operation:3]" is the second bracket parameter, and deliberately shaped like
// the first: a number, written at the end of the line, meaning "this statement is
// part of step 3". Statements that share an operation are ordered by the order
// they were written rather than by the compiler's derived rules -- which is the
// one thing a chart author can say about ordering. Everything else is derived.
struct GroupTag {
    int    number = 0;
    bool   hasRange = false;
    double start = 0.0;   // as written, before the chart unit is known
    double end = 0.0;
    InlineUnit startUnit = InlineUnit::Chart;
    InlineUnit endUnit = InlineUnit::Chart;
    int    operation = 0;
};

// Returns true when a tag was present (and strips it from `text`).
// group and operation are bracket parameters and nothing else: a line ends with
// "=[group:N]" or "=[operation:N]" (or both), never with something in <…>.
bool TakeGroupSuffix(std::wstring& text, GroupTag& tag, size_t line, std::wstring& error) {
    Trim(text);
    if (text.size() < 3 || text.back() != L']') {
        return false;
    }
    const size_t open = text.rfind(L"=[");
    if (open == std::wstring::npos) {
        return false;
    }
    std::wstring inner = text.substr(open + 2, text.size() - 1 - (open + 2));
    Trim(inner);

    std::vector<std::wstring> parts = SplitArgs(inner);
    if (parts.empty()) {
        error = AtCode(L"WM1006", line, L"方括号里要写 group: N 或 operation: N");
        return true;
    }

    bool sawGroup = false;
    std::vector<std::wstring> bare;
    for (const std::wstring& part : parts) {
        std::wstring name;
        std::wstring value;
        if (!SplitNamed(part, name, value)) {
            bare.push_back(part);
            continue;
        }
        if (name == L"group" || name == L"g") {
            if (!ParseInteger(value, tag.number) || tag.number < 1 || tag.number > 64) {
                error = AtCode(L"WM3004", line, L"=[group:N] 的 N 要在 1 到 64 之间");
                return true;
            }
            sawGroup = true;
        } else if (name == L"operation" || name == L"op") {
            if (!ParseInteger(value, tag.operation) || tag.operation < 1 || tag.operation > 64) {
                error = AtCode(L"WM6010", line, L"=[operation:N] 的 N 要在 1 到 64 之间");
                return true;
            }
        } else {
            error = AtCode(L"WM1011", line, L"方括号里只认 group: N 和 operation: N，不认 “" + name + L"”");
            return true;
        }
    }
    if (!bare.empty()) {
        // The two bare numbers are the group's own timeline; they belong to the
        // group, so writing them without one is a mistake rather than silence.
        if (!sawGroup) {
            error = AtCode(L"WM6002", line, L"方括号里的时间区间是 group 的：=[group:N, t1, t2]");
            return true;
        }
        if (bare.size() != 2) {
            error = AtCode(L"WM6002", line, L"组的时间区间要么不写，要么写两个时间：=[group:N, t1, t2]");
            return true;
        }
        NumberLiteral a;
        NumberLiteral b;
        if (!ParseLiteral(bare[0], a) || !ParseLiteral(bare[1], b)) {
            error = AtCode(L"WM6002", line, L"=[group:N, t1, t2] 里的 t1、t2 要是数字，可带 ms / s / m / bt 单位");
            return true;
        }
        tag.start = a.value;
        tag.end = b.value;
        tag.startUnit = a.unit;
        tag.endUnit = b.unit;
        tag.hasRange = true;
    }
    text = text.substr(0, open);
    Trim(text);
    return true;
}

bool IsCloseBrace(const std::wstring& text) {
    std::wstring t = text;
    Trim(t);
    if (t == L"}") {
        return true;
    }
    if (t.size() == 2 && t[0] == L'}' && t[1] == L';') {
        return true;
    }
    return false;
}

int ParenDepth(const std::wstring& text) {
    int depth = 0;
    for (wchar_t ch : text) {
        if (ch == L'(') {
            ++depth;
        } else if (ch == L')' && depth > 0) {
            --depth;
        }
    }
    return depth;
}

// Warnings go to stderr as UTF-8 so redirection to a file stays readable; the
// console code page is not something the chart loader should depend on.
void WarnStderr(const std::wstring& text) {
    const std::string utf8 = platform::ToUtf8(text + L"\n");
    std::fwrite(utf8.data(), 1, utf8.size(), stderr);
    std::fflush(stderr);
}

std::wstring ErrorFilePath(const std::wstring& chartPath) {
    size_t slash = chartPath.find_last_of(L"\\/");
    size_t dot = chartPath.find_last_of(L'.');
    if (dot != std::wstring::npos && (slash == std::wstring::npos || dot > slash)) {
        return chartPath.substr(0, dot) + L".error.txt";
    }
    return chartPath + L".error.txt";
}

// Writes "<chart>.error.txt" next to the chart: the whole point of that file is
// that a bad chart leaves a readable report behind instead of vanishing into a
// status bar.
void WriteErrorFile(const std::wstring& chartPath, const std::wstring& message) {
    const std::wstring stamp = platform::LocalTimeStamp();

    std::wstring body;
    body += L"WindowsMove 谱面诊断\r\n";
    body += L"谱面：" + chartPath + L"\r\n";
    body += L"时间：" + stamp + L"\r\n";
    body += L"原因：" + message + L"\r\n";
    body += L"\r\n";
    body += L"改好谱面后重新载入，这个文件会在解析成功时自动删掉。\r\n";

    platform::WriteUtf8File(ErrorFilePath(chartPath), body);
}

// ---- Bezier ---------------------------------------------------------------

// De Casteljau on the control polygon: works for any number of points, so a
// movePosition() with 2 points is a straight line and 4 points is a cubic.
void EvaluateBezier(const std::vector<platform::Point>& pts, double u, double& x, double& y) {
    std::vector<double> px;
    std::vector<double> py;
    px.reserve(pts.size());
    py.reserve(pts.size());
    for (const platform::Point& p : pts) {
        px.push_back(static_cast<double>(p.x));
        py.push_back(static_cast<double>(p.y));
    }

    const size_t n = px.size();
    for (size_t k = 1; k < n; ++k) {
        for (size_t i = 0; i + k < n; ++i) {
            px[i] = px[i] + (px[i + 1] - px[i]) * u;
            py[i] = py[i] + (py[i + 1] - py[i]) * u;
        }
    }
    x = px[0];
    y = py[0];
}

// ---- clock time ------------------------------------------------------------

// ---- easing ----------------------------------------------------------------

namespace {

// Resolves the right-hand side of `mod:`. linear and none are the kernel's own;
// any other name has to be provided by a plugin that the chart turned on, and
// `why` says so -- with the plugin's name when the curve exists but is not
// switched on, because "unknown" would send the author hunting for a typo that
// is not there. Names compare through plugins::CurveKey, so "Cubic-Out",
// "cubic out" and "cubicout" are one name.
bool ResolveCurve(const std::wstring& raw, GroupCurve& out, std::wstring& why) {
    const std::wstring key = plugins::CurveKey(raw);
    if (key.empty() || key == L"none" || key == L"linear") {
        out = GroupCurve{};
        return true;
    }
    WmCurveFn fn = nullptr;
    void* user = nullptr;
    if (!plugins::BindCurve(raw, &fn, &user, why)) {
        return false;
    }
    out.name = key;
    out.fn = fn;
    out.user = user;
    return true;
}

} // namespace

// Progress curve of a group: input 0..1, output fed back as progress.
//
// The identity is the only curve the kernel has. Sine, cubic, back, elastic,
// bounce and the crossfade family all live in a plugin now, and the kernel does
// not clamp a plugin's answer -- back dips below zero and elastic overshoots one
// on purpose, and that is the whole reason those curves exist. Only the input is
// clamped, because progress outside 0..1 is a bug in the timeline, not a style.
double EaseProgress(const GroupCurve& curve, double u) {
    const double t = std::clamp(u, 0.0, 1.0);
    if (curve.fn == nullptr) {
        return t;
    }
    return curve.fn(curve.user, t);
}

// bpm of a clock at master time t, following its bpm ramps.
double ClockBpmAt(const Clock& c, double t) {
    double bpm = c.bpm;
    for (const ParamSegment& p : c.params) {
        if (t <= p.startMs) {
            break;
        }
        if (t >= p.endMs) {
            bpm = p.to;
            continue;
        }
        const double u = (t - p.startMs) / (p.endMs - p.startMs);
        bpm = p.from + (p.to - p.from) * u;
    }
    return bpm;
}

// Local time of a clock at master time t: the clock runs at bpm / reference bpm,
// so a clock with a higher bpm plays its statements faster. On beat charts the
// reference is the master bpm; on ms charts (where the master has no bpm) the
// reference is the clock's own declared bpm, so bpm ramps still mean something.
double ClockLocalMs(const Clock& c, double t, double masterBpm) {    if (t <= c.startMs) {
        return 0.0;
    }
    const double reference = (masterBpm > 0.0) ? masterBpm : c.bpm;
    if (reference <= 0.0) {
        return t - c.startMs;
    }

    std::vector<double> breakpoints;
    breakpoints.push_back(c.startMs);
    breakpoints.push_back(t);
    for (const ParamSegment& p : c.params) {
        if (p.startMs > c.startMs && p.startMs < t) {
            breakpoints.push_back(p.startMs);
        }
        if (p.endMs > c.startMs && p.endMs < t) {
            breakpoints.push_back(p.endMs);
        }
    }
    std::sort(breakpoints.begin(), breakpoints.end());

    double local = 0.0;
    for (size_t i = 1; i < breakpoints.size(); ++i) {
        const double a = breakpoints[i - 1];
        const double b = breakpoints[i];
        if (b <= a) {
            continue;
        }
        // bpm varies linearly, so the rate integral over the piece is a trapezoid.
        local += 0.5 * (ClockBpmAt(c, a) + ClockBpmAt(c, b)) * (b - a);
    }
    return local / reference;
}

// Inverse of ClockLocalMs: the master time at which this clock reports `localMs`.
// A clock's local time only grows (bpm > 0), so bisection is enough.
double ClockMasterAt(const Clock& c, double localMs, double masterBpm) {
    if (localMs <= 0.0) {
        return c.startMs;
    }
    if (ClockLocalMs(c, c.endMs, masterBpm) <= localMs) {
        return c.endMs;
    }
    double lo = c.startMs;
    double hi = c.endMs;
    for (int i = 0; i < 40; ++i) {
        const double mid = 0.5 * (lo + hi);
        if (ClockLocalMs(c, mid, masterBpm) < localMs) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    return 0.5 * (lo + hi);
}

} // namespace


const wchar_t* UnitsName(ChartUnits units) {
    return units == ChartUnits::Beats ? L"beat" : L"ms";
}

const wchar_t* CoordUnitsName(CoordUnits units) {
    return units == CoordUnits::Percent ? L"percent" : L"px";
}

std::wstring CoordSystemText(const CoordSystem& system) {
    switch (system.kind) {
    case CoordKind::Window:
        return L"(window," + std::to_wstring(system.index) + L")";
    case CoordKind::Object:
        return L"(object," + std::to_wstring(system.index) + L")";
    default:
        return L"screen";
    }
}

bool Chart::Empty() const {
    if (!objects.empty()) {
        return false;
    }
    for (const Clock& c : clocks) {
        if (!c.moves.empty() || !c.sizes.empty() || !c.winParams.empty() ||
            !c.objParams.empty() || !c.shows.empty()) {
            return false;
        }
    }
    return true;
}

size_t Chart::ObjectCount() const {
    return objects.size();
}

size_t Chart::ShowCount() const {
    size_t n = 0;
    for (const Clock& c : clocks) {
        n += c.shows.size();
    }
    return n;
}

const ChartObject* Chart::FindObject(int index) const {
    for (const ChartObject& o : objects) {
        if (o.index == index) {
            return &o;
        }
    }
    return nullptr;
}

const ChartColor* Chart::FindColor(int index) const {
    for (const ChartColor& c : colors) {
        if (c.index == index) {
            return &c;
        }
    }
    return nullptr;
}

const ChartShape* Chart::FindShape(int index) const {
    for (const ChartShape& s : shapes) {
        if (s.index == index) {
            return &s;
        }
    }
    return nullptr;
}

ChartShape* Chart::FindShape(int index) {
    for (ChartShape& s : shapes) {
        if (s.index == index) {
            return &s;
        }
    }
    return nullptr;
}

size_t Chart::MoveCount() const {
    size_t n = 0;
    for (const Clock& c : clocks) {
        n += c.moves.size();
    }
    return n;
}

size_t Chart::SizeCount() const {
    size_t n = 0;
    for (const Clock& c : clocks) {
        n += c.sizes.size();
    }
    return n;
}

size_t Chart::GroupMemberCount(int group) const {
    size_t n = 0;
    for (const Clock& c : clocks) {
        for (const MoveSegment& m : c.moves) {
            if (m.group == group) {
                ++n;
            }
        }
        for (const SizeSegment& s : c.sizes) {
            if (s.group == group) {
                ++n;
            }
        }
        for (const WindowParamSegment& p : c.winParams) {
            if (p.group == group) {
                ++n;
            }
        }
        for (const ObjectParamSegment& p : c.objParams) {
            if (p.group == group) {
                ++n;
            }
        }
    }
    return n;
}

size_t Chart::ParamAnimCount() const {
    size_t n = 0;
    for (const Clock& c : clocks) {
        n += c.winParams.size() + c.objParams.size();
    }
    return n;
}

const Group* Chart::FindGroup(int number) const {
    for (const Group& g : groups) {
        if (g.number == number) {
            return &g;
        }
    }
    return nullptr;
}

size_t Chart::WindowCount() const {
    return windows.size();
}

const ChartWindow* Chart::WindowAt(int index) const {
    for (const ChartWindow& w : windows) {
        if (w.index == index) {
            return &w;
        }
    }
    return nullptr;
}

const WindowBinding* Chart::FindBinding(int index) const {
    for (const WindowBinding& b : bindings) {
        if (b.index == index) {
            return &b;
        }
    }
    return nullptr;
}

std::vector<int> Chart::NeededWindows() const {
    std::vector<int> indexes;
    for (const ChartWindow& w : windows) {
        indexes.push_back(w.index);
    }
    for (const WindowBinding& b : bindings) {
        indexes.push_back(b.index);
    }
    for (const ChartObject& o : objects) {
        if (o.window >= 0) {
            indexes.push_back(o.window);
        }
    }
    for (const Clock& c : clocks) {
        for (const ObjectShowSegment& s : c.shows) {
            if (s.windows.empty()) {
                if (const ChartObject* o = FindObject(s.object)) {
                    if (o->window >= 0) {
                        indexes.push_back(o->window);
                    }
                }
            } else {
                indexes.insert(indexes.end(), s.windows.begin(), s.windows.end());
            }
        }
    }
    for (const Clock& c : clocks) {
        for (const MoveSegment& m : c.moves) {
            if (m.windows.empty()) {
                indexes.push_back(0);
            } else {
                indexes.insert(indexes.end(), m.windows.begin(), m.windows.end());
            }
        }
        for (const SizeSegment& s : c.sizes) {
            if (s.windows.empty()) {
                indexes.push_back(0);
            } else {
                indexes.insert(indexes.end(), s.windows.begin(), s.windows.end());
            }
        }
        for (const WindowParamSegment& p : c.winParams) {
            indexes.push_back(p.window);
        }
    }
    for (const TransformSegment& tr : transforms) {
        for (const BlendTrack& track : tr.tracks) {
            if (track.kind != BlendKind::ObjectParam) {
                indexes.push_back(track.index);
            }
        }
    }
    std::sort(indexes.begin(), indexes.end());
    indexes.erase(std::unique(indexes.begin(), indexes.end()), indexes.end());
    return indexes;
}

namespace {

struct Call {
    size_t       line = 0;
    int          clockNumber = 0;
    int          group = 0;     // =[group:N], 0 = none
    GroupTag     tag;           // the full tag, including an optional group range
    std::vector<int> windows;   // <clock=N, window=(…)> targets, may be empty
    std::wstring name;    // as written
    std::wstring args;
    // A plugin's trajectory arrives as numbers, not text: t1, t2, x0, y0, …
    // in the chart's units, exactly what `movePosition` would have parsed. It is
    // carried here so the one resolution path handles both spellings and a
    // plugin's path obeys the same units, reference and transform rules.
    std::vector<double> numbers;
    int          reference = -1;   // <reference=N>: coordinates live in window N's frame
    bool         hasTransform = false;   // <transform:(A,B)>, written or inherited
    bool         wroteTransform = false; // …and it was written on this statement
    CoordSystem  fromCoord{};
    CoordSystem  toCoord{};
    int          transform = -1;   // member of a transform(…) { } { } block
    int          transformSlot = 0;   // 0 = first block (A), 1 = second block (B)
    // <compile=…>, written on this statement or inherited from its block. Auto
    // means "the compiler picks the highest-priority way it implements".
    CompileMode  compile = CompileMode::Auto;
    // The method name when <compile=…> named a plugin's way instead of one of the
    // kernel's four; empty otherwise. Only a handler event can be carried out by a
    // method: it is a way of running an event, and every other statement is baked
    // into rows before playback ever sees it.
    std::wstring compileName;
    // …and whether it was written on this statement rather than inherited from its
    // block. A block may say "the events in here run by `wobble`" and still hold
    // the animation those events drive; a statement that bakes is not an event, so
    // inheritance stops at it -- but `<compile=wobble>` written on a `move` is the
    // author asking for something that cannot happen, and that is refused.
    bool         compileNameExplicit = false;
    // …and whether *any* `<compile=…>` was written on this line, kernel names
    // included. The same rule covers `tween` / `eval`: a block may say "what runs
    // in here is carried across a span", and the animation inside it still has to
    // bake, because a baked file that also wrote the endpoints would hold the same
    // numbers twice. Written on the line itself, it is refused (WM6011).
    bool         compileWritten = false;
    // The block this statement sits in, 0 = top level. Only a handler event asks
    // -- its moment is the start of its scope, and that is resolved after every
    // other statement has been timed.
    int          block = 0;
};

struct Tangent {
    size_t     line = 0;
    int        number = 0;
    GroupCurve curve;
};

bool FindClock(Chart& chart, int number, Clock** out) {
    for (Clock& c : chart.clocks) {
        if (c.number == number) {
            *out = &c;
            return true;
        }
    }
    return false;
}

} // namespace

// A chart is: `Key:Value` header lines, createClock(...) declarations, adjustClock(...)
// ramps, and movePosition / controlSize calls. A call is attached to the master
// clock unless preceded by <clock=N>, which scopes the next statement, or by
// <clock=N>{ ... }, which scopes a group.
// ---- grouped colour / template helpers -----------------------------------

std::wstring UnquoteText(std::wstring s) {
    Trim(s);
    if (s.size() >= 2 && ((s.front() == L'"' && s.back() == L'"') ||
                          (s.front() == L'\'' && s.back() == L'\''))) {
        s = s.substr(1, s.size() - 2);
    }
    return s;
}

// Turns the non-basic shape forms into one outline. `polygon` reads `points`,
// `path` reads path data, and anything else is offered to the generator plug-ins
// (star, ngon, arrow, cross ...). Basic rectangle / round / rounded never reach
// here: the callers keep their own radius handling.
//
// The result is always ObjectShapeKind::Path in 0..1 box space, so the painter,
// the compiled format and the animation path all have exactly one case to know.
bool BuildShapeOutline(const std::wstring& type, const std::wstring& pathText, bool hasPath,
                       const std::wstring& pointsText, bool hasPoints,
                       const std::vector<std::pair<std::wstring, std::wstring>>& params,
                       ObjectShapeKind& kind, ChartShape& shape, std::wstring& why) {
    if (hasPath && hasPoints) {
        why = L"path 和 points 只能写一个";
        return false;
    }
    if (hasPath) {
        if (!params.empty()) {
            why = L"写了 path 之后不能再带其它参数（“" + params.front().first + L"”）";
            return false;
        }
        if (!ParsePathData(UnquoteText(pathText), shape.path, why)) {
            return false;
        }
        kind = ObjectShapeKind::Path;
        shape.generator.clear();
        shape.genParams.clear();
        return true;
    }
    if (hasPoints) {
        if (!params.empty()) {
            why = L"写了 points 之后不能再带其它参数（“" + params.front().first + L"”）";
            return false;
        }
        if (!ParsePointList(pointsText, shape.path, why)) {
            return false;
        }
        kind = ObjectShapeKind::Path;
        shape.generator.clear();
        shape.genParams.clear();
        return true;
    }

    const std::wstring name = Lower(type);
    if (name == L"polygon" || name == L"poly" || name == L"points") {
        why = L"polygon 要写 points: ((0,0), (1,0), (0.5,1))";
        return false;
    }
    if (name == L"path") {
        why = L"path 形状要写 path: \"M0,0 L1,0 Z\"";
        return false;
    }
    if (name.empty()) {
        why = L"createShape 必须指定 type";
        return false;
    }
    if (!shapegen::Has(name)) {
        // A shape nobody built in may still exist: plugins declare shapes under
        // `shape.<name>` and are only reachable when this chart turned them on.
        // The plugin bakes the outline here, so everything downstream keeps
        // seeing ordinary path commands.
        if (plugins::ShapeProvided(name)) {
            std::vector<std::pair<std::wstring, std::wstring>> genParams;
            for (const auto& param : params) {
                genParams.emplace_back(param.first, param.second);
            }
            if (!plugins::BuildShape(name, genParams, shape.path, why)) {
                return false;
            }
            shape.generator = name;
            shape.genParams = params;
            kind = ObjectShapeKind::Path;
            return true;
        }
        std::wstring known = L"rectangle / round / rounded / polygon / path";
        for (const std::wstring& extra : shapegen::Types()) {
            known += L" / " + extra;
        }
        for (const std::wstring& extra : plugins::ActiveShapeNames()) {
            known += L" / " + extra;
        }
        why = L"不认识的形状 “" + type + L"”，可以用：" + known;
        return false;
    }

    shapegen::Request request;
    request.type = name;
    for (const auto& param : params) {
        request.params.push_back(shapegen::Param{param.first, param.second});
    }
    if (!shapegen::Build(request, shape.path, why)) {
        if (why.empty()) {
            why = L"形状 “" + type + L"” 的参数不对";
        }
        return false;
    }
    // Kept so a later animateParameter can re-run the generator at another value.
    shape.generator = name;
    shape.genParams = params;
    kind = ObjectShapeKind::Path;
    return true;
}

// Text form of one generator parameter. A parameter the chart wrote as a whole
// number (`points: 5`, `sides: 6`) stays whole while it animates, so the
// generator's TakeCount keeps accepting it and the outline steps from five
// spikes to six instead of sliding through 5.5.
std::wstring GeneratorParamText(const std::wstring& written, double value) {
    const std::wstring text = UnquoteText(written);
    double probe = 0.0;
    const bool integral = value == std::floor(value) && std::fabs(value) < 1e9;
    const bool whole = text.empty() ? integral
                                    : (ParseNumber(text, probe) &&
                                       probe == std::floor(probe) &&
                                       std::fabs(probe) < 1e9);
    wchar_t buf[64];
    if (whole) {
        swprintf_s(buf, L"%d", static_cast<int>(std::lround(value)));
    } else {
        swprintf_s(buf, L"%.6g", value);
    }
    return buf;
}

bool ShapeOutlineAt(const ChartShape& shape,
                    const std::vector<std::pair<std::wstring, double>>& params,
                    std::vector<platform::PathOp>& out, std::wstring& why) {
    if (shape.generator.empty()) {
        out = shape.path;   // path: / points: is already the answer
        return true;
    }
    shapegen::Request request;
    request.type = shape.generator;
    for (const auto& written : shape.genParams) {
        std::wstring text = written.second;
        for (const auto& live : params) {
            if (live.first == written.first) {
                text = GeneratorParamText(written.second, live.second);
                break;
            }
        }
        request.params.push_back(shapegen::Param{written.first, text});
    }
    // A parameter the chart never wrote can still be animated (the generator's
    // own default is simply replaced).
    for (const auto& live : params) {
        bool seen = false;
        for (const auto& written : shape.genParams) {
            if (written.first == live.first) {
                seen = true;
                break;
            }
        }
        if (!seen) {
            request.params.push_back(shapegen::Param{live.first, GeneratorParamText(L"", live.second)});
        }
    }
    if (!shapegen::Build(request, out, why)) {
        if (why.empty()) {
            why = L"形状 “" + shape.generator + L"” 的参数不对";
        }
        return false;
    }
    return true;
}

// `createShape` arguments, shared by a chart's own declaration, by a module object
// materialised on first mention, and by a one-off inline `shape: (...)` group.
bool ParseShapeArgs(const std::vector<std::wstring>& args, bool chartPercent,
                    ChartShape& shape, bool& hasIndex, std::wstring& why,
                    const wchar_t** code = nullptr);

// The outline an object draws: the shape as written, with the generator
// parameters the animation is moving laid over it, or the blend of two stored
// shapes when a `parameter: object.shape` span is running.
bool ObjectOutlineAt(const Chart& chart, const ObjectGeometry& g, const ChartShape& shape,
                     std::vector<platform::PathOp>& out, std::wstring& why) {
    if (!g.morphOn) {
        return ShapeOutlineAt(shape, g.genParams, out, why);
    }
    const auto state = [&chart](int index) -> const ChartShape* {
        if (index < 0 || static_cast<size_t>(index) >= chart.shapeStates.size()) {
            return nullptr;
        }
        return &chart.shapeStates[static_cast<size_t>(index)];
    };
    const ChartShape* a = state(g.morphA);
    const ChartShape* b = state(g.morphB);
    if (a == nullptr || b == nullptr) {
        why = L"形状的两端状态丢了";
        return false;
    }
    return shapemorph::Build(a->path, b->path, g.morphT, g.morphMethod, out, why, g.morphCache);
}

bool ParseHexRgb(const std::wstring& text, uint8_t& r, uint8_t& g, uint8_t& b) {
    std::wstring t = UnquoteText(text);
    if (t.size() != 7 || t.front() != L'#') {
        return false;
    }
    for (size_t i = 1; i < t.size(); ++i) {
        if (std::iswxdigit(t[i]) == 0) {
            return false;
        }
    }
    const auto hex = [](wchar_t c) -> int {
        if (c >= L'0' && c <= L'9') {
            return c - L'0';
        }
        if (c >= L'a' && c <= L'f') {
            return c - L'a' + 10;
        }
        return c - L'A' + 10;
    };
    r = static_cast<uint8_t>(hex(t[1]) * 16 + hex(t[2]));
    g = static_cast<uint8_t>(hex(t[3]) * 16 + hex(t[4]));
    b = static_cast<uint8_t>(hex(t[5]) * 16 + hex(t[6]));
    return true;
}

uint8_t AlphaFromTransparent(double transparent) {
    return static_cast<uint8_t>(
        std::lround(255.0 * (1.0 - std::clamp(transparent, 0.0, 1.0))));
}

// Built-in colour presets. Keeping them here means `colorTemplate:` is only a
// name lookup, exactly like object templates.
bool ApplyColorTemplate(const std::wstring& name, ChartColor& c) {
    const std::wstring key = Lower(name);
    struct Pure { const wchar_t* name; uint8_t r, g, b; };
    static const Pure kPure[] = {
        { L"pure_white", 255, 255, 255 },
        { L"pure_black", 0, 0, 0 },
        { L"pure_gray", 128, 128, 128 },
        { L"pure_blue", 31, 111, 235 },
        { L"pure_red", 229, 72, 77 },
    };
    for (const Pure& p : kPure) {
        if (key == p.name) {
            c.kind = ColorKind::Pure;
            c.r = p.r;
            c.g = p.g;
            c.b = p.b;
            c.a = 255;
            c.stops.clear();
            return true;
        }
    }

    c.kind = ColorKind::Linear;
    c.direction = 90.0;
    c.stops.clear();
    if (key == L"sunset") {
        c.stops = {
            { 0.00, 0x1F, 0x1E, 0x33, 255 },
            { 0.40, 0xC2, 0x41, 0x0C, 255 },
            { 0.72, 0xF5, 0x9E, 0x0B, 255 },
            { 1.00, 0xFF, 0xE8, 0xA3, 255 },
        };
        return true;
    }
    if (key == L"ocean") {
        c.stops = {
            { 0.00, 0x03, 0x1E, 0x49, 255 },
            { 0.45, 0x0B, 0x6E, 0x99, 255 },
            { 0.78, 0x4C, 0xC9, 0xF0, 255 },
            { 1.00, 0xD6, 0xF7, 0xFF, 255 },
        };
        return true;
    }
    if (key == L"mono") {
        c.stops = {
            { 0.00, 0x11, 0x11, 0x11, 255 },
            { 0.50, 0x77, 0x77, 0x77, 255 },
            { 1.00, 0xFF, 0xFF, 0xFF, 255 },
        };
        return true;
    }
    if (key == L"rainbow") {
        c.kind = ColorKind::Surround;
        c.stops = {
            { 0.0000, 0xFF, 0x3B, 0x30, 255 },
            { 0.1667, 0xFF, 0x95, 0x00, 255 },
            { 0.3333, 0xFF, 0xCC, 0x00, 255 },
            { 0.5000, 0x34, 0xC7, 0x59, 255 },
            { 0.6667, 0x00, 0x7A, 0xFF, 255 },
            { 0.8333, 0xAF, 0x52, 0xDE, 255 },
            { 1.0000, 0xFF, 0x3B, 0x30, 255 },
        };
        return true;
    }
    return false;
}

bool ParseColorStops(const std::wstring& raw, std::vector<ColorStop>& stops,
                     std::wstring& why) {
    std::wstring t = raw;
    Trim(t);
    const std::wstring fn = L"colorgroup";
    if (Lower(t).rfind(fn, 0) != 0) {
        why = L"渐变颜色要写成 colorGroup((比例, \"#RRGGBB\", 透明度), …)";
        return false;
    }
    size_t open = t.find(L'(');
    if (open == std::wstring::npos) {
        why = L"colorGroup 缺少括号";
        return false;
    }
    if (t.back() != L')') {
        why = L"colorGroup 缺少右括号";
        return false;
    }
    std::vector<std::wstring> nodes = SplitArgs(t.substr(open + 1, t.size() - open - 2));
    if (nodes.size() < 2) {
        why = L"colorGroup 至少要有两个色标";
        return false;
    }
    std::vector<ColorStop> out;
    double last = -1.0;
    for (const std::wstring& node : nodes) {
        std::wstring n = node;
        Trim(n);
        if (n.size() < 2 || n.front() != L'(' || n.back() != L')') {
            why = L"colorGroup 的每个色标要写成 (比例, \"#RRGGBB\", 透明度)";
            return false;
        }
        std::vector<std::wstring> parts = SplitArgs(n.substr(1, n.size() - 2));
        if (parts.size() != 3) {
            why = L"colorGroup 的每个色标必须正好三个值：比例、色号、透明度";
            return false;
        }
        ColorStop s;
        if (!ParseNumber(parts[0], s.ratio) || s.ratio < 0.0 || s.ratio > 1.0) {
            why = L"色标比例要在 0 到 1 之间";
            return false;
        }
        if (s.ratio <= last) {
            why = L"色标比例必须严格递增";
            return false;
        }
        last = s.ratio;
        if (!ParseHexRgb(parts[1], s.r, s.g, s.b)) {
            why = L"色标颜色必须是传统的 #RRGGBB";
            return false;
        }
        double transparent = 0.0;
        if (!ParseNumber(parts[2], transparent) || transparent < 0.0 || transparent > 1.0) {
            why = L"色标透明度要在 0 到 1 之间（0 不透明，1 全透明）";
            return false;
        }
        s.a = AlphaFromTransparent(transparent);
        out.push_back(s);
    }
    stops = std::move(out);
    return true;
}

// Objects declared by an included module (the #define lines of lib/*.wmc).
// Parsing is single-threaded, so one pointer per run is enough; the wrappers
// around ParseChartText set it and clear it.
const preproc::Result* g_modules = nullptr;

// Reads a colour reference: either a plain number (the chart's own `color[0]`),
// or an object borrowed from a module (`core::purple`, or bare `purple` after
// `using`). A module object is materialised on first mention, which is how one
// definition can serve many charts without ever learning a number.
bool ResolveColorRef(Chart& chart, const std::wstring& text, size_t line, int& out,
                     std::wstring& error);

// Same idea for shapes: `shape: 3` is the chart's own createShape, `shape: core::pill`
// borrows one from a module and materialises it on first mention.
bool ResolveShapeRef(Chart& chart, const std::wstring& text, bool chartPercent, size_t line,
                     ObjectShapeKind& kind, double& radius, bool& radiusPercent,
                     int& shapeIndex, std::wstring& error);

bool ParseGroupedObject(const Call& call, Chart& chart, bool chartPercent,
                        double vw, double vh, ChartObject& obj,
                        std::wstring& error) {
    struct Group {
        bool                       has = false;
        std::map<std::wstring, std::wstring> fields;
    };
    Group sizeG, posG, fillG, borderG, textG, shapeG;
    std::map<std::wstring, std::wstring> top;
    std::wstring templateName;
    bool hasTemplate = false;
    std::wstring shapeRef;   // `shape: 3` / `shape: core::pill`
    bool hasShapeRef = false;

    NumberLiteral litX, litY, litW, litH, litSW, litSH;
    bool hasX = false, hasY = false, hasW = false, hasH = false;
    bool hasSW = false, hasSH = false, hasRadiusTop = false;
    bool hasDegree = false, hasScale = false, hasAnchor = false, hasCenter = false;
    bool hasLayer = false, hasFixed = false;
    bool hasSpace = false, spaceView = false;
    double degree = 0.0, scale = 1.0;
    double anchorX = 0.0, anchorY = 0.0, centerX = 0.5, centerY = 0.5;
    double layer = -1.0;
    bool fixed = false;
    bool hasIndex = false;
    bool hasFillType = false, hasFillColor = false, hasImagePath = false;
    bool hasBorderType = false, hasBorderLine = false, hasBorderColor = false,
         hasBorderThick = false;
    double borderThick = 1.0;
    bool borderThickPercent = false;
    bool hasTextContent = false, hasTextColor = false;
    bool hasFont = false;
    bool hasShapeType = false, hasShapeRadius = false;
    TextAlign align = TextAlign::Center;
    TextDirection direction = TextDirection::Horizontal;
    double marginTop = 0.0, marginRight = 0.0, marginBottom = 0.0, marginLeft = 0.0;
    bool marginPercent = true;
    std::set<std::wstring> overrideGroups;

    auto ReadGroup = [&](const std::wstring& raw, Group& g, const std::wstring& groupName) -> bool {
        std::wstring t = raw;
        Trim(t);
        if (t.size() < 2 || t.front() != L'(' || t.back() != L')') {
            error = AtCode(L"WM1006", call.line, groupName + L" 要写成 (name: value, …)");
            return false;
        }
        for (const std::wstring& part : SplitArgs(t.substr(1, t.size() - 2))) {
            if (part.empty()) {
                continue;
            }
            std::wstring n, v;
            if (!SplitNamed(part, n, v)) {
                error = AtCode(L"WM1006", call.line, groupName + L" 的参数要写成 name: value");
                return false;
            }
            g.fields[Lower(n)] = v;
        }
        g.has = true;
        return true;
    };

    auto MergeGroup = [&](const std::wstring& name, const std::wstring& raw) -> bool {
        Group* g = nullptr;
        std::wstring label;
        if (name == L"size") {
            g = &sizeG;
            label = L"size";
        } else if (name == L"position" || name == L"pos") {
            g = &posG;
            label = L"position";
        } else if (name == L"fill") {
            g = &fillG;
            label = L"fill";
        } else if (name == L"border") {
            g = &borderG;
            label = L"border";
        } else if (name == L"text" || name == L"label") {
            g = &textG;
            label = L"text";
        } else if (name == L"shape") {
            g = &shapeG;
            label = L"shape";
        } else {
            return false;
        }
        Group parsed;
        if (!ReadGroup(raw, parsed, label)) {
            return false;
        }
        for (const auto& kv : parsed.fields) {
            g->fields[kv.first] = kv.second;
        }
        g->has = true;
        return true;
    };

    // `shape` is both a group and a reference: `(type: rounded, radius: …)` writes
    // the shape inline, `3` / `core::pill` names an createShape object.
    auto ApplyShapeValue = [&](const std::wstring& raw) -> bool {
        std::wstring t = raw;
        Trim(t);
        if (!t.empty() && t.front() == L'(') {
            return MergeGroup(L"shape", raw);
        }
        if (hasShapeRef) {
            error = AtCode(L"WM5004", call.line, L"shape 只能引用一个形状对象");
            return false;
        }
        shapeRef = UnquoteText(raw);
        Trim(shapeRef);
        if (shapeRef.empty()) {
            error = AtCode(L"WM1006", call.line, L"shape 要写成 (type: …) 或形状对象的编号 / 名字");
            return false;
        }
        hasShapeRef = true;
        return true;
    };

    for (const std::wstring& arg : SplitArgs(call.args)) {
        std::wstring name, value;
        if (arg.empty()) {
            continue;
        }
        if (!SplitNamed(arg, name, value)) {
            error = AtCode(L"WM1006", call.line, L"createObject 的参数要写成 name: value，例如 "
                                          L"createObject(index: 0, template: rect, x: 0.1, "
                                          L"y: 0.1, width: 0.8, height: 0.2)");
            return false;
        }
        const std::wstring key = Lower(name);
        if (key == L"index" || key == L"number" || key == L"id" || key == L"n") {
            if (!ParseInteger(value, obj.index) || obj.index < 0 || obj.index > 65535) {
                error = AtCode(L"WM3004", call.line, L"createObject 的 index 要是 0 到 65535 的整数");
                return false;
            }
            hasIndex = true;
        } else if (key == L"template" || key == L"preset") {
            if (hasTemplate) {
                error = AtCode(L"WM5006", call.line, L"createObject 的 template 只能写一个");
                return false;
            }
            templateName = Lower(UnquoteText(value));
            hasTemplate = true;
        } else if (key == L"override") {
            std::wstring inner = value;
            Trim(inner);
            if (inner.size() < 2 || inner.front() != L'(' || inner.back() != L')') {
                error = AtCode(L"WM1006", call.line, L"override 要写成 override:(size:(…), …)");
                return false;
            }
            for (const std::wstring& part : SplitArgs(inner.substr(1, inner.size() - 2))) {
                std::wstring n, v;
                if (!SplitNamed(part, n, v)) {
                    error = AtCode(L"WM5006", call.line, L"override 只能包含六组参数");
                    return false;
                }
                const std::wstring innerKey = Lower(n);
                if (innerKey == L"shape" ? !ApplyShapeValue(v) : !MergeGroup(innerKey, v)) {
                    error = AtCode(L"WM5006", call.line, L"override 只能包含六组参数");
                    return false;
                }
                // override wins over the template shorthand below.
                overrideGroups.insert(Lower(n));
            }
        } else if (key == L"size" || key == L"position" || key == L"pos" ||
                   key == L"fill" || key == L"border" || key == L"text" ||
                   key == L"label" || key == L"shape") {
            if (hasTemplate && key != L"shape") {
                error = AtCode(L"WM5006", call.line, L"template 对象只能写模板参数，覆盖请用 override");
                return false;
            }
            if (!(key == L"shape" ? ApplyShapeValue(value) : MergeGroup(key, value))) {
                return false;
            }
        } else if (key == L"x" || key == L"left" || key == L"y" || key == L"top" ||
                   key == L"width" || key == L"height" || key == L"h" ||
                   key == L"degree" || key == L"angle" || key == L"scale" ||
                   key == L"content" || key == L"radius" || key == L"color" ||
                   key == L"font" || key == L"space" || key == L"window" ||
                   key == L"win" || key == L"anchor" || key == L"center") {
            top[key] = value;
        } else {
            error = AtCode(L"WM1005", call.line, L"createObject 不支持参数 “" + name + L"”");
            return false;
        }
    }

    if (!hasIndex) {
        error = AtCode(L"WM5002", call.line, L"createObject 必须指定 index");
        return false;
    }

    // Apply the template first; explicit six-group fields may then be layered
    // only through override. `rect` / `round` / `rounded` are filled shapes,
    // `text` is a label with no fill.
    if (hasTemplate) {
        obj.fixed = false;
        if (templateName == L"rect" || templateName == L"rectangle") {
            obj.shapeKind = ObjectShapeKind::Rectangle;
            obj.fillKind = FillKind::Color;
        } else if (templateName == L"round" || templateName == L"circle") {
            obj.shapeKind = ObjectShapeKind::Round;
            obj.fillKind = FillKind::Color;
            obj.shapeRadius = 0.5;
            obj.shapeRadiusPercent = true;
            obj.hasShapeRadius = true;
        } else if (templateName == L"rounded") {
            obj.shapeKind = ObjectShapeKind::Rounded;
            obj.fillKind = FillKind::Color;
            obj.shapeRadius = 0.1;
            obj.shapeRadiusPercent = true;
            obj.hasShapeRadius = true;
        } else if (templateName == L"text" || templateName == L"label") {
            obj.shapeKind = ObjectShapeKind::None;
            obj.fillKind = FillKind::None;
        } else {
            error = AtCode(L"WM5006", call.line, L"不认识的 template “" + templateName + L"”");
            return false;
        }
    }

    // A shape object supplies the kind and the radius before the groups are read,
    // so an object may still override the radius it inherited.
    if (hasShapeRef) {
        ObjectShapeKind refKind = ObjectShapeKind::Rectangle;
        double refRadius = 0.0;
        bool refPercent = true;
        int refIndex = -1;
        if (!ResolveShapeRef(chart, shapeRef, chartPercent, call.line, refKind, refRadius,
                             refPercent, refIndex, error)) {
            return false;
        }
        obj.shapeKind = refKind;
        obj.shapeRadius = refRadius;
        obj.shapeRadiusPercent = refPercent;
        obj.shapeIndex = refIndex;
        // A shape that carries a corner radius applies it here; the object may
        // still write its own radius, which the groups below pick up.
        obj.hasShapeRadius = refKind != ObjectShapeKind::Rectangle && refRadius > 0.0;
    }

    auto NeedLit = [&](const std::wstring& v, NumberLiteral& lit, const wchar_t* why) -> bool {
        if (!ParseLiteral(v, lit)) {
            error = AtCode(L"WM3002", call.line, why);
            return false;
        }
        return true;
    };

    // size group
    if (sizeG.has) {
        for (const auto& kv : sizeG.fields) {
            const std::wstring& k = kv.first;
            if (k == L"width" || k == L"w") {
                if (!NeedLit(kv.second, litW, L"size.width 不是数字，或单位不对")) return false;
                hasW = true;
            } else if (k == L"height" || k == L"h") {
                if (!NeedLit(kv.second, litH, L"size.height 不是数字，或单位不对")) return false;
                hasH = true;
            } else if (k == L"degree" || k == L"angle") {
                if (!ParseNumber(kv.second, degree)) {
                    error = AtCode(L"WM3001", call.line, L"size.degree 要是数字");
                    return false;
                }
                hasDegree = true;
            } else if (k == L"scale") {
                if (!ParseNumber(kv.second, scale) || scale < 0.0 || scale > 1000.0) {
                    error = AtCode(L"WM3005", call.line, L"size.scale 要是 0 到 1000 的数");
                    return false;
                }
                hasScale = true;
            } else if (k == L"fixed") {
                fixed = Lower(kv.second) == L"true" || Lower(kv.second) == L"yes" ||
                        kv.second == L"1";
                hasFixed = true;
            } else {
                error = AtCode(L"WM1005", call.line, L"size 不支持参数 “" + k + L"”");
                return false;
            }
        }
    }

    // position group: x/y, anchor, center, layer. Anchor is pinned to position;
    // centre is only the pivot of scale / degree.
    if (posG.has) {
        for (const auto& kv : posG.fields) {
            const std::wstring& k = kv.first;
            if (k == L"x" || k == L"left") {
                if (!NeedLit(kv.second, litX, L"position.x 不是数字，或单位不对")) return false;
                hasX = true;
            } else if (k == L"y" || k == L"top") {
                if (!NeedLit(kv.second, litY, L"position.y 不是数字，或单位不对")) return false;
                hasY = true;
            } else if (k == L"layer" || k == L"z") {
                if (!ParseNumber(kv.second, layer)) {
                    error = AtCode(L"WM3001", call.line, L"position.layer 要是数字");
                    return false;
                }
                hasLayer = true;
            } else if (k == L"anchor") {
                std::wstring p = kv.second;
                Trim(p);
                if (p.size() < 2 || p.front() != L'(' || p.back() != L')') {
                    error = AtCode(L"WM1006", call.line, L"anchor 要写成 (x, y)，例如 (0, 0)");
                    return false;
                }
                std::vector<std::wstring> pair = SplitArgs(p.substr(1, p.size() - 2));
                if (pair.size() != 2 || !ParseNumber(pair[0], anchorX) ||
                    !ParseNumber(pair[1], anchorY)) {
                    error = AtCode(L"WM1006", call.line, L"anchor 要写成 (x, y)");
                    return false;
                }
                hasAnchor = true;
            } else if (k == L"center") {
                std::wstring p = kv.second;
                Trim(p);
                if (p.size() < 2 || p.front() != L'(' || p.back() != L')') {
                    error = AtCode(L"WM1006", call.line, L"center 要写成 (x, y)，例如 (0.5, 0.5)");
                    return false;
                }
                std::vector<std::wstring> pair = SplitArgs(p.substr(1, p.size() - 2));
                if (pair.size() != 2 || !ParseNumber(pair[0], centerX) ||
                    !ParseNumber(pair[1], centerY)) {
                    error = AtCode(L"WM1006", call.line, L"center 要写成 (x, y)");
                    return false;
                }
                hasCenter = true;
            } else {
                error = AtCode(L"WM1005", call.line, L"position 不支持参数 “" + k + L"”");
                return false;
            }
        }
        if (!hasX || !hasY) {
            error = AtCode(L"WM5002", call.line, L"position 必须写 x 和 y");
            return false;
        }
    }

    // fill group
    if (fillG.has) {
        for (const auto& kv : fillG.fields) {
            const std::wstring& k = kv.first;
            if (k == L"type") {
                const std::wstring mode = Lower(kv.second);
                if (mode == L"none" || mode == L"empty") {
                    obj.fillKind = FillKind::None;
                } else if (mode == L"color" || mode == L"colour" || mode == L"pure") {
                    obj.fillKind = FillKind::Color;
                } else if (mode == L"img" || mode == L"image" || mode == L"picture") {
                    obj.fillKind = FillKind::Image;
                } else {
                    error = AtCode(L"WM1007", call.line, L"fill.type 要写成 none / color / img");
                    return false;
                }
                hasFillType = true;
            } else if (k == L"color" || k == L"colour") {
                if (!ResolveColorRef(chart, kv.second, call.line, obj.colorIndex, error)) {
                    return false;
                }
                hasFillColor = true;
            } else if (k == L"path" || k == L"src" || k == L"file") {
                obj.imagePath = UnquoteText(kv.second);
                hasImagePath = !obj.imagePath.empty();
            } else {
                error = AtCode(L"WM1005", call.line, L"fill 不支持参数 “" + k + L"”");
                return false;
            }
        }
    }

    // border group
    if (borderG.has) {
        for (const auto& kv : borderG.fields) {
            const std::wstring& k = kv.first;
            if (k == L"type") {
                const std::wstring mode = Lower(kv.second);
                if (mode == L"none" || mode == L"empty") {
                    obj.borderKind = BorderKind::None;
                } else if (mode == L"line" || mode == L"solid") {
                    obj.borderKind = BorderKind::Line;
                } else {
                    error = AtCode(L"WM1007", call.line, L"border.type 要写成 none / line");
                    return false;
                }
                hasBorderType = true;
            } else if (k == L"linetype" || k == L"line_type" || k == L"style") {
                const std::wstring mode = Lower(kv.second);
                if (mode == L"solid") {
                    obj.borderLine = BorderLine::Solid;
                } else if (mode == L"dashed" || mode == L"dash") {
                    obj.borderLine = BorderLine::Dashed;
                } else if (mode == L"dotted" || mode == L"dot") {
                    obj.borderLine = BorderLine::Dotted;
                } else if (mode == L"dash_dot" || mode == L"dashdot" || mode == L"dash-dot") {
                    obj.borderLine = BorderLine::DashDot;
                } else if (mode == L"dash_dot_dot" || mode == L"dashdotdot" ||
                           mode == L"dash-dot-dot") {
                    obj.borderLine = BorderLine::DashDotDot;
                } else {
                    error = AtCode(L"WM1007", call.line, L"border.lineType 要写成 solid / dashed / "
                                                  L"dotted / dash_dot / dash_dot_dot");
                    return false;
                }
                hasBorderLine = true;
            } else if (k == L"color" || k == L"colour") {
                if (!ResolveColorRef(chart, kv.second, call.line, obj.borderColorIndex, error)) {
                    return false;
                }
                hasBorderColor = true;
            } else if (k == L"thick" || k == L"width") {
                NumberLiteral lit;
                if (!ParseLiteral(kv.second, lit)) {
                    error = AtCode(L"WM3002", call.line, L"border.thick 不是数字，或单位不对（可用 px / pt）");
                    return false;
                }
                borderThick = lit.value;
                if (borderThick <= 0.0) {
                    error = AtCode(L"WM3005", call.line, L"border.thick 要大于 0");
                    return false;
                }
                borderThickPercent =
                    lit.unit == InlineUnit::Percent;
                hasBorderThick = true;
            } else {
                error = AtCode(L"WM1005", call.line, L"border 不支持参数 “" + k + L"”");
                return false;
            }
        }
    }

    // text group
    if (textG.has) {
        for (const auto& kv : textG.fields) {
            const std::wstring& k = kv.first;
            if (k == L"content" || k == L"string" || k == L"label") {
                obj.text = UnquoteText(kv.second);
                hasTextContent = true;
            } else if (k == L"align") {
                const std::wstring mode = Lower(kv.second);
                if (mode == L"left") {
                    align = TextAlign::Left;
                } else if (mode == L"center" || mode == L"middle") {
                    align = TextAlign::Center;
                } else if (mode == L"right") {
                    align = TextAlign::Right;
                } else {
                    error = AtCode(L"WM1007", call.line, L"text.align 要写成 left / center / right");
                    return false;
                }
            } else if (k == L"direction" || k == L"dir") {
                const std::wstring mode = Lower(kv.second);
                if (mode == L"h" || mode == L"horizontal") {
                    direction = TextDirection::Horizontal;
                } else if (mode == L"v" || mode == L"vertical") {
                    direction = TextDirection::Vertical;
                } else {
                    error = AtCode(L"WM1007", call.line, L"text.direction 要写成 horizontal / vertical");
                    return false;
                }
            } else if (k == L"margin") {
                std::vector<std::wstring> parts;
                std::wstring p = kv.second;
                Trim(p);
                if (p.size() >= 2 && p.front() == L'(' && p.back() == L')') {
                    parts = SplitArgs(p.substr(1, p.size() - 2));
                } else {
                    parts.push_back(p);
                }
                if (parts.size() != 1 && parts.size() != 2 && parts.size() != 4) {
                    error = AtCode(L"WM1006", call.line, L"text.margin 要写成 0、(上下, 左右) 或 (上, 右, 下, 左)");
                    return false;
                }
                auto Num = [&](const std::wstring& s, double& out) -> bool {
                    NumberLiteral lit;
                    if (!ParseLiteral(s, lit)) {
                        return false;
                    }
                    if (lit.unit == InlineUnit::Pixels) {
                        marginPercent = false;
                    } else if (lit.unit == InlineUnit::Percent) {
                        marginPercent = true;
                    }
                    out = lit.value;
                    return true;
                };
                if (parts.size() == 1) {
                    if (!Num(parts[0], marginTop)) return false;
                    marginRight = marginBottom = marginLeft = marginTop;
                } else if (parts.size() == 2) {
                    if (!Num(parts[0], marginTop) || !Num(parts[1], marginRight)) return false;
                    marginBottom = marginTop;
                    marginLeft = marginRight;
                } else {
                    if (!Num(parts[0], marginTop) || !Num(parts[1], marginRight) ||
                        !Num(parts[2], marginBottom) || !Num(parts[3], marginLeft)) {
                        return false;
                    }
                }
            } else if (k == L"color" || k == L"colour" || k == L"textcolor") {
                if (!ResolveColorRef(chart, kv.second, call.line, obj.textColorIndex, error)) {
                    return false;
                }
                hasTextColor = true;
            } else if (k == L"font") {
                std::wstring f = kv.second;
                Trim(f);
                if (f.size() >= 2 && f.front() == L'(' && f.back() == L')') {
                    for (const std::wstring& part : SplitArgs(f.substr(1, f.size() - 2))) {
                        std::wstring n, v;
                        if (!SplitNamed(part, n, v)) {
                            error = AtCode(L"WM1006", call.line, L"font 的参数要写成 name: value");
                            return false;
                        }
                        const std::wstring fn = Lower(n);
                        if (fn == L"family" || fn == L"name" || fn == L"face") {
                            obj.fontFamily = UnquoteText(v);
                        } else if (fn == L"size") {
                            NumberLiteral lit;
                            if (!ParseLiteral(v, lit) || lit.value <= 0.0) {
                                error = AtCode(L"WM3005", call.line, L"font.size 要大于 0，可带 px / pt");
                                return false;
                            }
                            obj.fontSize = lit.value;
                            obj.hasFontSize = true;
                            obj.fontSizePercent =
                                lit.unit == InlineUnit::Percent;
                        } else if (fn == L"weight") {
                            const std::wstring w = Lower(v);
                            obj.fontWeight = (w == L"bold" || w == L"700" || w == L"600") ? 1 : 0;
                        } else if (fn == L"italic") {
                            obj.italic = Lower(v) == L"true" || Lower(v) == L"yes" || v == L"1";
                        } else {
                            error = AtCode(L"WM1005", call.line, L"font 不支持参数 “" + n + L"”");
                            return false;
                        }
                    }
                } else {
                    obj.fontFamily = UnquoteText(f);
                }
                hasFont = true;
            } else {
                error = AtCode(L"WM1005", call.line, L"text 不支持参数 “" + k + L"”");
                return false;
            }
        }
    }

    // shape group. A one-off shape is parsed by the same code as `createShape`,
    // so an inline `path:` / `points:` / `type: star` behaves exactly like a
    // declared shape object: the outline moves into the chart's shape table and
    // the object only remembers its number.
    if (shapeG.has) {
        std::vector<std::wstring> shapeArgs;
        bool shapeNone = false;
        for (const auto& kv : shapeG.fields) {
            const std::wstring& k = kv.first;
            if (k == L"width" || k == L"w") {
                if (!NeedLit(kv.second, litSW, L"shape.width 不是数字，或单位不对")) return false;
                hasSW = true;
            } else if (k == L"height" || k == L"h") {
                if (!NeedLit(kv.second, litSH, L"shape.height 不是数字，或单位不对")) return false;
                hasSH = true;
            } else if (k == L"type" &&
                       (Lower(kv.second) == L"none" || Lower(kv.second) == L"empty" ||
                        Lower(kv.second) == L"no")) {
                shapeNone = true;
            } else {
                shapeArgs.push_back(k + L": " + kv.second);
            }
        }
        if (shapeNone && !shapeArgs.empty()) {
            error = AtCode(L"WM5005", call.line, L"shape.type: none 不能再带其它形状参数");
            return false;
        }
        if (shapeNone) {
            obj.shapeKind = ObjectShapeKind::None;
            hasShapeType = true;
        } else if (!shapeArgs.empty()) {
            ChartShape inlineShape;
            inlineShape.line = call.line;
            bool hasIndexInline = false;
            std::wstring shapeWhy;
            if (!ParseShapeArgs(shapeArgs, chartPercent, inlineShape, hasIndexInline, shapeWhy)) {
                error = AtCode(L"WM5005", call.line, L"shape 有问题：" + shapeWhy);
                return false;
            }
            if (inlineShape.kind == ObjectShapeKind::Path) {
                int next = 0;
                for (const ChartShape& existing : chart.shapes) {
                    next = std::max(next, existing.index + 1);
                }
                inlineShape.index = next;
                obj.shapeKind = ObjectShapeKind::Path;
                obj.shapeIndex = next;
                obj.hasShapeRadius = false;
                chart.shapes.push_back(inlineShape);
            } else {
                obj.shapeKind = inlineShape.kind;
                obj.shapeRadius = inlineShape.radius;
                obj.shapeRadiusPercent = inlineShape.radiusPercent;
                obj.hasShapeRadius = inlineShape.radius > 0.0;
            }
            hasShapeType = true;
            if (obj.hasShapeRadius) {
                hasShapeRadius = true;
            }
        }
    }

    // Template-only shorthand: x/y/width/height/degree/scale/content/radius/color.
    if (hasTemplate) {
        // A grouped `override` was parsed before this shorthand, so a key it
        // already covered must not be overwritten by the flat template form.
        auto GroupOfTopKey = [](const std::wstring& k) -> const wchar_t* {
            if (k == L"x" || k == L"y" || k == L"anchor" || k == L"center") {
                return L"position";
            }
            if (k == L"width" || k == L"height" || k == L"degree" || k == L"scale") {
                return L"size";
            }
            if (k == L"content" || k == L"font") {
                return L"text";
            }
            if (k == L"radius") {
                return L"shape";
            }
            if (k == L"color") {
                return L"fill";
            }
            return L"";
        };
        auto FindTop = [&](const wchar_t* key) -> const std::wstring* {
            auto it = top.find(key);
            if (it == top.end()) {
                return nullptr;
            }
            const wchar_t* g = GroupOfTopKey(it->first);
            if (g[0] != L'\0' && overrideGroups.count(g) != 0) {
                return nullptr;
            }
            return &it->second;
        };
        auto TopLit = [&](const wchar_t* key, NumberLiteral& lit, bool& flag,
                          const wchar_t* why) -> bool {
            const std::wstring* v = FindTop(key);
            if (v == nullptr) {
                return true;
            }
            if (!ParseLiteral(*v, lit)) {
                error = AtCode(L"WM3002", call.line, why);
                return false;
            }
            flag = true;
            return true;
        };
        if (!TopLit(L"x", litX, hasX, L"x 不是数字，或单位不对") ||
            !TopLit(L"y", litY, hasY, L"y 不是数字，或单位不对") ||
            !TopLit(L"width", litW, hasW, L"width 不是数字，或单位不对") ||
            !TopLit(L"height", litH, hasH, L"height 不是数字，或单位不对") ||
            !TopLit(L"radius", litSW, hasRadiusTop, L"radius 不是数字，或单位不对")) {
            return false;
        }
        auto it = top.find(L"degree");
        if (const std::wstring* dv = FindTop(L"degree")) {
            if (!ParseNumber(*dv, degree)) {
                error = AtCode(L"WM3001", call.line, L"degree 要是数字");
                return false;
            }
            hasDegree = true;
        }
        if (const std::wstring* sv = FindTop(L"scale")) {
            if (!ParseNumber(*sv, scale) || scale < 0.0 || scale > 1000.0) {
                error = AtCode(L"WM3005", call.line, L"scale 要是 0 到 1000 的数");
                return false;
            }
            hasScale = true;
        }
        if (const std::wstring* cv = FindTop(L"content")) {
            obj.text = UnquoteText(*cv);
            hasTextContent = true;
        }
        if (const std::wstring* colv = FindTop(L"color")) {
            if (!ResolveColorRef(chart, *colv, call.line, obj.colorIndex, error)) {
                return false;
            }
            hasFillColor = true;
            if (obj.fillKind == FillKind::None) {
                obj.fillKind = FillKind::Color;
            }
        }
        if (const std::wstring* av = FindTop(L"anchor")) {
            std::wstring p = *av;
            Trim(p);
            if (p.size() >= 2 && p.front() == L'(' && p.back() == L')') {
                std::vector<std::wstring> pair = SplitArgs(p.substr(1, p.size() - 2));
                if (pair.size() == 2 && ParseNumber(pair[0], anchorX) &&
                    ParseNumber(pair[1], anchorY)) {
                    hasAnchor = true;
                }
            }
        }
        if (const std::wstring* cenv = FindTop(L"center")) {
            std::wstring p = *cenv;
            Trim(p);
            if (p.size() >= 2 && p.front() == L'(' && p.back() == L')') {
                std::vector<std::wstring> pair = SplitArgs(p.substr(1, p.size() - 2));
                if (pair.size() == 2 && ParseNumber(pair[0], centerX) &&
                    ParseNumber(pair[1], centerY)) {
                    hasCenter = true;
                }
            }
        }
        it = top.find(L"space");
        if (it != top.end()) {
            const std::wstring mode = Lower(it->second);
            if (mode == L"screen" || mode == L"abs" || mode == L"absolute" ||
                mode == L"world") {
                hasSpace = true;
                spaceView = false;
            } else if (mode == L"view" || mode == L"client" || mode == L"showing") {
                hasSpace = true;
                spaceView = true;
            } else {
                error = AtCode(L"WM1007", call.line, L"space 要写成 screen 或 view");
                return false;
            }
        }
    }

    if (top.find(L"window") != top.end() || top.find(L"win") != top.end()) {
        const std::wstring& v = (top.find(L"window") != top.end()) ? top[L"window"]
                                                                  : top[L"win"];
        if (!ParseInteger(v, obj.window) || obj.window < 0 || obj.window > 255) {
            error = AtCode(L"WM3004", call.line, L"window 要是 0 到 255 的整数");
            return false;
        }
    }
    if (top.find(L"space") != top.end()) {
        const std::wstring mode = Lower(top[L"space"]);
        if (mode == L"screen" || mode == L"abs" || mode == L"absolute" ||
            mode == L"world") {
            hasSpace = true;
            spaceView = false;
        } else if (mode == L"view" || mode == L"client" || mode == L"showing") {
            hasSpace = true;
            spaceView = true;
        } else {
            error = AtCode(L"WM1007", call.line, L"space 要写成 screen 或 view");
            return false;
        }
    }

    obj.line = call.line;
    obj.layer = hasLayer ? layer : -1.0;
    obj.degree = hasDegree ? degree : 0.0;
    obj.scale = hasScale ? scale : 1.0;
    obj.anchorX = hasAnchor ? anchorX : 0.0;
    obj.anchorY = hasAnchor ? anchorY : 0.0;
    obj.centerX = hasCenter ? centerX : 0.5;
    obj.centerY = hasCenter ? centerY : 0.5;
    obj.fixed = fixed;
    obj.fillKind = hasFillType ? obj.fillKind
                               : (hasFillColor ? FillKind::Color : FillKind::None);
    obj.borderKind = hasBorderType ? obj.borderKind : BorderKind::None;
    obj.borderLine = hasBorderLine ? obj.borderLine : BorderLine::Solid;
    obj.borderThick = hasBorderThick ? borderThick : 1.0;
    obj.borderThickPercent = borderThickPercent;
    obj.text = hasTextContent ? obj.text : obj.text;
    obj.textAlign = align;
    obj.textDirection = direction;
    obj.marginTop = marginTop;
    obj.marginRight = marginRight;
    obj.marginBottom = marginBottom;
    obj.marginLeft = marginLeft;
    obj.marginPercent = marginPercent;

    if (!hasX || !hasY) {
        error = AtCode(L"WM5002", call.line, L"createObject 必须指定位置（position:(x,y) 或 x / y）");
        return false;
    }
    if (!hasW && !hasH) {
        error = AtCode(L"WM5002", call.line, L"createObject 必须指定尺寸（size:(width,height) 或 width / height）");
        return false;
    }
    if (fixed && hasW && !hasH) {
        litH = litW;
        hasH = true;
    } else if (fixed && hasH && !hasW) {
        litW = litH;
        hasW = true;
    } else if (!hasW || !hasH) {
        error = AtCode(L"WM5002", call.line, L"createObject 必须同时指定宽和高（fixed 除外）");
        return false;
    }
    if (obj.shapeKind != ObjectShapeKind::None && !hasShapeRadius && hasRadiusTop) {
        // A template's `radius` shorthand fills the shape radius.
        if (!ParseShapeRadiusLiteral(litSW, obj.shapeRadiusPercent, obj.shapeRadius,
                                     obj.shapeRadiusPercent)) {
            error = AtCode(L"WM3002", call.line, L"radius 不是数字，或单位不对");
            return false;
        }
        obj.hasShapeRadius = true;
    }
    if (obj.fillKind == FillKind::Image && !hasImagePath) {
        error = AtCode(L"WM5007", call.line, L"fill.type:img 必须指定 path");
        return false;
    }
    if (obj.borderKind == BorderKind::Line && !hasBorderColor) {
        error = AtCode(L"WM5002", call.line, L"border.type:line 必须指定 color");
        return false;
    }
    if (obj.shapeKind == ObjectShapeKind::None && obj.text.empty()) {
        error = AtCode(L"WM5002", call.line, L"createObject 至少要有一个 text 或 shape");
        return false;
    }

    if (obj.window >= 0 && !chart.WindowAt(obj.window)) {
        error = AtCode(L"WM5001", call.line, L"createObject 的 window " +
                                      std::to_wstring(obj.window) +
                                      L" 号窗口还没有用 createWindow 声明");
        return false;
    }
    obj.freeSpace = !(hasSpace && spaceView);
    if (!obj.freeSpace && obj.window < 0) {
        error = AtCode(L"WM5002", call.line, L"space:view 需要 window");
        return false;
    }

    auto ScreenValue = [&](const NumberLiteral& lit, bool xAxis, double& out,
                           bool& percent) -> bool {
        const wchar_t* why = nullptr;
        if (lit.unit == InlineUnit::Chart) {
            out = lit.value;
        } else if (!LiteralToChartCoord(lit, xAxis, chartPercent, vw, vh, out, why)) {
            return false;
        }
        percent = chartPercent;
        return true;
    };
    auto ViewValue = [&](const NumberLiteral& lit, double& out, bool& percent) -> bool {
        if (lit.unit == InlineUnit::Chart) {
            percent = chartPercent;
            out = lit.value;
            return true;
        }
        if (lit.unit == InlineUnit::Pixels) {
            percent = false;
            out = lit.value;
            return true;
        }
        if (lit.unit == InlineUnit::Percent) {
            percent = true;
            out = lit.value;
            return true;
        }
        return false;
    };
    bool ok = true;
    if (obj.freeSpace) {
        ok = ScreenValue(litX, true, obj.x, obj.xPercent) &&
             ScreenValue(litY, false, obj.y, obj.yPercent) &&
             ScreenValue(litW, true, obj.width, obj.wPercent) &&
             ScreenValue(litH, false, obj.height, obj.hPercent);
    } else {
        ok = ViewValue(litX, obj.x, obj.xPercent) &&
             ViewValue(litY, obj.y, obj.yPercent) &&
             ViewValue(litW, obj.width, obj.wPercent) &&
             ViewValue(litH, obj.height, obj.hPercent);
    }
    if (!ok) {
        error = AtCode(L"WM3002", call.line, L"createObject 的坐标单位不对（可用 px / pt）");
        return false;
    }
    if (obj.width <= 0.0 || obj.height <= 0.0 ||
        std::fabs(obj.width) > 20000.0 || std::fabs(obj.height) > 20000.0) {
        error = AtCode(L"WM3003", call.line, L"createObject 的宽高需要大于 0 且不超过 20000");
        return false;
    }
    if (std::fabs(obj.x) > 100000.0 || std::fabs(obj.y) > 100000.0) {
        error = AtCode(L"WM3003", call.line, L"createObject 的坐标超出允许范围");
        return false;
    }
    if (hasSW) {
        bool pct = false;
        bool got = obj.freeSpace ? ScreenValue(litSW, true, obj.shapeWidth, pct)
                                 : ViewValue(litSW, obj.shapeWidth, pct);
        if (!got || obj.shapeWidth <= 0.0) {
            error = AtCode(L"WM3002", call.line, L"shape.width 单位不对或不是正数");
            return false;
        }
        obj.shapeWidthPercent = pct;
        obj.hasShapeWidth = true;
    }
    if (hasSH) {
        bool pct = false;
        bool got = obj.freeSpace ? ScreenValue(litSH, false, obj.shapeHeight, pct)
                                 : ViewValue(litSH, obj.shapeHeight, pct);
        if (!got || obj.shapeHeight <= 0.0) {
            error = AtCode(L"WM3002", call.line, L"shape.height 单位不对或不是正数");
            return false;
        }
        obj.shapeHeightPercent = pct;
        obj.hasShapeHeight = true;
    }
    if (obj.shapeKind == ObjectShapeKind::None) {
        obj.shapeWidth = 0.0;
        obj.shapeHeight = 0.0;
        obj.hasShapeWidth = false;
        obj.hasShapeHeight = false;
            obj.shapeRadius = 0.0;
            obj.hasShapeRadius = false;
    }
    return true;
}

bool ParseGroupedColorArgs(const std::vector<std::wstring>& args, ChartColor& color,
                           bool& hasIndex, std::wstring& why, const wchar_t** code = nullptr) {
    bool hasType = false;
    bool hasRgb = false;
    bool hasTransparent = false;
    bool hasGradientType = false;
    bool hasDirection = false;
    bool hasControl = false;
    bool hasStops = false;
    bool hasTemplate = false;
    double transparent = 0.0;
    std::wstring templateName;

    std::function<bool(const std::vector<std::wstring>&)> ParseFields;
    ParseFields = [&](const std::vector<std::wstring>& list) -> bool {
        for (const std::wstring& arg : list) {
            if (arg.empty()) {
                continue;
            }
            std::wstring rawArg = arg;
            Trim(rawArg);
            if (Lower(rawArg).rfind(L"colorgroup", 0) == 0) {
                continue;   // handled by the dedicated stop-list pass
            }
            std::wstring name;
            std::wstring value;
            if (!SplitNamed(arg, name, value)) {
                why = L"createColor 的参数要写成 name: value";
                return false;
            }
            if (name == L"index" || name == L"id" || name == L"n") {
                if (!ParseInteger(value, color.index) || color.index < 0 || color.index > 65535) {
                    why = L"createColor 的 index 要是 0 到 65535 的整数";
                    return false;
                }
                hasIndex = true;
            } else if (name == L"colortemplate" || name == L"color_template" ||
                       name == L"preset") {
                if (hasTemplate) {
                    why = L"createColor 的 colorTemplate 只能写一个";
                    return false;
                }
                templateName = UnquoteText(value);
                if (!ApplyColorTemplate(templateName, color)) {
                    why = L"不认识的 colorTemplate “" + templateName + L"”";
                    return false;
                }
                hasTemplate = true;
                hasType = true;
                if (color.kind == ColorKind::Pure) {
                    hasRgb = true;
                    hasTransparent = true;
                } else {
                    hasGradientType = true;
                    hasStops = true;
                    if (color.kind == ColorKind::Linear) {
                        hasDirection = true;
                    } else {
                        hasControl = true;
                    }
                }
            } else if (name == L"override") {
                std::wstring inner = value;
                Trim(inner);
                if (inner.size() < 2 || inner.front() != L'(' || inner.back() != L')') {
                    why = L"createColor 的 override 要写成 override:(type: …, rgb: …)";
                    return false;
                }
                if (!ParseFields(SplitArgs(inner.substr(1, inner.size() - 2)))) {
                    return false;
                }
            } else if (name == L"type") {
                const std::wstring mode = Lower(value);
                if (mode == L"pure" || mode == L"solid") {
                    color.kind = ColorKind::Pure;
                } else if (mode == L"gradient") {
                    color.kind = ColorKind::Linear;
                } else {
                    why = L"createColor 的 type 要写成 pure 或 gradient";
                    return false;
                }
                hasType = true;
            } else if (name == L"rgb" || name == L"color" || name == L"hex") {
                if (!ParseHexRgb(value, color.r, color.g, color.b)) {
                    why = L"纯色 rgb 要写成传统的 \"#RRGGBB\"";
                    return false;
                }
                hasRgb = true;
            } else if (name == L"transparent" || name == L"transparency") {
                if (!ParseNumber(value, transparent) || transparent < 0.0 ||
                    transparent > 1.0) {
                    why = L"createColor 的 transparent 要在 0 到 1 之间（0 不透明，1 全透明）";
                    return false;
                }
                color.a = AlphaFromTransparent(transparent);
                hasTransparent = true;
            } else if (name == L"gradienttype" || name == L"gradient_type") {
                const std::wstring mode = Lower(value);
                if (mode == L"linear") {
                    color.kind = ColorKind::Linear;
                } else if (mode == L"radial") {
                    color.kind = ColorKind::Radial;
                } else if (mode == L"surround" || mode == L"conic") {
                    color.kind = ColorKind::Surround;
                } else {
                    why = L"gradientType 要写成 linear / radial / surround";
                    return false;
                }
                hasGradientType = true;
            } else if (name == L"direction" || name == L"angle") {
                if (!ParseNumber(value, color.direction)) {
                    why = L"渐变 direction 要是数字（度，0° 左→右，顺时针为正）";
                    return false;
                }
                hasDirection = true;
            } else if (name == L"controlpoint" || name == L"control_point" ||
                       name == L"centerpoint") {
                std::wstring p = value;
                Trim(p);
                if (p.size() < 2 || p.front() != L'(' || p.back() != L')') {
                    why = L"controlPoint 要写成 (x, y)";
                    return false;
                }
                std::vector<std::wstring> pair = SplitArgs(p.substr(1, p.size() - 2));
                if (pair.size() != 2 || !ParseNumber(pair[0], color.controlX) ||
                    !ParseNumber(pair[1], color.controlY)) {
                    why = L"controlPoint 要写成 (x, y)";
                    return false;
                }
                hasControl = true;
            } else if (name == L"colorgroup" || name == L"color_group") {
                why = L"colorGroup 要直接写在参数列表里，不写成 name: value";
                return false;
            } else {
                why = L"createColor 不支持参数 “" + name + L"”";
                if (code != nullptr) {
                    *code = L"WM1005";
                }
                return false;
            }
        }
        return true;
    };

    // `colorGroup(...)` has no `name:` prefix; pull it out before the named pass.
    for (const std::wstring& arg : args) {
        std::wstring a = arg;
        Trim(a);
        if (Lower(a).rfind(L"colorgroup", 0) == 0) {
            if (hasStops) {
                why = L"colorGroup 只能写一个";
                return false;
            }
            if (!ParseColorStops(a, color.stops, why)) {
                return false;
            }
            hasStops = true;
        }
    }
    if (!ParseFields(args)) {
        return false;
    }

    if (!hasIndex) {
        why = L"createColor 必须指定 index";
        return false;
    }
    if (!hasType && !hasTemplate) {
        why = L"createColor 必须指定 type: pure / gradient，或 colorTemplate";
        return false;
    }
    if (color.kind == ColorKind::Pure) {
        if (!hasRgb) {
            why = L"纯色 createColor 必须指定 rgb: \"#RRGGBB\"";
            return false;
        }
        if (hasGradientType || hasDirection || hasControl || hasStops) {
            why = L"纯色 createColor 不能写渐变字段";
            return false;
        }
        if (!hasTransparent) {
            color.a = 255;
        }
        color.stops.clear();
    } else {
        if (!hasGradientType && !hasTemplate) {
            why = L"渐变 createColor 必须指定 gradientType";
            return false;
        }
        if (color.kind == ColorKind::Linear && !hasDirection && !hasTemplate) {
            why = L"linear 渐变必须指定 direction";
            return false;
        }
        if (!hasStops) {
            why = L"渐变 createColor 必须指定 colorGroup";
            return false;
        }
        if (color.kind != ColorKind::Linear && !hasControl) {
            color.controlX = 0.5;
            color.controlY = 0.5;
        }
    }
    return true;
}

// A colour reference is either the chart's own number or a module object. The
// first mention of `core::purple` in a chart allocates a number, parses the
// module's createColor arguments with that number injected, and remembers the slot
// so a second mention reuses it.
bool ResolveColorRef(Chart& chart, const std::wstring& text, size_t line, int& out,
                     std::wstring& error) {
    std::wstring value = text;
    Trim(value);

    double number = 0.0;
    if (ParseNumber(value, number)) {
        if (number < 0.0 || number > 65535.0 || number != static_cast<double>(
                                                          static_cast<int>(number))) {
            error = AtCode(L"WM3004", line, L"颜色编号要是 0 到 65535 的整数");
            return false;
        }
        out = static_cast<int>(number);
        return true;
    }

    const preproc::ObjectDef* def = nullptr;
    if (g_modules != nullptr) {
        for (const preproc::ObjectDef& candidate : g_modules->objects) {
            if (candidate.fullName == value) {
                def = &candidate;
                break;
            }
        }
    }
    if (def == nullptr) {
        error = AtCode(L"WM9005", line, L"颜色要么写编号，要么写模块里的颜色对象（模块::名字）；"
                             L"找不到 “" + value + L"”");
        return false;
    }

    const auto known = chart.moduleSlots.find(def->fullName);
    if (known != chart.moduleSlots.end()) {
        out = known->second;
        return true;
    }
    if (Lower(def->generator) != L"createcolor" && Lower(def->generator) != L"color") {
        error = AtCode(L"WM9004", line, L"“" + def->fullName + L"” 是 " + def->generator +
                             L" 生成的对象，不能当颜色用");
        return false;
    }

    int next = 0;
    for (const ChartColor& existing : chart.colors) {
        if (existing.index >= next) {
            next = existing.index + 1;
        }
    }

    Call call;
    call.line = def->line;
    call.name = L"createColor";
    call.args = def->args.empty() ? (L"index: " + std::to_wstring(next))
                                  : (def->args + L", index: " + std::to_wstring(next));

    ChartColor color;
    bool hasIndex = false;
    std::wstring why;
    if (!ParseGroupedColorArgs(SplitArgs(call.args), color, hasIndex, why)) {
        error = AtCode(L"WM9004", line, L"模块对象 “" + def->fullName + L"” 有问题：" + why);
        return false;
    }
    color.index = next;
    chart.colors.push_back(color);
    chart.moduleSlots[def->fullName] = next;
    out = next;
    return true;
}

// `identity` in a value pair means "what the object already is": its own shape,
// or the coordinates it was declared with. `self` / `current` / `原样` are
// accepted spellings. A bare word can never be mistaken for a number.
bool IsIdentityWord(const std::wstring& text) {
    std::wstring t = text;
    Trim(t);
    if (t.size() >= 2 && (t.front() == L'"' || t.front() == L'\'') && t.back() == t.front()) {
        t = t.substr(1, t.size() - 2);
        Trim(t);
    }
    t = Lower(t);
    return t == L"identity" || t == L"self" || t == L"current" || t == L"原样" || t == L"自己";
}

// One end of `value: (identity, cross)` for `parameter: object.shape`:
//   identity        the object's own shape
//   shape[3]        another createShape declaration
//   cross           an inline generator; its unwritten parameters inherit from
//                   the object's own shape when the type matches, and fall back
//                   to the type's defaults when it does not
struct ShapeStateSpec {
    bool identity = false;
    bool byIndex = false;
    int  index = -1;
    std::wstring type;
    std::vector<std::pair<std::wstring, std::wstring>> params;
};

bool ParseShapeStateSpec(const std::wstring& text, ShapeStateSpec& spec, std::wstring& why) {
    std::wstring t = text;
    Trim(t);
    if (t.size() >= 2 && (t.front() == L'"' || t.front() == L'\'') && t.back() == t.front()) {
        t = t.substr(1, t.size() - 2);
        Trim(t);
    }
    if (t.empty()) {
        why = L"形状状态是空的";
        return false;
    }
    if (IsIdentityWord(t)) {
        spec.identity = true;
        return true;
    }
    const std::wstring low = Lower(t);
    if (low.rfind(L"shape[", 0) == 0 && t.back() == L']') {
        int index = 0;
        if (!ParseInteger(t.substr(6, t.size() - 7), index) || index < 0 || index > 65535) {
            why = L"shape[…] 里的编号要是 0 到 65535 的整数";
            return false;
        }
        spec.byIndex = true;
        spec.index = index;
        return true;
    }
    const size_t lp = t.find(L'(');
    if (lp == std::wstring::npos) {
        spec.type = t;
        return true;
    }
    if (t.back() != L')') {
        why = L"形状状态 “" + t + L"” 少一个右括号";
        return false;
    }
    spec.type = t.substr(0, lp);
    Trim(spec.type);
    if (spec.type.empty()) {
        why = L"形状状态 “" + t + L"” 没写类型";
        return false;
    }
    for (const std::wstring& piece : SplitArgs(t.substr(lp + 1, t.size() - lp - 2))) {
        if (piece.empty()) {
            continue;
        }
        std::wstring name;
        std::wstring value;
        if (!SplitNamed(piece, name, value)) {
            why = L"形状参数要写成 name: value（“" + piece + L"”）";
            return false;
        }
        spec.params.push_back({Lower(name), value});
    }
    return true;
}

// Turns one end of the pair into a concrete outline. Both ends are stored as
// baked paths, so the compiled side never has to know about generators.
// `identity` in a value pair means the value the object has at the instant the
// statement starts -- not what createObject declared. If an earlier statement is
// still running at that instant, that is what it reads; with a gap in between,
// the object has fallen back to its declaration, and that is what identity gives.
// Statements are parsed top-down, so "earlier" is simply what is already in the
// clock.
bool IdentityScalarAt(const Clock& clock, int objectIndex, const ChartObject& obj,
                      ObjectParamProp prop, double atMs, double& value, bool& percent,
                      size_t line, std::wstring& error, int depth,
                      const ObjectParamSegment* skip = nullptr) {
    if (depth > 8) {
        error = AtCode(L"WM5008", line, L"identity 套得太深：前一段自己也用 identity 收的尾");
        return false;
    }
    const ObjectParamSegment* prev = nullptr;
    for (const ObjectParamSegment& p : clock.objParams) {
        if (&p == skip || p.object != objectIndex || p.prop != prop) {
            continue;
        }
        if (p.startMs <= atMs && atMs <= p.endMs) {
            prev = &p;   // a later statement wins, as it does at playback
        }
    }
    if (prev == nullptr) {
        switch (prop) {
        case ObjectParamProp::X:
            value = obj.x;
            percent = obj.xPercent;
            return true;
        case ObjectParamProp::Y:
            value = obj.y;
            percent = obj.yPercent;
            return true;
        case ObjectParamProp::Width:
            value = obj.width;
            percent = obj.wPercent;
            return true;
        case ObjectParamProp::Height:
            value = obj.height;
            percent = obj.hPercent;
            return true;
        default:
            error = AtCode(L"WM5008", line, L"identity 只能用在位置 / 尺寸上");
            return false;
        }
    }
    const double span = prev->endMs - prev->startMs;
    double u = (span > 0.0) ? (atMs - prev->startMs) / span : 1.0;
    u = std::clamp(u, 0.0, 1.0);
    double from = prev->from;
    double to = prev->to;
    bool fromPercent = prev->percent;
    bool toPercent = prev->percent;
    if (prev->fromIdentity &&
        !IdentityScalarAt(clock, objectIndex, obj, prop, prev->startMs, from, fromPercent,
                          line, error, depth + 1, prev)) {
        return false;
    }
    if (prev->toIdentity &&
        !IdentityScalarAt(clock, objectIndex, obj, prop, prev->endMs, to, toPercent, line,
                          error, depth + 1, prev)) {
        return false;
    }
    if (fromPercent != toPercent) {
        error = AtCode(L"WM3002", line, L"identity 前面那一段的两端单位不一致，identity 取不到一个数");
        return false;
    }
    value = from + (to - from) * u;
    percent = fromPercent;
    return true;
}

// Same idea for the shape group: the outline the object draws where this
// statement starts. A preceding `object.shape` span must already have finished by
// then (halfway through a morph there is no shape to hand over), and a moving
// generator parameter is read at that instant.
bool IdentityShapeAt(const Chart& chart, const Clock& clock, int objectIndex,
                     const ChartShape& base, double atMs, ChartShape& out, size_t line,
                     std::wstring& error, int depth,
                     const ObjectParamSegment* skip = nullptr) {
    if (depth > 8) {
        error = AtCode(L"WM5008", line, L"identity 套得太深：前一段自己也用 identity 收的尾");
        return false;
    }
    const ObjectParamSegment* prev = nullptr;
    for (const ObjectParamSegment& p : clock.objParams) {
        if (&p == skip || p.object != objectIndex) {
            continue;
        }
        if (p.prop != ObjectParamProp::ShapeGroup && p.prop != ObjectParamProp::ShapeGen) {
            continue;
        }
        if (p.startMs <= atMs && atMs <= p.endMs) {
            prev = &p;
        }
    }
    if (prev == nullptr) {
        out = base;
        return true;
    }
    const double span = prev->endMs - prev->startMs;
    double u = (span > 0.0) ? (atMs - prev->startMs) / span : 1.0;
    u = std::clamp(u, 0.0, 1.0);
    if (prev->prop == ObjectParamProp::ShapeGroup) {
        if (u < 0.999) {
            error = AtCode(L"WM5008", line, L"identity 要的是这一句之前的形状，可前一段变形到这时还没走完；"
                                 L"把前一段的结束时间对齐到这一段的起点");
            return false;
        }
        if (prev->stateB < 0 ||
            static_cast<size_t>(prev->stateB) >= chart.shapeStates.size()) {
            error = AtCode(L"WM5008", line, L"identity 取不到前一段停下的那个形状");
            return false;
        }
        out = chart.shapeStates[static_cast<size_t>(prev->stateB)];
        return true;
    }
    // A generator parameter was moving: the shape at that instant is the base
    // shape with the parameter read there.
    ChartShape copy = base;
    const double value = prev->from + (prev->to - prev->from) * u;
    bool written = false;
    for (auto& entry : copy.genParams) {
        if (entry.first == prev->genParam) {
            entry.second = GeneratorParamText(entry.second, value);
            written = true;
            break;
        }
    }
    if (!written) {
        copy.genParams.push_back({prev->genParam, GeneratorParamText(L"", value)});
    }
    std::vector<platform::PathOp> baked;
    std::wstring why;
    if (!ShapeOutlineAt(copy, {}, baked, why)) {
        error = AtCode(L"WM5008", line, L"identity 取形状参数 “" + prev->genParam + L"” 时出错：" + why);
        return false;
    }
    copy.path = baked;
    out = copy;
    return true;
}

bool ResolveShapeState(const Chart& chart, const Clock& clock, int objectIndex,
                       const ChartShape& base, double atMs, const std::wstring& text,
                       ChartShape& out, size_t line, std::wstring& error) {
    ShapeStateSpec spec;
    std::wstring why;
    if (!ParseShapeStateSpec(text, spec, why)) {
        error = AtCode(L"WM5005", line, why);
        return false;
    }
    if (spec.identity) {
        if (!IdentityShapeAt(chart, clock, objectIndex, base, atMs, out, line, error, 0)) {
            return false;
        }
    } else if (spec.byIndex) {
        const ChartShape* other = chart.FindShape(spec.index);
        if (other == nullptr) {
            error = AtCode(L"WM5004", line, L"形状 " + std::to_wstring(spec.index) +
                                 L" 还没有用 createShape 声明（它要写在 animateParameter 前面）");
            return false;
        }
        out = *other;
    } else {
        const bool sameType = !base.generator.empty() &&
                              Lower(spec.type) == Lower(base.generator);
        std::vector<std::wstring> args;
        args.push_back(L"type: " + spec.type);
        for (const auto& kv : spec.params) {
            args.push_back(kv.first + L": " + kv.second);
        }
        if (sameType) {
            // Same generator: keep the parameters we were not told to change.
            for (const auto& kv : base.genParams) {
                bool overwritten = false;
                for (const auto& given : spec.params) {
                    if (Lower(given.first) == kv.first) {
                        overwritten = true;
                        break;
                    }
                }
                if (!overwritten) {
                    args.push_back(kv.first + L": " + kv.second);
                }
            }
        }
        ChartShape built;
        built.index = base.index;
        bool hasIndex = false;
        if (!ParseShapeArgs(args, true, built, hasIndex, why)) {
            error = AtCode(L"WM5005", line, L"形状状态 “" + text + L"” 不对：" + why);
            return false;
        }
        out = built;
    }
    if (out.path.empty()) {
        std::vector<platform::PathOp> probe;
        if (!ShapeOutlineAt(out, {}, probe, why)) {
            error = AtCode(L"WM5005", line, L"形状状态 “" + text + L"” 生成不出轮廓：" + why);
            return false;
        }
        out.path = probe;
    }
    return true;
}

// `createShape(index: N, type: …[, radius: R])` — the one shape parser, shared by a
// chart's own declaration and by a module object materialised on first mention.
// `type` may also be `polygon` (with `points:`), `path` (with `path:"…"`), or the
// name of a registered generator, whose parameters are passed through untouched.
bool ParseShapeArgs(const std::vector<std::wstring>& args, bool chartPercent,
                    ChartShape& shape, bool& hasIndex, std::wstring& why,
                    const wchar_t** code) {
    bool hasType = false;
    bool basic = false;                 // rectangle / round / rounded
    bool hasPath = false;
    bool hasPoints = false;
    std::wstring typeText;
    std::wstring pathText;
    std::wstring pointsText;
    std::vector<std::pair<std::wstring, std::wstring>> params;

    for (const std::wstring& arg : args) {
        std::wstring name, value;
        if (arg.empty()) {
            continue;
        }
        if (!SplitNamed(arg, name, value)) {
            why = L"createShape 的参数要写成 name: value";
            return false;
        }
        const std::wstring key = Lower(name);
        if (key == L"index" || key == L"number" || key == L"id" || key == L"n") {
            if (!ParseInteger(value, shape.index) || shape.index < 0 || shape.index > 65535) {
                why = L"createShape 的 index 要是 0 到 65535 的整数";
                return false;
            }
            hasIndex = true;
        } else if (key == L"type" || key == L"kind" || key == L"shape") {
            hasType = true;
            typeText = UnquoteText(value);
            Trim(typeText);
            ObjectShapeKind parsed = ObjectShapeKind::Rectangle;
            if (ParseShapeKind(typeText, parsed)) {
                shape.kind = parsed;
                basic = true;
            } else if (Lower(typeText) == L"none" || Lower(typeText) == L"empty") {
                why = L"形状不能是 none；不要形状就别写 shape";
                return false;
            }
        } else if (key == L"radius" || key == L"corner") {
            if (!ParseShapeRadius(value, chartPercent, shape.radius, shape.radiusPercent)) {
                why = L"shape.radius 不是数字，或单位不对";
                return false;
            }
            if (shape.radius < 0.0) {
                why = L"shape.radius 不能是负数";
                return false;
            }
        } else if (key == L"path" || key == L"d") {
            pathText = value;
            hasPath = true;
        } else if (key == L"points" || key == L"vertices") {
            pointsText = value;
            hasPoints = true;
        } else if (key == L"from" || key == L"to" || key == L"blend") {
            why = L"createShape 不再接受 " + key +
                  L"：变形写在 animateParameter 上，"
                  L"parameter: object.shape, value: (identity, 目标形状)";
            return false;
        } else {
            params.push_back({key, value});
        }
    }
    if (!hasType && !hasPath && !hasPoints) {
        why = L"createShape 必须指定 type（rectangle / round / rounded / polygon / path，"
              L"或 star 这类生成函数）";
        return false;
    }
    // `points` means a vertex list only for a polygon. A generator such as `star`
    // uses the same word for its spike count, so it is handed over untouched.
    // "A generator" now includes shapes a plugin provides: the kernel cannot tell
    // from the name alone whether `star` came from a built-in table or a DLL, and
    // it must not decide the meaning of `points` by which one it was.
    if (hasPoints) {
        const std::wstring n = Lower(typeText);
        const bool polygonType =
            n.empty() || n == L"polygon" || n == L"poly" || n == L"points";
        if (!polygonType && (shapegen::Has(n) || plugins::ShapeProvided(n))) {
            params.push_back({L"points", pointsText});
            hasPoints = false;
        }
    }
    // `type: morph` is gone: a shape is one shape, and the blend between two of
    // them belongs to the object's animation (parameter: object.shape).
    const std::wstring typeKey = Lower(typeText);
    if (typeKey == L"morph" || typeKey == L"blend" || typeKey == L"mix") {
        why = L"createShape 不再有 type: morph —— 变形交给 animateParameter："
              L"parameter: object.shape, value: (identity, 目标形状)";
        return false;
    }

    if (basic) {
        if (hasPath || hasPoints) {
            why = L"type: " + typeText + L" 不需要 path 或 points，改成 type: polygon 或 type: path";
            return false;
        }
        if (!params.empty()) {
            why = L"createShape 不支持参数 “" + params.front().first + L"”";
            if (code != nullptr) {
                *code = L"WM1005";
            }
            return false;
        }
        return true;
    }
    return BuildShapeOutline(typeText, pathText, hasPath, pointsText, hasPoints, params,
                             shape.kind, shape, why);
}

// A shape reference is the chart's own number or a module object. The first
// mention of `core::pill` allocates a number, parses the module's createShape
// arguments with that number injected, and remembers the slot.
bool ResolveShapeRef(Chart& chart, const std::wstring& text, bool chartPercent, size_t line,
                     ObjectShapeKind& kind, double& radius, bool& radiusPercent,
                     int& shapeIndex, std::wstring& error) {
    std::wstring value = text;
    Trim(value);

    double number = 0.0;
    if (ParseNumber(value, number)) {
        if (number < 0.0 || number > 65535.0 ||
            number != static_cast<double>(static_cast<int>(number))) {
            error = AtCode(L"WM3004", line, L"形状编号要是 0 到 65535 的整数");
            return false;
        }
        const ChartShape* shape = chart.FindShape(static_cast<int>(number));
        if (shape == nullptr) {
            error = AtCode(L"WM5004", line, L"shape " + std::to_wstring(static_cast<int>(number)) +
                                 L" 还没有用 createShape 声明");
            return false;
        }
        kind = shape->kind;
        radius = shape->radius;
        radiusPercent = shape->radiusPercent;
        shapeIndex = shape->index;
        return true;
    }

    const preproc::ObjectDef* def = nullptr;
    if (g_modules != nullptr) {
        for (const preproc::ObjectDef& candidate : g_modules->objects) {
            if (candidate.fullName == value) {
                def = &candidate;
                break;
            }
        }
    }
    if (def == nullptr) {
        error = AtCode(L"WM5004", line, L"shape 要么写形状编号，要么写模块里的形状对象（模块::名字）；"
                             L"找不到 “" + value + L"”");
        return false;
    }

    const auto known = chart.moduleShapes.find(def->fullName);
    if (known != chart.moduleShapes.end()) {
        const ChartShape* shape = chart.FindShape(known->second);
        if (shape == nullptr) {
            error = AtCode(L"WM9004", line, L"模块对象 “" + def->fullName + L"” 的形状槽位丢了");
            return false;
        }
        kind = shape->kind;
        radius = shape->radius;
        radiusPercent = shape->radiusPercent;
        shapeIndex = shape->index;
        return true;
    }

    const std::wstring gen = Lower(def->generator);
    if (gen != L"createshape" && gen != L"create_shape" && gen != L"shape") {
        error = AtCode(L"WM9004", line, L"“" + def->fullName + L"” 是 " + def->generator +
                             L" 生成的对象，不能当形状用");
        return false;
    }

    int next = 0;
    for (const ChartShape& existing : chart.shapes) {
        if (existing.index >= next) {
            next = existing.index + 1;
        }
    }

    ChartShape shape;
    shape.line = def->line;
    bool hasIndex = false;
    const std::wstring args = def->args.empty() ? (L"index: " + std::to_wstring(next))
                                                : (def->args + L", index: " + std::to_wstring(next));
    std::wstring why;
    if (!ParseShapeArgs(SplitArgs(args), chartPercent, shape, hasIndex, why)) {
        error = AtCode(L"WM9004", line, L"模块对象 “" + def->fullName + L"” 有问题：" + why);
        return false;
    }
    shape.index = next;
    kind = shape.kind;
    radius = shape.radius;
    radiusPercent = shape.radiusPercent;
    shapeIndex = next;
    chart.shapes.push_back(shape);
    chart.moduleShapes[def->fullName] = next;
    return true;
}

// ---------------------------------------------------------------------------
// Filling a transform pair
//
// A pair is a set of tracks, and a track is "one thing whose position is written
// twice". Statements arrive one at a time, so each one either starts a track (the
// block it was written in had none for that target yet) or completes one (the
// other block's statement for the same target is already there). Which side a
// statement is on comes from the block it sits in, never from its position in the
// file -- that is what makes the two blocks independent of each other's order.
// ---------------------------------------------------------------------------

BlendTrack* FindTrack(TransformSegment& tr, BlendKind kind, int index, ObjectParamProp prop) {
    for (BlendTrack& t : tr.tracks) {
        if (t.kind == kind && t.index == index && t.prop == prop) {
            return &t;
        }
    }
    return nullptr;
}

// The name a track's target goes by in a diagnostic.
std::wstring TrackName(const BlendTrack& track) {
    switch (track.kind) {
    case BlendKind::WindowPosition:
        return L"窗口 " + std::to_wstring(track.index) + L" 的位置";
    case BlendKind::WindowAxis:
        return L"窗口 " + std::to_wstring(track.index) + L" 的 " +
               (track.prop == ObjectParamProp::X ? L"x" : L"y");
    default:
        return L"对象 " + std::to_wstring(track.index) + L" 的 " +
               (track.prop == ObjectParamProp::X ? L"x" : L"y");
    }
}

// A side that already has a statement for this target means the block drives the
// same position twice: there is no curve to pick, so it is an error rather than a
// silent "last one wins".
bool AttachSide(TransformSegment& tr, BlendTrack& track, int slot, size_t line,
                std::wstring& error) {
    BlendSide& side = (slot == 0) ? track.a : track.b;
    if (side.filled) {
        error = AtCode(L"WM6005", line,
                       L"transform 的同一个块里把" + TrackName(track) +
                           L"写了两遍：一条位置只能有一条轨迹");
        return false;
    }
    side.filled = true;
    static_cast<void>(tr);
    return true;
}

bool AttachWindowTrack(TransformSegment& tr, int slot, int window, const CoordSystem& coord,
                       const MoveSegment& seg, size_t line, std::wstring& error) {
    BlendTrack* track = FindTrack(tr, BlendKind::WindowPosition, window, ObjectParamProp::X);
    if (track == nullptr) {
        BlendTrack fresh{};
        fresh.kind = BlendKind::WindowPosition;
        fresh.index = window;
        tr.tracks.push_back(std::move(fresh));
        track = &tr.tracks.back();
    }
    if (!AttachSide(tr, *track, slot, line, error)) {
        return false;
    }
    if (slot == 0) {
        track->coordA = coord;
    } else {
        track->coordB = coord;
    }
    MoveSegment& dst = (slot == 0) ? track->a.move : track->b.move;
    dst = seg;
    return true;
}

// A window's x or y on its own, written with animateParameter. It is a position
// like any other -- one axis of one window -- so a pair may drive it: the two ends
// are read in the system each side names, then met in screen pixels. Size is not a
// position and has no two ends to blend, so it stays out.
bool AttachWindowAxisTrack(TransformSegment& tr, int slot, const WindowParamSegment& seg,
                           const CoordSystem& coord, size_t line, std::wstring& error) {
    if (seg.prop != WindowParamProp::X && seg.prop != WindowParamProp::Y) {
        error = AtCode(L"WM6005", line,
                       L"transform 块里只放位置动画：窗口的 x / y 可以，宽高不行（尺寸在块外写）");
        return false;
    }
    const ObjectParamProp axis = (seg.prop == WindowParamProp::X) ? ObjectParamProp::X
                                                                  : ObjectParamProp::Y;
    BlendTrack* track = FindTrack(tr, BlendKind::WindowAxis, seg.window, axis);
    if (track == nullptr) {
        BlendTrack fresh{};
        fresh.kind = BlendKind::WindowAxis;
        fresh.index = seg.window;
        fresh.prop = axis;
        tr.tracks.push_back(std::move(fresh));
        track = &tr.tracks.back();
    }
    if (!AttachSide(tr, *track, slot, line, error)) {
        return false;
    }
    if (slot == 0) {
        track->coordA = coord;
    } else {
        track->coordB = coord;
    }
    WindowParamSegment& dst = (slot == 0) ? track->a.win : track->b.win;
    dst = seg;
    return true;
}

bool AttachObjectTrack(TransformSegment& tr, int slot, const ObjectParamSegment& seg, size_t line,
                       std::wstring& error) {
    if (seg.prop != ObjectParamProp::X && seg.prop != ObjectParamProp::Y) {
        error = AtCode(L"WM6005", line,
                       L"transform 块里只放位置动画：对象的 x / y 可以，其它参数不行");
        return false;
    }
    // A side is read in one system, exactly like a window path: the pair is the
    // crossing of two systems, so an object side may name its own (or inherit the
    // block's). `x` and `y` of one side cannot live in two different systems --
    // there would be no single place to read the number from.
    if (seg.hasTransform &&
        (seg.fromCoord.kind != seg.toCoord.kind || seg.fromCoord.index != seg.toCoord.index)) {
        error = AtCode(L"WM6005", line,
                       L"transform 块里的语句要固定在一个坐标系里，写成 <transform:((S), (S))>");
        return false;
    }
    BlendTrack* track = FindTrack(tr, BlendKind::ObjectParam, seg.object, seg.prop);
    if (track == nullptr) {
        BlendTrack fresh{};
        fresh.kind = BlendKind::ObjectParam;
        fresh.index = seg.object;
        fresh.prop = seg.prop;
        tr.tracks.push_back(std::move(fresh));
        track = &tr.tracks.back();
    }
    if (!AttachSide(tr, *track, slot, line, error)) {
        return false;
    }
    if (slot == 0) {
        track->coordA = seg.fromCoord;
        track->sysA = seg.hasTransform;
    } else {
        track->coordB = seg.fromCoord;
        track->sysB = seg.hasTransform;
    }
    ObjectParamSegment& dst = (slot == 0) ? track->a.param : track->b.param;
    dst = seg;
    return true;
}

bool ParseChartText(const std::wstring& text, Chart& chart, std::wstring& error) {
    chart = Chart{};
    error.clear();
    // Suggestions and warnings belong to one parse: a chart loaded twice must not
    // report the same advice twice.
    diag::ClearPending();

    // `#plugin` belongs to the preprocessor, but the parser is the one that owns
    // the Chart, so the manifest travels through the same channel as the module
    // table. A chart parsed straight from a string (the self test) simply has none.
    if (g_modules != nullptr) {
        chart.plugins = g_modules->plugins;
    }
    // Only the declared plugins are turned on, and a name nobody provides is an
    // error here rather than a mystery later when a shape fails to resolve.
    if (!plugins::Activate(chart.plugins, error)) {
        return false;
    }

    if (text.empty()) {
        error = AtFile(L"WM1001", L"谱面是空的");
        return false;
    }

    // Pass 1: split into lines, drop comments and blanks. The scanner is shared
    // across lines so a /* ... */ block may span them.
    std::vector<RawLine> lines;
    CommentScanner comments;
    size_t lineNo = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find(L'\n', pos);
        std::wstring raw = text.substr(pos, (nl == std::wstring::npos)
                                                 ? std::wstring::npos
                                                 : nl - pos);
        pos = (nl == std::wstring::npos) ? text.size() + 1 : nl + 1;
        ++lineNo;

        if (!raw.empty() && raw.back() == L'\r') {
            raw.pop_back();
        }
        comments.Strip(raw);
        Trim(raw);
        if (raw.empty()) {
            continue;
        }
        lines.push_back(RawLine{ lineNo, raw });
    }

    // Pass 2: header directives first, so time units and coordinates are known
    // before any call is converted.
    struct Header {
        bool         seen = false;
        size_t       line = 0;
        std::wstring value;
    };
    Header hTarget, hOffset, hUnits, hCoords, hBpm, hLoop, hDuration;

    enum class ItemKind { Statement, Marker, OpenGroup, TransformMid, CloseGroup };
    struct Item {
        ItemKind         kind = ItemKind::Statement;
        size_t           line = 0;
        int              clock = 0;
        bool             hasClock = false;   // false = inherit from the enclosing block
        std::vector<int> windows;            // explicit <window=(…)> only, empty = inherit
        GroupTag         tag;                // =[group:N] written on this item
        std::wstring     text;
        int              reference = 0;      // <reference=N>, valid only with hasReference
        bool             hasReference = false;
        bool             hasTransform = false;   // <transform:(A,B)>
        CoordSystem      fromCoord{};
        CoordSystem      toCoord{};
        bool             hasOverlay = false;
        double           overlay = 0.25;
        bool             hasOffset = false;
        double           offset = 0.5;
        CompileMode      compile = CompileMode::Auto;   // <compile=…>
        bool             hasCompile = false;
        std::wstring     compileName;                // …a plugin method's name, when it named one
        bool             hasGroup = false;
        int              group = 0;
    };

    std::vector<Item> items;
    for (const RawLine& line : lines) {
        std::wstring t = line.text;
        GroupTag tag;
        const bool hasTag = TakeGroupSuffix(t, tag, line.number, error);
        if (hasTag && !error.empty()) {
            return false;
        }
        // The preprocessor consumes every directive, so a `#` reaching this point
        // means the text was handed to the parser unprocessed (or the directive is
        // unknown). Either way it is a mistake, not a comment.
        if (!t.empty() && t.front() == L'#') {
            error = AtCode(L"WM9003", line.number, L"未知的 # 指令；# 只用于前面的声明（#module / #include / "
                                        L"#define / #plugin / #using），注释请用 // 或 /* */");
            return false;
        }

        auto MakeItem = [](ItemKind kind, size_t line, ClockMark mark, GroupTag tg,
                           std::wstring text) {
            Item it{};
            it.kind = kind;
            it.line = line;
            it.clock = mark.clock;
            it.hasClock = mark.hasClock;
            it.windows = mark.windows;
            it.tag = tg;
            it.text = std::move(text);
            it.reference = mark.hasReference ? mark.reference : 0;
            it.hasReference = mark.hasReference;
            it.hasTransform = mark.hasTransform;
            it.fromCoord = mark.fromCoord;
            it.toCoord = mark.toCoord;
            it.hasOverlay = mark.hasOverlay;
            it.overlay = mark.overlay;
            it.hasOffset = mark.hasOffset;
            it.offset = mark.offset;
            it.compile = mark.compile;
            it.hasCompile = mark.hasCompile;
            it.compileName = mark.compileName;
            it.hasGroup = tg.number != 0;   // =[group:N] in the brackets, never in <…>
            it.group = tg.number;
            return it;
        };

        if (t == L"}~>{") {
            // The pair's group is written on the opening line, once; a tag here
            // would silently do nothing, which is worse than saying so.
            if (hasTag) {
                error = AtCode(L"WM6005", line.number, L"组标记写在变换块开头那一行，不写在“}~>{”上");
                return false;
            }
            items.push_back(MakeItem(ItemKind::TransformMid, line.number, ClockMark{},
                                     GroupTag{}, L""));
            continue;
        }
        // A brace is not a statement, so it cannot carry a step: "operation applies
        // to the one statement it is written on" would otherwise be quietly false
        // for everything inside the block.
        const auto refuseStepOnBlock = [&](const wchar_t* where) {
            if (hasTag && tag.operation != 0) {
                error = AtCode(L"WM6005", line.number,
                               std::wstring(L"operation 只作用在单条语句上，不写在") + where);
                return true;
            }
            return false;
        };
        if (IsCloseBrace(t)) {
            if (refuseStepOnBlock(L"“}”上")) {
                return false;
            }
            items.push_back(MakeItem(ItemKind::CloseGroup, line.number, ClockMark{},
                                     hasTag ? tag : GroupTag{}, L""));
            continue;
        }
        if (t.empty()) {
            error = AtCode(L"WM1011", line.number, L"只有一个组标记，前面没有语句");
            return false;
        }
        // A bare "{" opens a plain block, and "{ statement }" on one line is a
        // whole block; transform(…) pairs are written either way.
        if (t == L"{") {
            if (refuseStepOnBlock(L"开块那一行")) {
                return false;
            }
            items.push_back(MakeItem(ItemKind::OpenGroup, line.number, ClockMark{},
                                     hasTag ? tag : GroupTag{}, L""));
            continue;
        }
        if (t.size() > 2 && t.front() == L'{' && t.back() == L'}') {
            if (refuseStepOnBlock(L"开块那一行")) {
                return false;
            }
            std::wstring inner = t.substr(1, t.size() - 2);
            Trim(inner);
            // The group rides on the closing item: that is where a block's tag is
            // distributed to the members that did not name one themselves.
            items.push_back(MakeItem(ItemKind::OpenGroup, line.number, ClockMark{},
                                     GroupTag{}, L""));
            items.push_back(MakeItem(ItemKind::Statement, line.number, ClockMark{}, GroupTag{},
                                     inner));
            items.push_back(MakeItem(ItemKind::CloseGroup, line.number, ClockMark{},
                                     hasTag ? tag : GroupTag{}, L""));
            continue;
        }
        if (t.front() == L'<') {
            size_t gt = t.find(L'>');
            if (gt == std::wstring::npos) {
                error = AtCode(L"WM1008", line.number, L"“<”没有对应的“>”");
                return false;
            }
            ClockMark mark;
            if (!ParseMark(t.substr(1, gt - 1), mark, line.number, error)) {
                return false;
            }
            std::wstring rest = t.substr(gt + 1);
            Trim(rest);
            if (rest.empty()) {
                items.push_back(MakeItem(ItemKind::Marker, line.number, mark, GroupTag{}, L""));
            } else if (rest == L"{") {
                // "=[group:N]" belongs to the line and therefore to the block it
                // opens: every statement inside joins that group. A step cannot
                // ride along, because a step belongs to one statement.
                if (refuseStepOnBlock(L"开块那一行")) {
                    return false;
                }
                items.push_back(MakeItem(ItemKind::OpenGroup, line.number, mark,
                                         hasTag ? tag : GroupTag{}, L""));
            } else if (IsCloseBrace(rest)) {
                error = AtCode(L"WM1010", line.number, L"<clock=N> 后面不要直接写“}”");
                return false;
            } else {
                items.push_back(MakeItem(ItemKind::Marker, line.number, mark, GroupTag{}, L""));
                items.push_back(MakeItem(ItemKind::Statement, line.number, ClockMark{},
                                         hasTag ? tag : GroupTag{}, rest));
            }
            continue;
        }
        items.push_back(MakeItem(ItemKind::Statement, line.number, ClockMark{},
                                 hasTag ? tag : GroupTag{}, t));
    }

    // A verb the kernel does not know may be a plugin's. Ask here, once, and put
    // the plugin's own statements in its place: everything below this line sees
    // ordinary statements, which is why a plugin can add syntax without any
    // other part of the front end learning about plugins.
    //
    // The plugin is handed the argument list exactly as it was written (one
    // param with an empty key). Splitting it is the plugin's business -- it owns
    // this verb, including what its arguments mean.
    {
        std::size_t expanded = 0;
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].kind != ItemKind::Statement) {
                continue;
            }
            const std::size_t open = items[i].text.find(L'(');
            std::wstring verb = open == std::wstring::npos ? items[i].text
                                                           : items[i].text.substr(0, open);
            Trim(verb);
            const std::wstring lower = Lower(verb);
            if (lower.empty() || !plugins::StatementProvided(lower)) {
                continue;
            }
            if (ParenDepth(items[i].text) != 0) {
                error = AtCode(L"WM1013", items[i].line, L"插件语句 “" + verb +
                                                  L"” 的括号要在一行里写完");
                return false;
            }
            if (open == std::wstring::npos || items[i].text.back() != L')') {
                error = AtCode(L"WM1006", items[i].line, L"插件语句 “" + verb + L"” 要写成 “" + verb +
                                                  L"(...)”，后面不要再跟 <…>");
                return false;
            }
            const std::wstring args =
                items[i].text.substr(open + 1, items[i].text.size() - open - 2);

            std::vector<std::pair<std::wstring, std::wstring>> params;
            params.emplace_back(std::wstring(), args);

            std::wstring grownText;
            std::wstring why;
            if (!plugins::ExpandStatement(lower, params, grownText, why)) {
                error = AtCode(L"WM1013", items[i].line, why);
                return false;
            }

            // One statement per line; blank lines and // comments are dropped.
            std::vector<Item> grown;
            std::size_t at = 0;
            while (at <= grownText.size()) {
                std::size_t end = grownText.find(L'\n', at);
                if (end == std::wstring::npos) {
                    end = grownText.size();
                }
                std::wstring piece = grownText.substr(at, end - at);
                at = end + 1;
                const std::size_t comment = piece.find(L"//");
                if (comment != std::wstring::npos) {
                    piece.erase(comment);
                }
                Trim(piece);
                if (piece.empty()) {
                    continue;
                }
                Item made = items[i];
                made.kind = ItemKind::Statement;
                made.text = piece;
                grown.push_back(std::move(made));
            }
            if (grown.empty()) {
                error = AtCode(L"WM1013", items[i].line, L"插件语句 “" + verb + L"” 只展开了空行");
                return false;
            }
            if (++expanded > 4096) {
                error = AtCode(L"WM1013", items[i].line,
                               L"插件语句 “" + verb + L"” 展开了太多次，可能是插件自己套自己");
                return false;
            }
            items.erase(items.begin() + static_cast<std::ptrdiff_t>(i));
            items.insert(items.begin() + static_cast<std::ptrdiff_t>(i), grown.begin(),
                         grown.end());
            --i;   // the first expansion is looked at again, in case it is a plugin's too
        }
    }

    // One animateParameter, several channels at once:
    //
    //   animateParameter(0, 900, object: obj(1),
    //                    parameter: (x, y, width),
    //                    value: ((0.1, 0.2, 0.3), (0.5, 0.6, 0.7)))
    //
    // A tuple of parameters with a tuple of start values and a tuple of end
    // values. It is spelled out here, before dispatch, as one ordinary statement
    // per channel: each keeps the times, target, scope and units of the original,
    // so a per-channel unit (`10px, 20%`) travels untouched. The dispatcher below
    // therefore never learns that a tuple was ever written.
    {
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (items[i].kind != ItemKind::Statement) {
                continue;
            }
            const std::size_t open = items[i].text.find(L'(');
            if (open == std::wstring::npos) {
                continue;
            }
            std::wstring verb = items[i].text.substr(0, open);
            Trim(verb);
            const std::wstring lower = Lower(verb);
            if (lower != L"animateparameter" && lower != L"animateparam" &&
                lower != L"animate_parameter") {
                continue;
            }

            // A call may continue over several lines; the dispatcher would join it
            // there, so this pass has to join it the same way to see the whole
            // argument list. Items are only rewritten when a tuple is actually
            // found, so an ordinary multi-line call is left for the dispatcher.
            std::wstring full = items[i].text;
            std::size_t consumed = 1;
            while (ParenDepth(full) > 0 && i + consumed < items.size() &&
                   items[i + consumed].kind == ItemKind::Statement) {
                full += L' ';
                full += items[i + consumed].text;
                ++consumed;
            }
            if (ParenDepth(full) != 0 || full.back() != L')') {
                continue;   // unclosed: the dispatcher reports it with the right line
            }

            const std::wstring args = full.substr(open + 1, full.size() - open - 2);
            std::vector<std::wstring> pieces = SplitArgs(args);

            // Find the two arguments this pass cares about, and whether the
            // parameter list is a tuple at all.
            std::size_t paramAt = pieces.size();
            std::size_t valueAt = pieces.size();
            std::wstring paramValue;
            std::wstring valueValue;
            for (std::size_t p = 0; p < pieces.size(); ++p) {
                std::wstring key;
                std::wstring val;
                if (!SplitNamed(pieces[p], key, val)) {
                    continue;
                }
                const std::wstring k = Lower(key);
                if (k == L"parameter" || k == L"param" || k == L"prop") {
                    paramAt = p;
                    paramValue = val;
                } else if (k == L"value") {
                    valueAt = p;
                    valueValue = val;
                }
            }
            if (paramAt == pieces.size() || paramValue.size() < 2 ||
                paramValue.front() != L'(' || paramValue.back() != L')') {
                continue;   // the single-channel form, handled by the dispatcher
            }

            std::vector<std::wstring> channels =
                SplitArgs(paramValue.substr(1, paramValue.size() - 2));
            if (channels.empty()) {
                error = AtCode(L"WM7010", items[i].line, L"animateParameter 的 parameter 多元组是空的");
                return false;
            }
            if (valueAt == pieces.size()) {
                error = AtCode(L"WM7010", items[i].line,
                               L"animateParameter 的 parameter 写了多元组，就要用 value: "
                               L"((初值…), (末值…)) 给同样多的值");
                return false;
            }
            if (valueValue.size() < 4 || valueValue.front() != L'(' ||
                valueValue.back() != L')') {
                error = AtCode(L"WM7010", items[i].line,
                               L"animateParameter 的多参数 value 要写成 ((初值…), (末值…))");
                return false;
            }
            const std::vector<std::wstring> ends =
                SplitArgs(valueValue.substr(1, valueValue.size() - 2));
            if (ends.size() != 2) {
                error = AtCode(L"WM7010", items[i].line,
                               L"animateParameter 的多参数 value 要写成 ((初值…), (末值…))，"
                               L"现在有 " + std::to_wstring(ends.size()) + L" 组");
                return false;
            }
            std::vector<std::wstring> startValues;
            std::vector<std::wstring> endValues;
            for (std::size_t e = 0; e < 2; ++e) {
                const std::wstring& side = ends[e];
                if (side.size() < 2 || side.front() != L'(' || side.back() != L')') {
                    error = AtCode(L"WM7010", items[i].line,
                                   L"animateParameter 的多参数 value 要写成 ((初值…), (末值…))");
                    return false;
                }
                std::vector<std::wstring>& into = (e == 0) ? startValues : endValues;
                for (const std::wstring& piece : SplitArgs(side.substr(1, side.size() - 2))) {
                    into.push_back(piece);
                }
            }
            if (startValues.size() != channels.size() ||
                endValues.size() != channels.size()) {
                error = AtCode(L"WM7010", items[i].line,
                               L"animateParameter 的多元组有 " + std::to_wstring(channels.size()) +
                                   L" 个参数，值却有 " + std::to_wstring(startValues.size()) +
                                   L" 个初值和 " + std::to_wstring(endValues.size()) + L" 个末值");
                return false;
            }

            std::vector<Item> grown;
            for (std::size_t c = 0; c < channels.size(); ++c) {
                std::wstring channel = channels[c];
                Trim(channel);
                std::wstring probe = Lower(channel);
                if (probe == L"shape" || probe == L"object.shape" ||
                    probe == L"window.shape") {
                    // A whole-outline blend reads two outlines, not two numbers, so
                    // it cannot share a value tuple with numeric channels. Naming
                    // it here beats silently treating it as a number.
                    error = AtCode(L"WM7008", items[i].line,
                                   L"animateParameter 的多元组里不能放 object.shape：它要两端形状，"
                                   L"不是两个数字，请单独写一条");
                    return false;
                }
                std::vector<std::wstring> rebuilt;
                for (std::size_t p = 0; p < pieces.size(); ++p) {
                    if (p == paramAt) {
                        std::wstring key;
                        std::wstring unused;
                        SplitNamed(pieces[p], key, unused);
                        rebuilt.push_back(key + L": " + channel);
                    } else if (p == valueAt) {
                        rebuilt.push_back(L"value: (" + startValues[c] + L", " +
                                          endValues[c] + L")");
                    } else {
                        rebuilt.push_back(pieces[p]);
                    }
                }
                std::wstring joined;
                for (std::size_t p = 0; p < rebuilt.size(); ++p) {
                    if (p != 0) {
                        joined += L", ";
                    }
                    joined += rebuilt[p];
                }
                Item made = items[i];
                made.kind = ItemKind::Statement;
                made.text = verb + L"(" + joined + L")";
                grown.push_back(std::move(made));
            }
            items.erase(items.begin() + static_cast<std::ptrdiff_t>(i),
                        items.begin() + static_cast<std::ptrdiff_t>(i + consumed));
            items.insert(items.begin() + static_cast<std::ptrdiff_t>(i), grown.begin(),
                         grown.end());
            --i;   // a channel statement could itself be a tuple, in theory
        }
    }

    std::vector<Call> calls;

    // Resolved scope of an open block; nested blocks inherit it as their default.
    struct OpenBlock {
        int              clock = 0;
        std::vector<int> windows;
        size_t           firstCall = 0;
        int              reference = -1;   // -1 = absolute coordinates
        bool             hasTransform = false;
        CoordSystem      fromCoord{};
        CoordSystem      toCoord{};
        int              transform = -1;   // transform block this brace belongs to
        int              transformSlot = 0;
        size_t           line = 0;
        bool             hasOverlay = false;
        double           overlay = 0.25;
        bool             hasOffset = false;
        double           offset = 0.5;
        CompileMode      compile = CompileMode::Auto;   // <compile=…>
        bool             hasCompile = false;
        std::wstring     compileName;                // …a plugin method's name, when it named one
        bool             hasGroup = false;
        int              group = 0;
        // Which scope this block is, for the one question only a scope can answer:
        // when a handler event written inside it happens. Serial 1 upward, because
        // 0 stands for "the top level" in Call::block.
        int              serial = 0;
    };
    std::vector<OpenBlock> blocks;
    // The line range of each block, indexed by serial - 1. A handler event's
    // moment is the earliest moment among the blocks it sits in, and that is
    // resolved after every other statement has been timed.
    std::vector<std::pair<size_t, size_t>> blockLines;
    int              nextBlockSerial = 1;
    std::vector<TransformSegment> pairs;   // transform(…) { … } { … } blocks
    int              pairIndex = -1;       // header parsed, waiting for its two braces
    int              pairBlocks = 0;
    int              pendingClock = 0;         // clock of the next single statement
    bool             pendingHasClock = false;
    std::vector<int> pendingWindows;           // explicit windows of the next statement
    int              pendingReference = -1;    // <reference=N> of the next statement
    bool             pendingHasReference = false;
    bool             pendingHasTransform = false;
    CoordSystem      pendingFrom{};
    CoordSystem      pendingTo{};
    CompileMode      pendingCompile = CompileMode::Auto;   // <compile=…> of the next statement
    bool             pendingHasCompile = false;
    std::wstring     pendingCompileName;

    for (size_t i = 0; i < items.size(); ++i) {
        Item& item = items[i];
        if (item.kind == ItemKind::Marker) {
            pendingClock = item.clock;
            pendingHasClock = item.hasClock;
            pendingWindows = item.windows;
            pendingReference = item.hasReference ? item.reference : -1;
            pendingHasReference = item.hasReference;
            pendingHasTransform = item.hasTransform;
            pendingFrom = item.fromCoord;
            pendingTo = item.toCoord;
            pendingCompile = item.compile;
            pendingHasCompile = item.hasCompile;
            pendingCompileName = item.compileName;
            continue;
        }
        if (item.kind == ItemKind::OpenGroup) {
            if (pairIndex >= 0 && pairBlocks >= 2) {
                error = AtCode(L"WM6005", item.line, L"transform 后面只能跟两个“{}”块");
                return false;
            }
            if (pairIndex >= 0 && !blocks.empty() && blocks.back().transform >= 0) {
                error = AtCode(L"WM6005", item.line, L"transform 的“{}”里只能放一条语句，不能再开块");
                return false;
            }
            // The mark may sit on the "{" line itself or on the line before it;
            // whatever is not written is inherited from the enclosing block.
            const int blockClock =
                item.hasClock ? item.clock
                              : (pendingHasClock ? pendingClock
                                                 : (blocks.empty() ? 0 : blocks.back().clock));
            std::vector<int> blockWindows =
                !item.windows.empty() ? item.windows : pendingWindows;
            if (blockWindows.empty()) {
                blockWindows = blocks.empty() ? std::vector<int>{} : blocks.back().windows;
            }
            const int blockReference =
                item.hasReference ? item.reference
                                  : (pendingHasReference
                                         ? pendingReference
                                         : (blocks.empty() ? -1 : blocks.back().reference));
            const bool blockHasTransform =
                item.hasTransform ? true
                                  : (pendingHasTransform ? true
                                                         : (blocks.empty() ? false
                                                                          : blocks.back()
                                                                                .hasTransform));
            const CoordSystem blockFrom =
                item.hasTransform ? item.fromCoord
                                  : (pendingHasTransform ? pendingFrom
                                                         : (blocks.empty() ? CoordSystem{}
                                                                          : blocks.back().fromCoord));
            const CoordSystem blockTo =
                item.hasTransform ? item.toCoord
                                  : (pendingHasTransform ? pendingTo
                                                         : (blocks.empty() ? CoordSystem{}
                                                                          : blocks.back().toCoord));
            // <compile=…> inherits exactly like the rest: written on the brace
            // line, or on the line above it, or from the enclosing block.
            CompileMode blockCompile = CompileMode::Auto;
            bool blockHasCompile = false;
            std::wstring blockCompileName;
            if (item.hasCompile) {
                blockCompile = item.compile;
                blockCompileName = item.compileName;
                blockHasCompile = true;
            } else if (pendingHasCompile) {
                blockCompile = pendingCompile;
                blockCompileName = pendingCompileName;
                blockHasCompile = true;
            } else if (!blocks.empty() && blocks.back().hasCompile) {
                blockCompile = blocks.back().compile;
                blockCompileName = blocks.back().compileName;
                blockHasCompile = true;
            }
            pendingHasClock = false;
            pendingWindows.clear();
            pendingHasReference = false;
            pendingHasTransform = false;
            OpenBlock nb{ blockClock, blockWindows, calls.size(), blockReference,
                          blockHasTransform, blockFrom, blockTo };
            nb.line = item.line;
            nb.hasOverlay = item.hasOverlay;
            nb.overlay = item.overlay;
            nb.hasOffset = item.hasOffset;
            nb.offset = item.offset;
            nb.compile = blockCompile;
            nb.hasCompile = blockHasCompile;
            nb.compileName = blockCompileName;
            nb.hasGroup = item.hasGroup;
            nb.group = item.group;
            nb.serial = nextBlockSerial++;
            blockLines.emplace_back(item.line, item.line);
            if (pairIndex >= 0 && blocks.empty()) {
                nb.transform = pairIndex;
                nb.transformSlot = pairBlocks;

                ++pairBlocks;
            }
            blocks.push_back(nb);
            continue;
        }
        if (item.kind == ItemKind::TransformMid) {
            if (blocks.empty()) {
                error = AtCode(L"WM6005", item.line, L"“}~>{”前面没有打开的 transform 块");
                return false;
            }
            OpenBlock closed = blocks.back();
            if (!closed.hasTransform || closed.transform >= 0) {
                error = AtCode(L"WM6005", item.line,
                               L"“}~>{”只能接在以 <… transform=(A,B) …>{ 开头的块后面");
                return false;
            }
            for (size_t k = closed.firstCall; k < calls.size(); ++k) {
                if (calls[k].group != 0) {
                    error = AtCode(L"WM6005", calls[k].line,
                                   L"transform 块里的语句不要再写组标记，组号写在块开头那一行的 =[group:N] 里");
                    return false;
                }
            }

            // The left block is complete here, so the pair is created now: its
            // tracks get filled as the right block's statements arrive, and the
            // second half of the block stack points back at it.
            TransformSegment tr{};
            tr.line = closed.line;
            tr.clock = closed.clock;
            tr.overlay = closed.hasOverlay ? closed.overlay : 0.25;
            tr.offset = closed.hasOffset ? closed.offset : 0.5;
            tr.group = closed.hasGroup ? closed.group : 0;
            const int index = static_cast<int>(pairs.size());
            pairs.push_back(std::move(tr));

            // Statements are only dispatched after the whole file has been read,
            // so the left block's statements can still be told which pair they
            // belong to. The pair owns their coordinate system: what they wrote
            // is read in A's system, no matter which one they spelled out.
            for (size_t k = closed.firstCall; k < calls.size(); ++k) {
                calls[k].transform = index;
                calls[k].transformSlot = 0;
                calls[k].hasTransform = true;
                calls[k].fromCoord = closed.fromCoord;
                calls[k].toCoord = closed.fromCoord;
            }

            blockLines[static_cast<size_t>(closed.serial - 1)].second = item.line;
            blocks.pop_back();
            OpenBlock second{};
            second.serial = nextBlockSerial++;
            blockLines.emplace_back(item.line, item.line);
            second.clock = closed.clock;
            second.windows = closed.windows;
            second.firstCall = calls.size();
            second.reference = closed.reference;
            second.hasTransform = true;
            second.fromCoord = closed.toCoord;
            second.toCoord = closed.toCoord;
            second.transform = index;
            second.transformSlot = 1;
            second.line = item.line;
            // Both halves of a pair are one animation, so the compile choice made
            // on the left block carries to the right one.
            second.compile = closed.compile;
            second.hasCompile = closed.hasCompile;
            second.compileName = closed.compileName;
            pairIndex = index;
            pairBlocks = 2;   // A is closed; the block being opened is B
            blocks.push_back(second);
            continue;
        }
        if (item.kind == ItemKind::CloseGroup) {
            if (blocks.empty()) {
                error = AtCode(L"WM1009", item.line, L"多了一个“}”，前面没有开块的语句");
                return false;
            }
            if (blocks.back().transform >= 0 && pairBlocks >= 2) {
                pairIndex = -1;   // the right block is closed too: the pair is done
            }
            blockLines[static_cast<size_t>(blocks.back().serial - 1)].second = item.line;
            if (item.tag.number != 0) {
                // Tag the whole block: every statement inside joins that group
                // unless it was tagged on its own line. The operation is *not*
                // inherited -- a step is a thing a statement belongs to, and a
                // block-level tag says nothing about the order inside it.
                for (size_t k = blocks.back().firstCall; k < calls.size(); ++k) {
                    if (calls[k].tag.number == 0) {
                        const int keepOperation = calls[k].tag.operation;
                        calls[k].tag = item.tag;
                        calls[k].tag.operation = keepOperation;
                        calls[k].group = item.tag.number;
                    }
                }
            }
            blocks.pop_back();
            continue;
        }

        int clockNumber =
            pendingHasClock ? pendingClock : (blocks.empty() ? 0 : blocks.back().clock);
        std::vector<int> callWindows = pendingWindows;
        if (callWindows.empty()) {
            callWindows = blocks.empty() ? std::vector<int>{} : blocks.back().windows;
        }
        int callReference =
            pendingHasReference ? pendingReference
                                : (blocks.empty() ? -1 : blocks.back().reference);
        bool callHasTransform =
            pendingHasTransform ? true
                                : (blocks.empty() ? false : blocks.back().hasTransform);
        const bool callWroteTransform = pendingHasTransform;
        CoordSystem callFrom =
            pendingHasTransform ? pendingFrom
                                : (blocks.empty() ? CoordSystem{} : blocks.back().fromCoord);
        CoordSystem callTo =
            pendingHasTransform ? pendingTo
                                : (blocks.empty() ? CoordSystem{} : blocks.back().toCoord);
        // <compile=…> on the statement itself wins; otherwise the block's word
        // (or the line above) decides, and Auto means "compiler's choice".
        CompileMode callCompile =
            item.hasCompile ? item.compile
                            : (pendingHasCompile
                                   ? pendingCompile
                                   : (blocks.empty() ? CompileMode::Auto
                                                     : blocks.back().compile));
        const std::wstring callCompileName =
            item.hasCompile ? item.compileName
                            : (pendingHasCompile
                                   ? pendingCompileName
                                   : (blocks.empty() ? std::wstring()
                                                     : blocks.back().compileName));
        // Written by the author for *this* statement, as opposed to inherited from
        // a block: either on the line itself or on the `<…>` line just above it.
        // A block's word arrives through `blocks.back()` and is inheritance.
        const bool callCompileWritten = item.hasCompile || pendingHasCompile;
        pendingHasClock = false;
        pendingWindows.clear();
        pendingHasReference = false;
        pendingHasTransform = false;
        pendingHasCompile = false;
        pendingCompileName.clear();

        std::wstring statement = item.text;
        const size_t firstLine = item.line;

        // A call may continue on the following lines until its parenthesis closes.
        while (ParenDepth(statement) > 0) {
            ++i;
            if (i >= items.size()) {
                error = AtCode(L"WM1008", firstLine, L"括号没有闭合的“)”");
                return false;
            }
            if (items[i].kind != ItemKind::Statement) {
                error = AtCode(L"WM1008", firstLine, L"括号没有闭合的“)”");
                return false;
            }
            statement += L" ";
            statement += items[i].text;
        }

        std::size_t open = statement.find(L'(');
        if (open == std::wstring::npos) {
            if (clockNumber != 0 || !callWindows.empty()) {
                error = AtCode(L"WM1011", firstLine, L"指令（Key:Value）只能写在顶层，不能挂在 <clock=N> 上");
                return false;
            }
            size_t colon = statement.find(L':');
            if (colon == std::wstring::npos) {
                error = AtCode(L"WM1006", firstLine,
                               L"无法识别，指令要写成 Key:Value，动作要写成 movePosition(...)");
                return false;
            }
            std::wstring key = Lower(statement.substr(0, colon));
            Trim(key);
            std::wstring value = statement.substr(colon + 1);
            Trim(value);

            Header* dest = nullptr;
            if (key == L"target" || key == L"title" || key == L"window") {
                dest = &hTarget;
            } else if (key == L"audiooffset" || key == L"offset" || key == L"delay") {
                dest = &hOffset;
            } else if (key == L"units" || key == L"unit") {
                dest = &hUnits;
            } else if (key == L"coordunits" || key == L"coords" || key == L"coord" ||
                       key == L"coordinateunits") {
                dest = &hCoords;
            } else if (key == L"bpm") {
                dest = &hBpm;
            } else if (key == L"loop") {
                dest = &hLoop;
            } else if (key == L"duration" || key == L"length") {
                dest = &hDuration;
            } else {
                error = AtCode(L"WM9003", firstLine, L"不认识的指令 “" + key + L"”");
                return false;
            }
            dest->seen = true;
            dest->line = firstLine;
            dest->value = value;
            continue;
        }

        std::wstring rawName = statement.substr(0, open);
        Trim(rawName);
        if (rawName.empty()) {
            error = AtCode(L"WM1006", firstLine, L"“(...)” 前面缺少函数名");
            return false;
        }
        // The argument list ends at the parenthesis that closes the call; text
        // after it is a trailing <…> mark, never part of the last argument.
        size_t close = open;
        int depth = 0;
        bool inQuote = false;
        for (; close < statement.size(); ++close) {
            const wchar_t ch = statement[close];
            if (ch == L'"') {
                inQuote = !inQuote;
            } else if (!inQuote && ch == L'(') {
                ++depth;
            } else if (!inQuote && ch == L')') {
                --depth;
                if (depth == 0) {
                    break;
                }
            }
        }
        if (close >= statement.size()) {
            error = AtCode(L"WM1008", firstLine, L"括号没有闭合的“)”");
            return false;
        }
        std::wstring args = statement.substr(open + 1, close - open - 1);

        // Angle brackets live at the start of a line, never after a call. There
        // used to be a trailing form -- movePosition(...)<transform:(A,B)> -- and
        // having two spellings of the same scope meant every reader (and every
        // error message) had to know both. One placement, one rule.
        std::wstring tail = statement.substr(close + 1);
        Trim(tail);
        if (!tail.empty()) {
            if (tail.size() >= 3 && tail.front() == L'<' && tail.back() == L'>') {
                error = AtCode(L"WM1010", firstLine, L"尖括号要写在行首。把“" + tail +
                                              L"”单独放一行，写在这条语句前面");
                return false;
            }
            error = AtCode(L"WM1010", firstLine, L"语句后面多了“" + tail + L"”；尖括号标记要写在行首");
            return false;
        }
        // transform(overlay: …, offset: …, group: N) is a header for the two
        // "{}" blocks that follow; it is not a call of its own.
        if (Lower(rawName) == L"transform" || Lower(rawName) == L"transition") {
            if (pairIndex >= 0) {
                error = AtCode(L"WM6005", firstLine, L"上一个 transform 还没有写完它的两个“{}”块");
                return false;
            }

            TransformSegment tr{};
            tr.line = firstLine;
            tr.clock = clockNumber;
            size_t positional = 0;
            for (const std::wstring& arg : SplitArgs(args)) {
                std::wstring name;
                std::wstring value;
                if (!SplitNamed(arg, name, value)) {
                    double n = 0.0;
                    if (!ParseNumber(arg, n) || positional > 1) {
                        error = AtCode(L"WM6005", firstLine,
                                       L"transform 的参数要写成 overlay: 0..1, offset: 0..1, group: N");
                        return false;
                    }
                    if (positional == 0) {
                        tr.overlay = n;
                    } else {
                        tr.offset = n;
                    }
                    ++positional;
                    continue;
                }
                if (name == L"overlay" || name == L"blend") {
                    if (!ParseNumber(value, tr.overlay)) {
                        error = AtCode(L"WM3005", firstLine, L"overlay 要是 0 到 1 之间的数字");
                        return false;
                    }
                } else if (name == L"offset" || name == L"at" || name == L"pos") {
                    if (!ParseNumber(value, tr.offset)) {
                        error = AtCode(L"WM3005", firstLine, L"offset 要是 0 到 1 之间的数字");
                        return false;
                    }
                } else if (name == L"group" || name == L"g") {
                    if (!ParseInteger(value, tr.group) || tr.group < 1 || tr.group > 64) {
                        error = AtCode(L"WM6001", firstLine, L"transform 的 group 要是 1 到 64 的整数");
                        return false;
                    }
                } else {
                    error = AtCode(L"WM1005", firstLine, L"transform 不支持参数 “" + name + L"”");
                    return false;
                }
            }
            if (tr.overlay < 0.0 || tr.overlay > 1.0) {
                error = AtCode(L"WM3005", firstLine, L"overlay 要是 0 到 1 之间的数字");
                return false;
            }
            if (tr.offset < 0.0 || tr.offset > 1.0) {
                error = AtCode(L"WM3005", firstLine, L"offset 要是 0 到 1 之间的数字");
                return false;
            }
            pairs.push_back(std::move(tr));
            pairIndex = static_cast<int>(pairs.size()) - 1;
            pairBlocks = 0;
                        continue;
        }

        Call nc{ firstLine, clockNumber, item.tag.number, item.tag, callWindows,
                 rawName, args, {}, callReference, callHasTransform, callWroteTransform, callFrom,
                 callTo };
        nc.compile = callCompile;
        nc.compileName = callCompileName;
        nc.compileNameExplicit = callCompileWritten && !callCompileName.empty();
        nc.compileWritten = callCompileWritten;
        nc.block = blocks.empty() ? 0 : blocks.back().serial;
        if (!blocks.empty() && blocks.back().transform >= 0) {
            nc.transform = blocks.back().transform;
            nc.transformSlot = blocks.back().transformSlot;

            if (nc.group != 0) {
                error = AtCode(L"WM6005", firstLine,
                               L"transform 块里的语句不要再写组标记，组号写在块开头那一行的 =[group:N] 里");
                return false;
            }
        }

        // A plugin's own motion verb is left as it was written: it is expanded
        // after the header is applied, because that is when the chart's unit
        // rules exist (see the track pass further down).

        calls.push_back(std::move(nc));
    }

    if (!blocks.empty()) {
        error = AtCode(L"WM1008", blocks.back().line,
                       L"<clock=N>{ 的块没有闭合的“}”");
        return false;
    }
    if (pairIndex >= 0) {
        error = AtCode(L"WM6005", pairs[static_cast<size_t>(pairIndex)].line,
                       L"transform 后面要跟两个“{}”块，每个块里一条轨迹");
        return false;
    }

    // A transform block holds position animations and nothing else: the pair is
    // two ends of one position, so a statement with no position has no side.
    // Caught here, once, for every family, so no statement can slip through as a
    // plain animation.
    for (const Call& call : calls) {
        if (call.transform < 0) {
            continue;
        }
        const std::wstring fn = Lower(call.name);
        // A plugin's track verb is a position animation too: the numbers it
        // writes are the same six `movePosition` takes. The size family is the
        // exception -- it is a track verb like the rest, but a pair has no size.
        const bool isSizeVerb = (fn == L"controlsize" || fn == L"size" ||
                                 fn == L"controlstate" || fn == L"state");
        const bool isPosition = !isSizeVerb &&
                                (fn == L"moveposition" || fn == L"move" ||
                                 fn == L"animateparameter" || fn == L"animate_parameter" ||
                                 fn == L"animateparam" || plugins::TrackProvided(fn));
        if (!isPosition) {
            error = AtCode(L"WM6005", call.line,
                           L"transform 块里只放位置动画（movePosition / 对象的 x、y），“" +
                               call.name + L"”不是位置");
            return false;
        }
    }

    // Operation groups: every number mentioned, in the order the file mentions it.
    for (const Call& call : calls) {
        if (call.group != 0) {
            Group* existing = nullptr;
            for (Group& g : chart.groups) {
                if (g.number == call.group) {
                    existing = &g;
                    break;
                }
            }
            if (!existing) {
                Group g{};
                g.number = call.group;
                g.line = call.line;
                if (call.tag.hasRange) {
                    g.hasRange = true;
                    g.startRaw = call.tag.start;
                    g.endRaw = call.tag.end;
                    g.startUnit = call.tag.startUnit;
                    g.endUnit = call.tag.endUnit;
                }
                chart.groups.push_back(g);
            } else if (call.tag.hasRange) {
                if (existing->hasRange &&
                    (existing->startRaw != call.tag.start || existing->endRaw != call.tag.end ||
                     existing->startUnit != call.tag.startUnit ||
                     existing->endUnit != call.tag.endUnit)) {
                    error = AtCode(L"WM6003", call.line, L"操作组 " + std::to_wstring(call.group) +
                                               L" 的时间区间和前面写的不一样（前一次在第 " +
                                               std::to_wstring(existing->line) + L" 行）");
                    return false;
                }
                existing->hasRange = true;
                existing->startRaw = call.tag.start;
                existing->endRaw = call.tag.end;
                existing->startUnit = call.tag.startUnit;
                existing->endUnit = call.tag.endUnit;
            }
        }
    }

    // transform blocks can name a group of their own, with no range: their
    // members give it one.
    for (const TransformSegment& tr : pairs) {
        if (tr.group == 0) {
            continue;
        }
        bool found = false;
        for (const Group& g : chart.groups) {
            if (g.number == tr.group) {
                found = true;
                break;
            }
        }
        if (!found) {
            Group g{};
            g.number = tr.group;
            g.line = tr.line;
            chart.groups.push_back(g);
        }
    }

    // Headers.
    if (hTarget.seen) {
        chart.targetTitle = hTarget.value;
    }
    if (hUnits.seen) {
        if (!ParseUnits(hUnits.value, chart.units)) {
            error = AtCode(L"WM2004", hUnits.line, L"Units 只能是 ms / beat");
            return false;
        }
    }
    if (hCoords.seen) {
        if (!ParseCoordUnits(hCoords.value, chart.coords)) {
            error = AtCode(L"WM2004", hCoords.line, L"CoordUnits 只能是 px / percent");
            return false;
        }
    }
    if (hBpm.seen) {
        double v = 0.0;
        if (!ParseNumber(hBpm.value, v) || v <= 0.0 || v > 1000.0) {
            error = AtCode(L"WM2005", hBpm.line, L"BPM 需要 0 到 1000 之间的正数");
            return false;
        }
        chart.bpm = v;
    }
    if (hLoop.seen) {
        if (!ParseBool(hLoop.value, chart.loop)) {
            error = AtCode(L"WM2004", hLoop.line, L"Loop 只能是 0 或 1");
            return false;
        }
    }

    if (chart.units == ChartUnits::Beats && chart.bpm <= 0.0) {
        error = AtFile(L"WM2006", L"Units 是 beat 时必须同时给出 BPM:xxx");
        return false;
    }

    const double timeScale = (chart.units == ChartUnits::Beats)
                                 ? kMsPerMinute / chart.bpm
                                 : 1.0;

    auto TimeValue = [&](const std::wstring& text, double& out) -> bool {
        NumberLiteral lit;
        if (!ParseLiteral(text, lit)) {
            return false;
        }
        const wchar_t* why = nullptr;
        return LiteralToChartTime(lit, timeScale, chart.bpm, out, why);
    };
    // AudioOffset is historically milliseconds regardless of Units; its inline
    // suffix is resolved against a 1.0 scale, so a bare `1000` still means 1 s.
    auto MillisecondsValue = [&](const std::wstring& text, double& out) -> bool {
        NumberLiteral lit;
        if (!ParseLiteral(text, lit)) {
            return false;
        }
        const wchar_t* why = nullptr;
        return LiteralToChartTime(lit, 1.0, chart.bpm, out, why);
    };

    if (hOffset.seen) {
        double v = 0.0;
        if (!MillisecondsValue(hOffset.value, v) || v < 0.0 || v > 600000.0) {
            error = AtCode(L"WM2005", hOffset.line, L"AudioOffset 需要 0 到 600000 之间的毫秒数");
            return false;
        }
        chart.audioOffsetMs = v;
    }

    // Duration is written in the chart's own unit, so beat charts scale it too.
    double declaredDuration = -1.0;
    if (hDuration.seen) {
        double v = 0.0;
        if (!TimeValue(hDuration.value, v) || v < 0.0) {
            error = AtCode(L"WM2005", hDuration.line, L"Duration 需要非负数字，可带 ms / s / m / bt 单位");
            return false;
        }
        declaredDuration = v * timeScale;
    }

    // Group ranges were collected as written; now that the unit is known, put
    // them on the master timeline.
    for (Group& g : chart.groups) {
        if (!g.hasRange) {
            continue;
        }
        double start = 0.0;
        double end = 0.0;
        const wchar_t* why = nullptr;
        NumberLiteral a;
        NumberLiteral b;
        a.value = g.startRaw;
        a.unit = g.startUnit;
        b.value = g.endRaw;
        b.unit = g.endUnit;
        if (!LiteralToChartTime(a, timeScale, chart.bpm, start, why) ||
            !LiteralToChartTime(b, timeScale, chart.bpm, end, why)) {
            error = AtCode(L"WM3002", g.line, std::wstring(L"操作组的时间区间无效：") +
                                          (why ? why : L"时间单位不对"));
            return false;
        }
        g.startMs = start * timeScale;
        g.endMs = end * timeScale;
        if (g.endMs <= g.startMs) {
            error = AtCode(L"WM2002", g.line, L"组的结束时间必须大于开始时间");
            return false;
        }
    }
    platform::Rect vs = platform::VirtualScreenRect();
    const double vw = static_cast<double>(vs.right - vs.left);
    const double vh = static_cast<double>(vs.bottom - vs.top);
    const bool chartPercent = (chart.coords == CoordUnits::Percent);

    // A plugin verb reads literals with the chart's own unit rules, so the reader
    // is installed before the statements are expanded -- not while the text is
    // walked, because `Units` / `BPM` / `CoordUnits` are only settled by now.
    g_units.timeScale = timeScale;
    g_units.bpm = chart.bpm;
    g_units.percent = chartPercent;
    g_units.vw = vw;
    g_units.vh = vh;
    plugins::SetUnits(&kUnits);

    // A plugin's own motion verb is expanded here, once the header has been
    // applied: a track verb reads literals with the chart's own unit rules, and
    // `Units` / `BPM` / `CoordUnits` are only settled by now. The expansion keeps
    // the statement's scope -- clock, windows, group, reference, transform -- so
    // the result is indistinguishable from a hand-written move: the plugin writes
    // the trajectory, the kernel writes the row, the compiler never hears of it.
    {
        std::vector<Call> expanded;
        expanded.reserve(calls.size());
        for (Call& call : calls) {
            const std::wstring verb = Lower(call.name);
            if (!plugins::TrackProvided(verb)) {
                expanded.push_back(std::move(call));
                continue;
            }
            std::vector<std::vector<double>> tracks;
            std::vector<std::vector<double>> sizes;
            std::wstring why;
            std::wstring whyCode;
            std::vector<std::pair<std::wstring, std::wstring>> params;
            params.emplace_back(std::wstring(), call.args);
            if (!plugins::ExpandTrack(verb, params, kDefaultStepMs, tracks, sizes, why,
                                      whyCode)) {
                // The plugin may name the code it fails under (motion quotes
                // WM3002 / WM1006 so a moved verb still reports as it always
                // did); WM1013 is the fallback for a plugin with no code to give.
                error = AtCode(whyCode.empty() ? L"WM1013" : whyCode.c_str(), call.line, why);
                return false;
            }
            // The channel decides which of the kernel's numeric verbs the numbers
            // become; the statement's own scope (clock, windows, group,
            // operation, reference, transform) comes along in the copy.
            for (std::vector<double>& one : tracks) {
                Call made = call;
                made.name = L"movePosition";
                made.args.clear();
                made.numbers = std::move(one);
                expanded.push_back(std::move(made));
            }
            for (std::vector<double>& one : sizes) {
                Call made = call;
                made.name = L"controlSize";
                made.args.clear();
                made.numbers = std::move(one);
                expanded.push_back(std::move(made));
            }
        }
        calls.swap(expanded);
    }

    // A verb nobody can reduce: a handler's. Everything else in the language is
    // finished by somebody downstream -- a statement expands into kernel
    // statements, a track becomes rows, a curve becomes samples -- but a handler
    // verb has no such layer. So the compiler builds the whole row here: which
    // plugin answers, what the arguments mean (the declaration says; the plugin
    // does not parse text), and how the event is carried out -- the last of which
    // it decides alone, from what the player drives, because that is a fact about
    // the file rather than about the plugin. Anything left undone at this point
    // would only surface as a call nobody can make at playback, which is exactly
    // the failure mode the declaration exists to remove.
    //
    // The statement leaves `calls` after this pass: downstream there is nothing
    // that could dispatch it, so leaving it would turn a working event into
    // "不认识的函数".
    {
        const auto sameName = [](const std::wstring& a, const std::wstring& b) {
            if (a.size() != b.size()) {
                return false;
            }
            for (std::size_t i = 0; i < a.size(); ++i) {
                const wchar_t x = (a[i] >= L'A' && a[i] <= L'Z') ? a[i] + 32 : a[i];
                const wchar_t y = (b[i] >= L'A' && b[i] <= L'Z') ? b[i] + 32 : b[i];
                if (x != y) {
                    return false;
                }
            }
            return true;
        };
        const auto putRecord = [](std::vector<std::uint8_t>& out, std::uint8_t tag,
                                  const std::uint8_t* bytes, std::size_t size) {
            out.push_back(tag);
            out.push_back(0);
            out.push_back(static_cast<std::uint8_t>(size & 0xFFu));
            out.push_back(static_cast<std::uint8_t>((size >> 8) & 0xFFu));
            out.insert(out.end(), bytes, bytes + size);
        };
        const auto putF64 = [&](std::vector<std::uint8_t>& out, double value) {
            std::uint8_t raw[8];
            std::memcpy(raw, &value, sizeof(raw));
            putRecord(out, 1, raw, sizeof(raw));
        };
        const auto putI32 = [&](std::vector<std::uint8_t>& out, std::int32_t value) {
            std::uint8_t raw[4];
            std::memcpy(raw, &value, sizeof(raw));
            putRecord(out, 2, raw, sizeof(raw));
        };

        std::vector<Call> kept;
        kept.reserve(calls.size());
        for (Call& call : calls) {
            const std::wstring verb = Lower(call.name);
            plugins::EventSource source;
            std::wstring why;
            if (!plugins::FindEvent(verb, source, why)) {
                if (!why.empty()) {
                    error = AtCode(L"WM1013", call.line, why);
                    return false;
                }
                kept.push_back(std::move(call));
                continue;
            }
            const plugins::EventDecl& decl = *source.decl;

            // How it is carried out. The plugin is not asked: it owns the verb and
            // what its arguments mean, while which column the file records is the
            // compiler's to choose -- the same division as the number. So the
            // question is only ever what the player can drive, and today that is
            // `once`: the handler is called at the moment and the picture is
            // whatever it wrote. A chart that asks for another way is told the
            // player cannot drive it, not that the plugin refused.
            const std::uint16_t supported = plugins::HandlerOpcodeSupport();
            std::uint8_t opcode = 1;
            plugins::MethodSource method;
            if (!call.compileName.empty()) {
                // A method the chart named. It is a plugin's, so the number is not
                // decided here: the compiler will hand out 0x10 upward while it
                // writes the method table, and this row is filled in then. Nothing
                // is asked of the player's mask either -- the mask says which of
                // the kernel's own ways can be driven, and a method arrives with
                // the driver that carries it.
                std::wstring methodWhy;
                if (!plugins::FindMethod(call.compileName, method, methodWhy)) {
                    error = AtCode(L"WM1007", call.line, methodWhy.empty()
                                                          ? L"<compile=…> 要的方法 “" +
                                                                call.compileName + L"” 找不到了"
                                                          : methodWhy);
                    return false;
                }
                opcode = 0;   // filled from the method table during compilation
            } else if (call.compile != CompileMode::Auto) {
                const std::uint8_t wanted = (call.compile == CompileMode::Sample) ? 3
                                           : (call.compile == CompileMode::Tween) ? 2
                                                                                  : 4;
                const wchar_t* asked = wanted == 3 ? L"sample" : (wanted == 2 ? L"tween" : L"eval");
                if ((supported & (1u << wanted)) == 0) {
                    // `tween` is on offer, so the only refusals left are the two
                    // ways that need rows: `sample` reads the kernel's table, and
                    // `eval` would mean the same thing tween already means here --
                    // the plugin's value is a function of `nowMs` either way.
                    const wchar_t* note = (wanted == 3)
                        ? L"（sample 是内核读采样行，插件的动词没有行可读）"
                        : L"（eval 对插件动词与 tween 等价——值本来就是按 nowMs 现算的，"
                          L"要跨度请写 <compile=tween>）";
                    error = AtCode(L"WM6011", call.line,
                                   L"“" + call.name + L"” 要求用 " + asked + L" 编译，但这一版" +
                                       L"驱动不了 " + asked + note);
                    return false;
                }
                opcode = wanted;
            }
            // `auto` for a plugin verb is `once`: a verb happens at one moment
            // unless the chart says otherwise. The mask says what *can* be driven,
            // not what to prefer -- picking the most capable way by default would
            // turn every plugin event into a span the first time tween landed.

            // The arguments, read against the declaration. Positional ones are
            // matched in declaration order among the unnamed slots; named ones by
            // name. A chart that writes the wrong shape is a chart error with a
            // line number -- the plugin never has to defend itself.
            const std::size_t count = decl.params.size();
            std::vector<std::vector<std::uint8_t>> encoded(count);
            std::vector<bool> wrote(count, false);
            std::vector<std::wstring> texts;
            std::size_t positional = 0;

            for (const std::wstring& piece : SplitArgs(call.args)) {
                if (piece.empty()) {
                    continue;
                }
                std::wstring key;
                std::wstring value;
                int index = -1;
                if (SplitNamed(piece, key, value)) {
                    for (std::size_t k = 0; k < count; ++k) {
                        if (!decl.params[k].name.empty() &&
                            sameName(decl.params[k].name, key)) {
                            index = static_cast<int>(k);
                            break;
                        }
                    }
                    if (index < 0) {
                        error = AtCode(L"WM1005", call.line,
                                       L"“" + call.name + L"” 没有 “" + key +
                                           L"” 这个参数；插件 “" + source.plugin +
                                           L"” 声明的是 " + (count == 0 ? std::wstring(L"无参数") :
                                           [&] {
                                               std::wstring list;
                                               for (const auto& one : decl.params) {
                                                   if (!list.empty()) list += L", ";
                                                   list += one.name.empty() ? L"<位置参数>"
                                                                            : one.name;
                                               }
                                               return list;
                                           }()));
                        return false;
                    }
                } else {
                    while (positional < count && !decl.params[positional].name.empty()) {
                        ++positional;
                    }
                    if (positional >= count) {
                        error = AtCode(L"WM1006", call.line,
                                       L"“" + call.name + L"” 参数多了：插件 “" + source.plugin +
                                           L"” 只声明了 " + std::to_wstring(count) + L" 个");
                        return false;
                    }
                    index = static_cast<int>(positional);
                    value = piece;
                    ++positional;
                }
                if (wrote[static_cast<std::size_t>(index)]) {
                    error = AtCode(L"WM1006", call.line,
                                   L"“" + call.name + L"” 的参数 " + decl.params[static_cast<std::size_t>(index)].name +
                                       L" 写了两次");
                    return false;
                }

                std::vector<std::uint8_t>& out = encoded[static_cast<std::size_t>(index)];
                switch (decl.params[static_cast<std::size_t>(index)].type) {
                case WM_PARAM_NUMBER: {
                    double n = 0.0;
                    if (!ParseNumber(value, n)) {
                        error = AtCode(L"WM3002", call.line,
                                       L"“" + call.name + L"” 的这个参数不是数字：“" + value + L"”");
                        return false;
                    }
                    putF64(out, n);
                    break;
                }
                case WM_PARAM_INT: {
                    int n = 0;
                    if (!ParseInteger(value, n)) {
                        error = AtCode(L"WM3004", call.line,
                                       L"“" + call.name + L"” 的这个参数要是整数：“" + value + L"”");
                        return false;
                    }
                    putI32(out, static_cast<std::int32_t>(n));
                    break;
                }
                case WM_PARAM_TEXT: {
                    const std::wstring literal = UnquoteText(value);
                    if (literal.size() >= 0xFFFFu) {
                        error = AtCode(L"WM1006", call.line, L"“" + call.name + L"” 的文本太长");
                        return false;
                    }
                    std::uint8_t raw[4];
                    const std::uint32_t slot = static_cast<std::uint32_t>(texts.size());
                    std::memcpy(raw, &slot, sizeof(raw));
                    putRecord(out, 4, raw, sizeof(raw));
                    texts.push_back(literal);
                    break;
                }
                case WM_PARAM_TIME: {
                    NumberLiteral lit;
                    double n = 0.0;
                    const wchar_t* timeWhy = nullptr;
                    if (!ParseLiteral(value, lit) ||
                        !LiteralToChartTime(lit, timeScale, chart.bpm, n, timeWhy)) {
                        error = AtCode(L"WM3002", call.line,
                                       L"“" + call.name + L"” 的这个参数不是时间：“" + value +
                                           L"”（可用 ms / s / m / bt）");
                        return false;
                    }
                    putF64(out, n * timeScale);
                    break;
                }
                case WM_PARAM_COORD: {
                    NumberLiteral lit;
                    double n = 0.0;
                    const wchar_t* coordWhy = nullptr;
                    if (!ParseLiteral(value, lit) ||
                        !LiteralToChartCoord(lit, true, chartPercent, vw, vh, n,
                                             coordWhy)) {
                        error = AtCode(L"WM3002", call.line,
                                       L"“" + call.name + L"” 的这个参数不是坐标：“" + value +
                                           L"”（可用 px / pt）");
                        return false;
                    }
                    putF64(out, n);
                    break;
                }
                case WM_PARAM_FLAG: {
                    const std::wstring flag = Lower(UnquoteText(value));
                    int n = 0;
                    if (flag == L"on" || flag == L"true" || flag == L"yes" || flag == L"1") {
                        n = 1;
                    } else if (flag == L"off" || flag == L"false" || flag == L"no" ||
                               flag == L"0") {
                        n = 0;
                    } else {
                        error = AtCode(L"WM1006", call.line,
                                       L"“" + call.name + L"” 的这个参数要是 on / off：“" +
                                           value + L"”");
                        return false;
                    }
                    putI32(out, static_cast<std::int32_t>(n));
                    break;
                }
                case WM_PARAM_POINT: {
                    std::wstring body = value;
                    Trim(body);
                    if (body.size() >= 2 && body.front() == L'(' && body.back() == L')') {
                        body = body.substr(1, body.size() - 2);
                    }
                    const std::vector<std::wstring> pair = SplitArgs(body);
                    double x = 0.0;
                    double y = 0.0;
                    if (pair.size() != 2 || !ParseNumber(pair[0], x) ||
                        !ParseNumber(pair[1], y)) {
                        error = AtCode(L"WM1006", call.line,
                                       L"“" + call.name + L"” 的这个参数要写成 (x, y)：“" +
                                           value + L"”");
                        return false;
                    }
                    std::uint8_t raw[16];
                    std::memcpy(raw, &x, 8);
                    std::memcpy(raw + 8, &y, 8);
                    putRecord(out, 5, raw, sizeof(raw));
                    break;
                }
                default: {
                    error = AtCode(L"WM1013", call.line,
                                   L"“" + call.name + L"” 的参数类型 " +
                                       std::to_wstring(decl.params[static_cast<std::size_t>(index)].type) +
                                       L" 这一版读不了");
                    return false;
                }
                }
                wrote[static_cast<std::size_t>(index)] = true;
            }

            for (std::size_t k = 0; k < count; ++k) {
                if (!wrote[k] && decl.params[k].required) {
                    error = AtCode(L"WM1006", call.line,
                                   L"“" + call.name + L"” 少了必填参数 " +
                                       (decl.params[k].name.empty()
                                            ? std::wstring(L"<位置参数>")
                                            : decl.params[k].name));
                    return false;
                }
            }

            HandlerEvent made;
            made.line = call.line;
            made.operation = call.tag.operation;
            made.block = call.block;
            made.plugin = source.plugin;
            made.verb = decl.verb;
            made.versionCode = plugins::PackPluginVersion(source.version);
            made.opcode = opcode;
            made.flags = decl.flags;
            made.methodPlugin = method.plugin;
            made.methodName = method.name;
            made.methodVersion = plugins::PackPluginVersion(method.version);
            // What it is addressed to. A statement scoped to windows speaks for
            // the first of them; an unscoped one is addressed to nothing, which a
            // handler is expected to refuse rather than guess at.
            // What it is addressed to. A statement scoped to several windows
            // speaks for each of them -- the same event once per window, the way
            // an animation statement becomes one track per window. Anything else
            // would make `<window=(0,1)>` mean "the first one" without saying so.
            // An unscoped statement is addressed to nothing, which a handler is
            // expected to refuse rather than guess at.
            for (const std::vector<std::uint8_t>& one : encoded) {
                made.payload.insert(made.payload.end(), one.begin(), one.end());
            }
            made.texts = std::move(texts);
            std::vector<int> targets;
            for (const int w : call.windows) {
                if (std::find(targets.begin(), targets.end(), w) == targets.end()) {
                    targets.push_back(w);
                }
            }
            if (targets.empty()) {
                targets.push_back(-1);   // "no window", kept as the single case
            }
            for (const int target : targets) {
                HandlerEvent one = made;
                one.targetKind = (target < 0) ? 0 : 1;
                one.targetIndex = (target < 0) ? 0u : static_cast<std::uint32_t>(target);
                chart.handlerEvents.push_back(std::move(one));
            }
            // The number space is 0x0100..0xFFFE, and the kinds of event a file
            // can name is bounded by it. Checked here so the compile pass can hand
            // out numbers without a failure path nobody would ever see.
            if (chart.handlerEvents.size() > 60000) {
                error = AtCode(L"WM6012", call.line,
                               L"这份谱面引用了太多插件事件（上限 60000 种）");
                return false;
            }
        }
        calls.swap(kept);
    }
    // <compile=…>: the author may name the way a statement reaches the .wmb.
    // That choice is about the event table, and the table only knows one way to
    // carry an animation today -- the sample rows. Honouring `tween` or `eval`
    // by quietly baking samples would be the worst outcome: the chart says one
    // thing, the file does another, and nothing ever tells anyone.
    for (const Call& call : calls) {
        // A method written on a block reaches every statement inside it -- including
        // the animation those events drive. Only the events can honour it; a
        // statement that bakes has nothing to drive, so it goes on baking and the
        // name costs it nothing. Written on the statement itself, the same name is
        // the author asking for something that cannot happen, and that is refused.
        if (!call.compileName.empty() && !call.compileNameExplicit) {
            continue;
        }
        if (!call.compileName.empty()) {
            // Everything a handler event says has been taken out of `calls` by now.
            // What is left is a statement that bakes into rows, and a method is a
            // way of running an event -- there would be nothing left for it to
            // drive once the rows were written.
            error = AtCode(L"WM1007", call.line,
                           L"“" + call.name + L"” 不能用 <compile=" + call.compileName +
                               L">：编译方法只作用于插件事件（handler 动词），" +
                               L"因为它是播放时驱动事件的方式，而普通语句在播放前就烘成了采样行");
            return false;
        }
        if (call.compile != CompileMode::Tween && call.compile != CompileMode::Eval) {
            continue;
        }
        // Inherited from a block, `tween` / `eval` stops at a statement that bakes,
        // for the same reason a method name does: the block usually holds both the
        // events and the animation they drive, and only the events can be carried
        // across a span. Written here, it is the author asking for something the
        // compiler will not do behind their back.
        if (!call.compileWritten) {
            continue;
        }
        const wchar_t* asked = call.compile == CompileMode::Tween ? L"tween" : L"eval";
        error = AtCode(L"WM6011", call.line,
                       L"“" + call.name + L"” 要求用 " + asked +
                           L" 编译，但这一条是动画语句，只走 sample：" +
                           (call.compile == CompileMode::Tween
                                ? L"tween 事件要在文件里存端点，而烘好的采样行本身就是端点之间的每一步——"
                                  L"再存一份就是同一组数目的第二份拷贝。<compile=tween> 给的是插件动词"
                                : L"eval 属于 live 模式：不烘行、播放期现场算，这一版没有求值器，"
                                  L"装载器也不认 live 文件（BIN2012）。去掉 <compile=…> 或写成 sample"));
        return false;
    }

    auto CoordValue = [&](const std::wstring& text, bool xAxis, double& out) -> bool {
        NumberLiteral lit;
        if (!ParseLiteral(text, lit)) {
            return false;
        }
        const wchar_t* why = nullptr;
        return LiteralToChartCoord(lit, xAxis, chart.coords == CoordUnits::Percent,
                                   vw, vh, out, why);
    };
    auto CoordLiteral = [&](const NumberLiteral& lit, bool xAxis, double& out) -> bool {
        const wchar_t* why = nullptr;
        if (lit.unit == InlineUnit::Chart) {
            out = lit.value;
            return true;
        }
        return LiteralToChartCoord(lit, xAxis, chart.coords == CoordUnits::Percent,
                                   vw, vh, out, why);
    };
    auto ViewLiteral = [&](const NumberLiteral& lit, bool defaultPercent, double& out,
                           bool& percent) -> bool {
        if (lit.unit == InlineUnit::Chart) {
            out = lit.value;
            percent = defaultPercent;
            return true;
        }
        if (lit.unit == InlineUnit::Pixels) {
            if (defaultPercent) {
                return false;   // cannot switch a view object's field from pt to px
            }
            out = lit.value;
            percent = false;
            return true;
        }
        if (lit.unit == InlineUnit::Percent) {
            if (!defaultPercent) {
                return false;   // cannot switch a view object's field from px to pt
            }
            out = lit.value;
            percent = true;
            return true;
        }
        return false;
    };


    auto toX = [&](double v) -> double {
        return (chart.coords == CoordUnits::Percent) ? static_cast<double>(vs.left) + v * vw : v;
    };
    auto toY = [&](double v) -> double {
        return (chart.coords == CoordUnits::Percent) ? static_cast<double>(vs.top) + v * vh : v;
    };
    auto toW = [&](double v) -> int {
        return static_cast<int>(std::llround((chart.coords == CoordUnits::Percent) ? v * vw : v));
    };
    auto toH = [&](double v) -> int {
        return static_cast<int>(std::llround((chart.coords == CoordUnits::Percent) ? v * vh : v));
    };

    // The master clock always exists; it is clock number 0.
    Clock master{};
    master.number = 0;
    master.startMs = 0.0;
    master.bpm = chart.bpm;
    chart.clocks.push_back(master);

    // createWindow: declares the windows the chart may drive later. Only the
    // declaration is stored for now (index, initial geometry, layer).
    for (const Call& call : calls) {
        const std::wstring fn = Lower(call.name);
        if (fn != L"createwindow" && fn != L"create_window" && fn != L"window") {
            continue;
        }
        if (call.clockNumber != 0 || !call.windows.empty()) {
            error = AtCode(L"WM1011", call.line, L"createWindow 只能写在顶层，不能挂在 <clock=N> / <window=(…)> 上");
            return false;
        }
        if (call.group != 0) {
            error = AtCode(L"WM1011", call.line, L"组标记只能加在动作上，createWindow 不能打组");
            return false;
        }

        ChartWindow win{};
        win.line = call.line;
        bool hasIndex = false;
        bool hasX = false;
        bool hasY = false;
        bool hasWidth = false;
        bool hasHeight = false;
        bool hasLayer = false;

        for (const std::wstring& arg : SplitArgs(call.args)) {
            if (arg.empty()) {
                continue;
            }
            std::wstring name;
            std::wstring value;
            if (!SplitNamed(arg, name, value)) {
                error = AtCode(L"WM1006", call.line, L"createWindow 的参数要写成 name: value，例如 "
                                              L"createWindow(index: 1, x: 0, y: 0, width: 400, "
                                              L"height: 300, layer: 1.0)");
                return false;
            }
            if (name == L"index" || name == L"number" || name == L"id" || name == L"n") {
                if (!ParseInteger(value, win.index) || win.index < 0 || win.index > 255) {
                    error = AtCode(L"WM3004", call.line,
                                   L"createWindow 的 index 要是 0 到 255 的整数（0 是默认窗口）");
                    return false;
                }
                hasIndex = true;
            } else if (name == L"x" || name == L"left") {
                double v = 0.0;
                if (!CoordValue(value, true, v)) {
                    error = AtCode(L"WM3002", call.line, L"createWindow 的 x 不是数字，或单位不对（可用 px / pt）");
                    return false;
                }
                win.x = static_cast<int>(std::llround(toX(v)));
                hasX = true;
            } else if (name == L"y" || name == L"top") {
                double v = 0.0;
                if (!CoordValue(value, false, v)) {
                    error = AtCode(L"WM3002", call.line, L"createWindow 的 y 不是数字，或单位不对（可用 px / pt）");
                    return false;
                }
                win.y = static_cast<int>(std::llround(toY(v)));
                hasY = true;
            } else if (name == L"width" || name == L"w") {
                double v = 0.0;
                if (!CoordValue(value, true, v)) {
                    error = AtCode(L"WM3002", call.line, L"createWindow 的 width 不是数字，或单位不对（可用 px / pt）");
                    return false;
                }
                win.width = toW(v);
                hasWidth = true;
            } else if (name == L"height" || name == L"h") {
                double v = 0.0;
                if (!CoordValue(value, false, v)) {
                    error = AtCode(L"WM3002", call.line, L"createWindow 的 height 不是数字，或单位不对（可用 px / pt）");
                    return false;
                }
                win.height = toH(v);
                hasHeight = true;
            } else if (name == L"layer" || name == L"z" || name == L"depth") {
                if (!ParseNumber(value, win.layer)) {
                    error = AtCode(L"WM3001", call.line, L"createWindow 的 layer 不是数字");
                    return false;
                }
                if (std::fabs(win.layer) > 100000.0) {
                    error = AtCode(L"WM3003", call.line, L"createWindow 的 layer 超出允许范围（-100000 ~ 100000）");
                    return false;
                }
                hasLayer = true;
            } else if (name == L"anchor" || name == L"origin" || name == L"pivot") {
                if (!ParseAnchor(value, win.anchorX, win.anchorY)) {
                    error = AtCode(L"WM1007", call.line,
                                   L"createWindow 的 anchor 要写成 center / top-left / top / "
                                   L"bottom / left / right，或 (x, y)（0~1 的比例）");
                    return false;
                }
            } else if (name == L"target" || name == L"title" || name == L"handle" || name == L"hwnd") {
                error = AtCode(L"WM1005", call.line,
                               L"createWindow 目前只接受 index / x / y / width / height / layer / anchor");
                return false;
            } else {
                error = AtCode(L"WM1005", call.line, L"createWindow 不支持参数 “" + name + L"”");
                return false;
            }
        }

        if (!hasIndex) {
            error = AtCode(L"WM4003", call.line, L"createWindow 必须指定 index（1 到 255）");
            return false;
        }
        if (!hasX || !hasY) {
            error = AtCode(L"WM4003", call.line, L"createWindow 必须指定初始位置 x 和 y");
            return false;
        }
        if (!hasWidth || !hasHeight) {
            error = AtCode(L"WM4003", call.line, L"createWindow 必须指定初始尺寸 width 和 height");
            return false;
        }
        if (!hasLayer) {
            error = AtCode(L"WM4003", call.line, L"createWindow 必须指定 layer（图层，相当于 z 轴，越大越靠上）");
            return false;
        }
        if (win.width <= 0.0 || win.height <= 0.0 ||
            win.width > 20000.0 || win.height > 20000.0) {
            error = AtCode(L"WM3003", call.line, L"createWindow 的宽高需要大于 0 且不超过 20000");
            return false;
        }
        if (std::fabs(static_cast<double>(win.x)) > 100000.0 ||
            std::fabs(static_cast<double>(win.y)) > 100000.0) {
            error = AtCode(L"WM3003", call.line, L"createWindow 的坐标超出允许范围");
            return false;
        }
        if (const ChartWindow* existing = chart.WindowAt(win.index)) {
            error = AtCode(L"WM4002", call.line, L"createWindow 的 index " + std::to_wstring(win.index) +
                                          L" 和第 " + std::to_wstring(existing->line) +
                                          L" 行重复了");
            return false;
        }
        chart.windows.push_back(win);
    }

    // createColor: the one style resource that survived. A colour is either solid
    // or a gradient, and it may be declared after its first use — references are
    // resolved once the whole file has been read.
    for (const Call& call : calls) {
        const std::wstring fn = Lower(call.name);
        if (fn != L"createcolor" && fn != L"create_color" && fn != L"color") {
            continue;
        }
        if (call.clockNumber != 0 || !call.windows.empty() || call.group != 0) {
            error = AtCode(L"WM1011", call.line, L"createColor 只能写在顶层，不能挂计时器 / 窗口 / 组标记");
            return false;
        }
        if (call.reference >= 0 || call.hasTransform) {
            error = AtCode(L"WM6009", call.line, L"createColor 是声明，不接受 <reference> / <transform>");
            return false;
        }
        ChartColor color;
        color.line = call.line;
        bool hasIndex = false;
        std::wstring why;
        const wchar_t* code = L"WM1006";
        if (!ParseGroupedColorArgs(SplitArgs(call.args), color, hasIndex, why, &code)) {
            error = AtCode(code, call.line, why.rfind(L"createColor", 0) == 0
                                               ? why
                                               : L"createColor：" + why);
            return false;
        }
        if (!hasIndex) {
            error = AtCode(L"WM9002", call.line, L"createColor 必须指定 index");
            return false;
        }
        if (const ChartColor* existing = chart.FindColor(color.index)) {
            error = AtCode(L"WM9002", call.line, L"createColor 的 index " + std::to_wstring(color.index) +
                                          L" 和第 " + std::to_wstring(existing->line) +
                                          L" 行重复了");
            return false;
        }
        chart.colors.push_back(std::move(color));
    }

    // createShape: a shape is an object of its own, so every createObject that names it
    // shares one declaration instead of repeating the group.
    for (const Call& call : calls) {
        const std::wstring fn = Lower(call.name);
        if (fn != L"createshape" && fn != L"create_shape" && fn != L"shape") {
            continue;
        }
        if (call.clockNumber != 0 || !call.windows.empty() || call.group != 0) {
            error = AtCode(L"WM1011", call.line, L"createShape 只能写在顶层，不能挂计时器 / 窗口 / 组标记");
            return false;
        }
        if (call.reference >= 0 || call.hasTransform) {
            error = AtCode(L"WM6009", call.line, L"createShape 是声明，不接受 <reference> / <transform>");
            return false;
        }
        ChartShape shape;
        shape.line = call.line;
        bool hasIndex = false;
        std::wstring why;
        const wchar_t* code = L"WM1006";
        if (!ParseShapeArgs(SplitArgs(call.args), chartPercent, shape, hasIndex, why, &code)) {
            error = AtCode(code, call.line, why.rfind(L"createShape", 0) == 0
                                               ? why
                                               : L"createShape：" + why);
            return false;
        }
        if (!hasIndex) {
            error = AtCode(L"WM5002", call.line, L"createShape 必须指定 index");
            return false;
        }
        if (const ChartShape* existing = chart.FindShape(shape.index)) {
            error = AtCode(L"WM5003", call.line, L"createShape 的 index " + std::to_wstring(shape.index) +
                                          L" 和第 " + std::to_wstring(existing->line) +
                                          L" 行重复了");
            return false;
        }
        chart.shapes.push_back(shape);
    }

    // createObject: a text / shape object drawn inside one chart window's client area.
    // Only the declaration is stored for now; the player paints it on the stage.
    for (const Call& call : calls) {
        const std::wstring fn = Lower(call.name);
        if (fn != L"createobject" && fn != L"create_object" && fn != L"object") {
            continue;
        }
        if (call.clockNumber != 0 || !call.windows.empty()) {
            error = AtCode(L"WM1011", call.line, L"createObject 只能写在顶层，不能挂在 <clock=N> / <window=(…)> 上");
            return false;
        }
        if (call.group != 0) {
            error = AtCode(L"WM1011", call.line, L"组标记只能加在动作上，createObject 不能打组");
            return false;
        }

        ChartObject obj;
        std::wstring objectError;
        if (!ParseGroupedObject(call, chart, chartPercent, vw, vh, obj, objectError)) {
            error = objectError;
            return false;
        }
        for (const ChartObject& prev : chart.objects) {
            if (prev.index == obj.index) {
                error = AtCode(L"WM5003", call.line, L"createObject 的 index " +
                                              std::to_wstring(obj.index) +
                                              L" 和第 " + std::to_wstring(prev.line) +
                                              L" 行重复了（对象编号在全谱唯一）");
                return false;
            }
        }
        chart.objects.push_back(std::move(obj));
        continue;

    }

    // Colours and shapes may be declared after their first use, so resolve the
    // references once the whole file has been read.
    for (ChartObject& obj : chart.objects) {
        if (obj.colorIndex >= 0 && chart.FindColor(obj.colorIndex) == nullptr) {
            error = AtCode(L"WM9002", obj.line, L"createObject " + std::to_wstring(obj.index) + L" 的 color " +
                                        std::to_wstring(obj.colorIndex) +
                                        L" 还没有用 createColor 声明");
            return false;
        }
        if (obj.borderKind == BorderKind::Line && obj.borderColorIndex >= 0 &&
            chart.FindColor(obj.borderColorIndex) == nullptr) {
            error = AtCode(L"WM9002", obj.line, L"createObject " + std::to_wstring(obj.index) +
                                        L" 的 border.color " +
                                        std::to_wstring(obj.borderColorIndex) +
                                        L" 还没有用 createColor 声明");
            return false;
        }
        if (obj.textColorIndex >= 0 && chart.FindColor(obj.textColorIndex) == nullptr) {
            error = AtCode(L"WM9002", obj.line, L"createObject " + std::to_wstring(obj.index) +
                                        L" 的 textColor " +
                                        std::to_wstring(obj.textColorIndex) +
                                        L" 还没有用 createColor 声明");
            return false;
        }
        if (obj.shapeKind == ObjectShapeKind::None) {
            obj.shapeRadius = 0.0;
            obj.shapeRadiusPercent = true;
            if (obj.hasShapeWidth || obj.hasShapeHeight) {
                error = AtCode(L"WM5005", obj.line, L"createObject " + std::to_wstring(obj.index) +
                                            L" 的 shapeWidth / shapeHeight 需要 shape");
                return false;
            }
        } else {
            if (obj.hasShapeRadius && obj.shapeKind == ObjectShapeKind::Rectangle) {
                error = AtCode(L"WM5005", obj.line, L"createObject " + std::to_wstring(obj.index) +
                                            L" 的 radius 只对 rounded / round 形状有效");
                return false;
            }
            if ((obj.hasShapeWidth || obj.hasShapeHeight) &&
                obj.shapeKind == ObjectShapeKind::Round) {
                error = AtCode(L"WM5005", obj.line, L"createObject " + std::to_wstring(obj.index) +
                                            L" 的 shapeWidth / shapeHeight 只对 rectangle / "
                                            L"rounded 有效；round 用 radius");
                return false;
            }
        }
    }

    // bindWindow: ties a declared window to a real top-level window by its title.
    // A window with no binding stays empty, and its motion is simply not played.
    for (const Call& call : calls) {
        const std::wstring fn = Lower(call.name);
        if (fn != L"bindwindow" && fn != L"bind_window") {
            continue;
        }
        if (call.clockNumber != 0) {
            error = AtCode(L"WM1011", call.line, L"bindWindow 只能写在顶层，不能挂在 <clock=N> 上");
            return false;
        }
        if (!call.windows.empty()) {
            error = AtCode(L"WM1012", call.line, L"bindWindow 不能用 <window=(…)> 指定窗口，它自己就带 index");
            return false;
        }
        if (call.group != 0) {
            error = AtCode(L"WM1011", call.line, L"组标记只能加在动作上，bindWindow 不能打组");
            return false;
        }

        WindowBinding bind{};
        bind.line = call.line;
        bool hasIndex = false;
        bool hasTitle = false;
        std::wstring matchText;

        for (const std::wstring& arg : SplitArgs(call.args)) {
            if (arg.empty()) {
                continue;
            }
            std::wstring name;
            std::wstring value;
            if (!SplitNamed(arg, name, value)) {
                error = AtCode(L"WM1006", call.line, L"bindWindow 的参数要写成 name: value，例如 "
                                              L"bindWindow(index: 0, target: \"记事本\")");
                return false;
            }
            if (name == L"index" || name == L"number" || name == L"id" || name == L"n") {
                if (!ParseInteger(value, bind.index) || bind.index < 0 || bind.index > 255) {
                    error = AtCode(L"WM3004", call.line, L"bindWindow 的 index 要是 0 到 255 的整数");
                    return false;
                }
                hasIndex = true;
            } else if (name == L"target" || name == L"title" || name == L"name" ||
                       name == L"window") {
                std::wstring title = value;
                Trim(title);
                if (title.size() >= 2 && (title.front() == L'"' || title.front() == L'\'') &&
                    title.back() == title.front()) {
                    title = title.substr(1, title.size() - 2);
                    Trim(title);
                }
                const std::wstring lowerTitle = Lower(title);
                if (lowerTitle == L"self" || lowerTitle == L"own" || lowerTitle == L"generated" ||
                    title == L"自行生成" || title == L"自绘") {
                    bind.self = true;
                    bind.title.clear();
                    hasTitle = true;
                    continue;
                }
                if (title.empty()) {
                    error = AtCode(L"WM4004", call.line, L"bindWindow 的 target 不能是空标题");
                    return false;
                }
                bind.title = title;
                hasTitle = true;
            } else if (name == L"match" || name == L"mode") {
                matchText = Lower(value);
                Trim(matchText);
            } else if (name == L"hwnd" || name == L"handle") {
                error = AtCode(L"WM4004", call.line, L"bindWindow 只按标题绑定，hwnd 请在操作面板里手动绑");
                return false;
            } else {
                error = AtCode(L"WM1005", call.line, L"bindWindow 不支持参数 “" + name + L"”（可用 index / target / match）");
                return false;
            }
        }

        if (!hasIndex) {
            error = AtCode(L"WM4004", call.line, L"bindWindow 必须指定 index");
            return false;
        }
        if (!hasTitle) {
            error = AtCode(L"WM4004", call.line, L"bindWindow 必须指定 target（窗口标题）");
            return false;
        }
        if (!matchText.empty()) {
            if (matchText == L"exact" || matchText == L"equal" || matchText == L"full") {
                bind.exact = true;
            } else if (matchText == L"fuzzy" || matchText == L"contains" || matchText == L"any") {
                bind.exact = false;
            } else {
                error = AtCode(L"WM4004", call.line, L"bindWindow 的 match 只能是 fuzzy（包含）或 exact（完全相同）");
                return false;
            }
        }
        if (const WindowBinding* existing = chart.FindBinding(bind.index)) {
            error = AtCode(L"WM4004", call.line, L"bindWindow 的 index " + std::to_wstring(bind.index) +
                                          L" 和第 " + std::to_wstring(existing->line) + L" 行重复了");
            return false;
        }
        chart.bindings.push_back(bind);
    }

    // createClock first: it defines the clocks the rest of the file may use.
    for (const Call& call : calls) {
        const std::wstring fn = Lower(call.name);
        if (fn != L"createclock" && fn != L"create_clock") {
            continue;
        }
        if (call.clockNumber != 0) {
            error = AtCode(L"WM1011", call.line, L"createClock 只能写在顶层，不能挂在 <clock=N> 上");
            return false;
        }

        int number = -1;
        bool hasNumber = false;
        double start = 0.0;
        double life = -1.0;
        double bpm = chart.bpm;
        bool hasBpm = false;
        double priority = 0.0;

        for (const std::wstring& arg : SplitArgs(call.args)) {
            if (arg.empty()) {
                continue;
            }
            std::wstring name;
            std::wstring value;
            if (!SplitNamed(arg, name, value)) {
                error = AtCode(L"WM1006", call.line, L"createClock 的参数要写成 name: value，例如 createClock(number: 1, start: 300)");
                return false;
            }
            if (name == L"number" || name == L"n" || name == L"id" || name == L"index") {
                if (!ParseInteger(value, number)) {
                    error = AtCode(L"WM3004", call.line, L"createClock 的 number 要是整数");
                    return false;
                }
                hasNumber = true;
            } else if (name == L"start" || name == L"begin" || name == L"from") {
                if (!TimeValue(value, start) || start < 0.0) {
                    error = AtCode(L"WM3005", call.line, L"createClock 的 start 要是不小于 0 的时间（可用 ms / s / m / bt）");
                    return false;
                }
            } else if (name == L"duration" || name == L"life" || name == L"length") {
                if (!TimeValue(value, life) || life <= 0.0) {
                    error = AtCode(L"WM2001", call.line, L"createClock 的 duration 要是大于 0 的时间（可用 ms / s / m / bt）");
                    return false;
                }
            } else if (name == L"bpm" || name == L"speed") {
                if (!ParseNumber(value, bpm) || bpm <= 0.0 || bpm > 1000.0) {
                    error = AtCode(L"WM3005", call.line, L"createClock 的 bpm 要在 0 到 1000 之间");
                    return false;
                }
                hasBpm = true;
            } else if (name == L"priority" || name == L"prio" || name == L"p") {
                if (!ParseNumber(value, priority) || priority < -100000.0 ||
                    priority > 100000.0) {
                    error = AtCode(L"WM3005", call.line, L"createClock 的 priority 要是 -100000 到 100000 之间的数字");
                    return false;
                }
            } else {
                error = AtCode(L"WM1005", call.line,
                               L"createClock 不认识参数 “" + name +
                                   L"”（可用 number / start / duration / bpm / priority）");
                return false;
            }
        }

        if (!hasNumber) {
            error = AtCode(L"WM8003", call.line, L"createClock 必须给出 number: N");
            return false;
        }
        if (number == 0) {
            error = AtCode(L"WM8004", call.line, L"0 号是主计时器，不能再被 createClock 定义");
            return false;
        }
        if (number < 1 || number > 64) {
            error = AtCode(L"WM3004", call.line, L"createClock 的 number 要在 1 到 64 之间");
            return false;
        }
        for (const Clock& c : chart.clocks) {
            if (c.number == number) {
                error = AtCode(L"WM8002", call.line, L"clock=" + std::to_wstring(number) + L" 已经用 createClock 定义过了");
                return false;
            }
        }

        Clock clock{};
        clock.number = number;
        clock.line = call.line;
        clock.startMs = start * timeScale;
        clock.lifeMs = (life < 0.0) ? -1.0 : life * timeScale;
        clock.bpm = hasBpm ? bpm : chart.bpm;
        clock.priority = priority;
        chart.clocks.push_back(clock);
    }

    // Then the statements themselves.
    std::vector<Tangent> tangents;
    for (const Call& call : calls) {
        const std::wstring fn = Lower(call.name);
                if (fn == L"createwindow" || fn == L"create_window" || fn == L"window") {
            continue;   // declarations were collected above
        }
        if (fn == L"bindwindow" || fn == L"bind_window") {
            continue;   // bindings were collected above, they carry no timeline
        }
        if (fn == L"createobject" || fn == L"create_object" || fn == L"object") {
            continue;   // objects were collected above, they carry no timeline yet
        }
        if (fn == L"createshape" || fn == L"create_shape" || fn == L"shape") {
            continue;   // shapes were collected above, they carry no timeline
        }
        if (call.reference >= 0 &&
            (fn == L"createclock" || fn == L"create_clock" || fn == L"tangent" ||
             fn == L"adjustclock" || fn == L"adjust" || fn == L"createwindow" ||
             fn == L"create_window" || fn == L"bindwindow" || fn == L"bind_window")) {
            error = AtCode(L"WM4005", call.line, L"<reference=N> 只能给排动作的语句用（movePosition / "
                                      L"controlSize / controlState / animateParameter）");
            return false;
        }
        if (call.hasTransform && call.reference >= 0) {
            error = AtCode(L"WM6009", call.line, L"<transform:(…)> 和 <reference=N> 只能二选一");
            return false;
        }
        if (!call.windows.empty() &&
            (fn == L"createclock" || fn == L"create_clock" || fn == L"tangent" ||
             fn == L"adjustclock" || fn == L"adjust")) {
            error = AtCode(L"WM4005", call.line, L"<window=(…)> 只能给排动作的语句用（movePosition / "
                                      L"controlSize / controlState），声明类语句不能用");
            return false;
        }
        if (fn == L"createclock" || fn == L"create_clock") {
            if (call.group != 0) {
                error = AtCode(L"WM1011", call.line, L"组标记只能加在 movePosition / controlSize 上");
                return false;
            }
            continue;
        }

        // tangent(group: N, mod: sine) only changes how an existing group plays,
        // so it is collected here and applied once every group is known.
        if (fn == L"tangent") {
            if (call.clockNumber != 0) {
                error = AtCode(L"WM6007", call.line, L"tangent 只能写在顶层，它调的是整组动作");
                return false;
            }
            if (call.group != 0) {
                error = AtCode(L"WM6007", call.line, L"tangent 自己不能再带 =[group:N]");
                return false;
            }

            int number = -1;
            bool hasNumber = false;
            bool hasMod = false;
            GroupCurve curve;

            for (const std::wstring& arg : SplitArgs(call.args)) {
                if (arg.empty()) {
                    continue;
                }
                std::wstring name;
                std::wstring value;
                if (!SplitNamed(arg, name, value)) {
                    error = AtCode(L"WM1006", call.line, L"tangent 的参数要写成 group: N, mod: easein");
                    return false;
                }
                if (name == L"group" || name == L"g" || name == L"number" || name == L"num") {
                    if (!ParseInteger(value, number) || number < 1 || number > 64) {
                        error = AtCode(L"WM6007", call.line, L"tangent 的 group 要是 1 到 64 的整数");
                        return false;
                    }
                    hasNumber = true;
                } else if (name == L"mod" || name == L"mode" || name == L"ease") {
                    std::wstring why;
                    if (!ResolveCurve(value, curve, why)) {
                        error = AtCode(L"WM6007", call.line, why);
                        return false;
                    }
                    hasMod = true;
                } else {
                    error = AtCode(L"WM1005", call.line, L"tangent 不支持参数 “" + name + L"”（目前只有 group / mod）");
                    return false;
                }
            }

            if (!hasNumber || !hasMod) {
                error = AtCode(L"WM1006", call.line, L"tangent 需要写成 tangent(group: N, mod: easein)");
                return false;
            }
            tangents.push_back(Tangent{ call.line, number, curve });
            continue;
        }

        Clock* clock = nullptr;
        if (!FindClock(chart, call.clockNumber, &clock)) {
            error = AtCode(L"WM8001", call.line, L"<clock=" + std::to_wstring(call.clockNumber) +
                                          L"> 指向的计时器还没用 createClock 定义");
            return false;
        }
        if (call.reference >= 0 && call.reference != kScreenRef) {
            if (call.reference != 0 && chart.WindowAt(call.reference) == nullptr) {
                error = AtCode(L"WM6009", call.line, L"<reference=" + std::to_wstring(call.reference) +
                                              L"> 的窗口还没有用 createWindow 声明");
                return false;
            }
            for (const int w : call.windows) {
                if (w == call.reference) {
                    error = AtCode(L"WM6009", call.line, L"<reference=N> 不能是这个语句自己动的窗口 " +
                                                  std::to_wstring(w));
                    return false;
                }
            }
            if (call.windows.empty() && call.reference == 0) {
                error = AtCode(L"WM6009", call.line, L"<reference=0> 不能指向默认的 0 号窗口（自己参考自己）");
                return false;
            }
        }

        // <transform:(A,B)>: both ends must name something that exists, and a
        // position statement must not read the frame of a window it moves itself.
        if (call.hasTransform) {
            if (fn == L"controlsize" || fn == L"size" || fn == L"controlstate" ||
                fn == L"state" || fn == L"adjustclock" || fn == L"adjust") {
                error = AtCode(L"WM3005", call.line, L"<transform:(…)> 只给位置轨迹用（movePosition / "
                                           L"animateParameter 改对象宽高时要大于 0（不超过 20000）");
                return false;
            }
            for (const CoordSystem& cs : { call.fromCoord, call.toCoord }) {
                if (cs.kind == CoordKind::Window) {
                    if (cs.index != 0 && chart.WindowAt(cs.index) == nullptr) {
                        error = AtCode(L"WM6008", call.line, L"<transform> 里的 " +
                                                      std::to_wstring(cs.index) +
                                                      L" 号窗口还没有用 createWindow 声明");
                        return false;
                    }
                    for (const int target : call.windows) {
                        if (target == cs.index) {
                            error = AtCode(L"WM6008", call.line,
                                           L"<transform> 不能拿这个语句自己动的窗口 " +
                                               std::to_wstring(target) + L" 当坐标原点");
                            return false;
                        }
                    }
                } else if (cs.kind == CoordKind::Object) {
                    if (chart.FindObject(cs.index) == nullptr) {
                        error = AtCode(L"WM6008", call.line, L"<transform> 里的对象 " +
                                                      std::to_wstring(cs.index) +
                                                  L" 还没有用 createObject 声明");
                        return false;
                    }
                }
            }
        }

        for (const int index : call.windows) {
            if (index == 0) {
                continue;   // 0 is the default window, no declaration needed
            }
            if (chart.WindowAt(index) == nullptr) {
                error = AtCode(L"WM4001", call.line, L"<window=(…)> 里的 " + std::to_wstring(index) +
                                              L" 号窗口还没有用 createWindow 声明");
                return false;
            }
        }

        std::vector<std::wstring> parts = SplitArgs(call.args);
        if (parts.size() == 1 && parts[0].empty()) {
            parts.clear();
        }

        if (fn == L"animateparameter" || fn == L"animate_parameter" || fn == L"animateparam") {
            // Two spellings share one implementation:
            //   animateParameter(0, 500, object: window(0), parameter: x, value: (0.2, 0.8))
            //   animateParameter(0, 500, object: clock(2), parameter: bpm, value: (120, 300))
            //   animateParameter(0, 500, x: (0.2, 0.8))     // shorthand, window 0 by default
            // Window values follow CoordUnits (x/y are the window centre), bpm is plain
            // beats per minute. Only the properties listed are animated; the rest of the
            // window state stays where the other statements put it.
            double t1 = 0.0;
            double t2 = 0.0;
            size_t positional = 0;

            bool hasObject = false;
            bool objectIsClock = false;
            bool objectIsShape = false;   // object: obj(N) — a display object
            int  objectShape = -1;
            std::vector<int> objectWindows;
            int  objectClock = -1;

            std::wstring paramName;   // x / y / width / height / bpm
            ParamPath paramPath;      // extended dot path, e.g. object.shape.radius
            bool   seen[5] = { false, false, false, false, false };   // 0 x, 1 y, 2 w, 3 h, 4 bpm
            NumberLiteral pairValue[5][2];

            bool   hasValue = false;
            NumberLiteral valueFrom;
            NumberLiteral valueTo;
            // The raw text between the parentheses, kept for parameters whose
            // value is not a number pair (`object.shape` reads two shape states).
            std::wstring valueText;
            bool   hasValueRaw = false;
            bool   valueNumeric = false;
            bool   hasFrom = false;
            bool   hasTo = false;
            NumberLiteral fromOnly;
            NumberLiteral toOnly;

            bool hasWindowTarget = false;
            std::vector<int> windowTargets;
            bool hasClockTarget = false;
            int  clockTarget = -1;
            // Optional `type:` on a shape blend: which morph algorithm to use.
            bool hasMorphType = false;
            shapemorph::Method morphMethod = shapemorph::Method::Auto;

            auto SlotOf = [](const std::wstring& n) -> int {
                if (n == L"x" || n == L"left") { return 0; }
                if (n == L"y" || n == L"top") { return 1; }
                if (n == L"width" || n == L"w") { return 2; }
                if (n == L"height" || n == L"h") { return 3; }
                if (n == L"bpm" || n == L"speed") { return 4; }
                return -1;
            };

            for (const std::wstring& arg : parts) {
                std::wstring name;
                std::wstring value;
                if (!SplitNamed(arg, name, value)) {
                    double n = 0.0;
                    if (!TimeValue(arg, n)) {
                        error = AtCode(L"WM2001", call.line, L"“" + arg + L"” 不是时间（可用 ms / s / m / bt）");
                        return false;
                    }
                    if (positional == 0) {
                        t1 = n;
                    } else if (positional == 1) {
                        t2 = n;
                    } else {
                        error = AtCode(L"WM1006", call.line, L"animateParameter 前两个参数是时间，之后要写成 "
                                                      L"object: window(0), parameter: x, value: (from, to)");
                        return false;
                    }
                    ++positional;
                    continue;
                }

                std::wstring lowerName = Lower(name);

                if (lowerName == L"object" || lowerName == L"obj") {
                    if (hasObject) {
                        error = AtCode(L"WM7002", call.line, L"animateParameter 的 object 只能写一次");
                        return false;
                    }
                    std::wstring kind;
                    std::wstring inner;
                    ParamTargetKind bracketKind = ParamTargetKind::None;
                    int bracketIndex = -1;
                    bool bracketHasIndex = false;
                    std::wstring bracketBare;
                    if (ParseIndexedName(value, bracketKind, bracketIndex, bracketHasIndex,
                                         bracketBare) &&
                        bracketHasIndex) {
                        if (bracketKind == ParamTargetKind::Window) {
                            objectWindows.push_back(bracketIndex);
                            objectIsClock = false;
                            objectIsShape = false;
                        } else if (bracketKind == ParamTargetKind::Object) {
                            objectShape = bracketIndex;
                            objectIsClock = false;
                            objectIsShape = true;
                        } else {
                            objectClock = bracketIndex;
                            objectIsClock = true;
                            objectIsShape = false;
                        }
                        hasObject = true;
                        continue;
                    }
                    if (value.size() < 3 || value.back() != L')' ||
                        value.find(L'(') == std::wstring::npos) {
                        error = AtCode(L"WM1006", call.line, L"animateParameter 的 object 要写成 object: obj(N)"
                                                      L"window(0) / clock(2) / obj(3)");
                        return false;
                    }
                    const size_t lp = value.find(L'(');
                    kind = Lower(value.substr(0, lp));
                    Trim(kind);
                    inner = value.substr(lp + 1, value.size() - lp - 2);
                    if (kind == L"window" || kind == L"windows" || kind == L"win") {
                        for (const std::wstring& piece : SplitArgs(inner)) {
                            if (piece.empty()) {
                                continue;
                            }
                            int index = 0;
                            if (!ParseInteger(piece, index) || index < 0 || index > 255) {
                                error = AtCode(L"WM3004", call.line, L"animateParameter 的 object 里窗口编号"
                                                              L"要是 0 到 255 的整数");
                                return false;
                            }
                            objectWindows.push_back(index);
                        }
                        if (objectWindows.empty()) {
                            error = AtCode(L"WM7004", call.line, L"animateParameter 的 object 里至少要写一个窗口编号");
                            return false;
                        }
                        objectIsClock = false;
                    } else if (kind == L"obj" || kind == L"object" || kind == L"shape") {
                        if (!ParseInteger(inner, objectShape) || objectShape < 0 ||
                            objectShape > 65535) {
                            error = AtCode(L"WM7004", call.line, L"animateParameter 的 object 里对象编号"
                                                          L"要在 0 到 65535 之间");
                            return false;
                        }
                        objectIsClock = false;
                        objectIsShape = true;
                    } else if (kind == L"clock" || kind == L"c" || kind == L"timer" || kind == L"t") {
                        if (!ParseInteger(inner, objectClock) || objectClock < 0 || objectClock > 64) {
                            error = AtCode(L"WM3004", call.line, L"animateParameter 的 object 里计时器编号要在 0 到 64 之间");
                            return false;
                        }
                        objectIsClock = true;
                    } else {
                        error = AtCode(L"WM7004", call.line, L"animateParameter 的 object 只能是 obj(N)"
                                                      L"window(…) / clock(…) / obj(…)");
                        return false;
                    }
                    hasObject = true;
                    continue;
                }

                if (lowerName == L"parameter" || lowerName == L"param" || lowerName == L"prop") {
                    if (!paramName.empty()) {
                        error = AtCode(L"WM7002", call.line, L"animateParameter 的 parameter 只能写一次");
                        return false;
                    }
                    std::wstring key = Lower(value);
                    Trim(key);
                    ParamPath path;
                    if (!ParseParamPath(key, path)) {
                        error = AtCode(L"WM7001", call.line, L"animateParameter 的 parameter 不认识 “" +
                                                      value + L"”（可用 x / y / width / height / "
                                                      L"bpm，或 object.scale / object.shape.radius "
                                                      L"/ window[0].x 这样的点路径）");
                        return false;
                    }
                    if (!path.extended) {
                        const int slot = SlotOf(path.prop);
                        if (slot < 0) {
                            error = AtCode(L"WM7001", call.line, L"animateParameter 的 parameter 只能是 "
                                                          L"x / y / width / height / bpm");
                            return false;
                        }
                        paramName = path.prop;
                    } else {
                        paramName = path.prop;
                    }
                    paramPath = path;
                    continue;
                }

                if (lowerName == L"type" || lowerName == L"method") {
                    if (hasMorphType) {
                        error = AtCode(L"WM7002", call.line, L"animateParameter 的 type 只能写一次");
                        return false;
                    }
                    if (!shapemorph::ParseMethod(UnquoteText(value), morphMethod)) {
                        error = AtCode(L"WM1007", call.line, L"animateParameter 的 type 只能是 align（linear）/ "
                                                      L"field（sdf）/ auto");
                        return false;
                    }
                    hasMorphType = true;
                    continue;
                }

                if (lowerName == L"value") {
                    if (hasValue || hasValueRaw) {
                        error = AtCode(L"WM7002", call.line, L"animateParameter 的 value 只能写一次");
                        return false;
                    }
                    if (value.size() < 2 || value.front() != L'(' || value.back() != L')') {
                        error = AtCode(L"WM1006", call.line, L"animateParameter 的 value 要写成 (初值, 末值)");
                        return false;
                    }
                    valueText = value.substr(1, value.size() - 2);
                    hasValueRaw = true;
                    // The numeric reading serves the scalar parameters. object.shape
                    // takes the very same text as two shape states, so failing to
                    // read it as two numbers is not an error until we know which
                    // parameter this statement targets.
                    valueNumeric = true;
                    std::vector<NumberLiteral> nums;
                    for (const std::wstring& piece : SplitArgs(valueText)) {
                        if (piece.empty()) {
                            continue;
                        }
                        NumberLiteral n;
                        if (!ParseLiteral(piece, n)) {
                            valueNumeric = false;
                            break;
                        }
                        nums.push_back(n);
                    }
                    if (valueNumeric && nums.size() == 2) {
                        valueFrom = nums[0];
                        valueTo = nums[1];
                        hasValue = true;
                    } else {
                        valueNumeric = false;
                    }
                    continue;
                }

                if (lowerName == L"from" || lowerName == L"to") {
                    NumberLiteral n;
                    if (!ParseLiteral(value, n)) {
                        error = AtCode(L"WM3002", call.line, L"animateParameter 的 " + name + L" 不是数字，或单位不对");
                        return false;
                    }
                    if (lowerName == L"from") {
                        fromOnly = n;
                        hasFrom = true;
                    } else {
                        toOnly = n;
                        hasTo = true;
                    }
                    continue;
                }

                if (lowerName == L"window" || lowerName == L"windows" || lowerName == L"win") {
                    if (hasWindowTarget) {
                        error = AtCode(L"WM7002", call.line, L"animateParameter 的 window 只能写一次");
                        return false;
                    }
                    if (value.size() < 2 || value.front() != L'(' || value.back() != L')') {
                        error = AtCode(L"WM1006", call.line, L"animateParameter 的 window 要写成 (1, 2)");
                        return false;
                    }
                    hasWindowTarget = true;
                    for (const std::wstring& piece : SplitArgs(value.substr(1, value.size() - 2))) {
                        if (piece.empty()) {
                            continue;
                        }
                        int index = 0;
                        if (!ParseInteger(piece, index) || index < 0 || index > 255) {
                            error = AtCode(L"WM3004", call.line,
                                           L"animateParameter 的 window 里每一项都要是 0 到 255 的整数");
                            return false;
                        }
                        windowTargets.push_back(index);
                    }
                    if (windowTargets.empty()) {
                        error = AtCode(L"WM7009", call.line, L"animateParameter 的 window 里至少要写一个编号");
                        return false;
                    }
                    continue;
                }
                if (lowerName == L"clock" || lowerName == L"c" || lowerName == L"timer" ||
                    lowerName == L"t") {
                    if (hasClockTarget) {
                        error = AtCode(L"WM7002", call.line, L"animateParameter 的 clock 只能写一次");
                        return false;
                    }
                    if (!ParseInteger(value, clockTarget) || clockTarget < 0 || clockTarget > 64) {
                        error = AtCode(L"WM3004", call.line, L"animateParameter 的 clock 要在 0 到 64 之间");
                        return false;
                    }
                    hasClockTarget = true;
                    continue;
                }

                if (value.size() < 2 || value.front() != L'(' || value.back() != L')') {
                    error = AtCode(L"WM7002", call.line, L"animateParameter 的 " + name + L" 只能写一次");
                    return false;
                }

                const int slot = SlotOf(lowerName);
                if (slot < 0) {
                    error = AtCode(L"WM1005", call.line, L"animateParameter 不支持参数 “" + name +
                                                  L"”（可用 x / y / width / height / bpm）");
                    return false;
                }
                if (seen[slot]) {
                    error = AtCode(L"WM7002", call.line, L"animateParameter 的 " + name + L" 只能写一次");
                    return false;
                }
                std::vector<NumberLiteral> nums;
                for (const std::wstring& piece : SplitArgs(value.substr(1, value.size() - 2))) {
                    if (piece.empty()) {
                        continue;
                    }
                    NumberLiteral n;
                    if (!ParseLiteral(piece, n)) {
                        error = AtCode(L"WM3002", call.line, L"animateParameter 的 " + name +
                                                      L" 里有不是数字的 “" + piece + L"”，或单位不对");
                        return false;
                    }
                    nums.push_back(n);
                }
                if (nums.size() != 2) {
                    error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + name +
                                                  L" 要写成 (初值, 末值) 两个数");
                    return false;
                }
                pairValue[slot][0] = nums[0];
                pairValue[slot][1] = nums[1];
                seen[slot] = true;
            }

            if (positional < 2) {
                error = AtCode(L"WM2002", call.line, L"animateParameter 的结束时间必须大于开始时间");


                return false;
            }

            const double startMs = t1 * timeScale;
            const double endMs = t2 * timeScale;
            if (endMs <= startMs) {
                error = AtCode(L"WM2002", call.line, L"animateParameter 的结束时间必须大于开始时间");
                return false;
            }

            if (hasWindowTarget && hasClockTarget) {
                error = AtCode(L"WM7003", call.line, L"animateParameter 的 window 和 clock 只能二选一");
                return false;
            }
            if (hasObject && (hasWindowTarget || hasClockTarget)) {
                error = AtCode(L"WM7003", call.line, L"animateParameter 的 object 和 window / clock 只能写一种");
                return false;
            }
            if (!paramName.empty()) {
                const int slot = SlotOf(paramName);
                for (int other = 0; other < 5; ++other) {
                    if (other != slot && seen[other]) {
                        error = AtCode(L"WM7003", call.line, L"animateParameter 的 parameter 和 x: / y: / … "
                                                      L"只能写一种");
                        return false;
                    }
                }
            }

            // Target: an explicit path (`window[0].x`, `object[1].x`) wins,
            // then object(...), then window/clock, then the <window=(…)> scope
            // in front of the line, then the main window (index 0).
            bool targetIsClock = false;
            std::vector<int> targets;
            if (paramPath.valid && paramPath.hasTarget) {
                if (paramPath.kind == ParamTargetKind::Window) {
                    if (hasObject || hasClockTarget) {
                        error = AtCode(L"WM7002", call.line, L"animateParameter 的 parameter 已经写了"
                                                      L"窗口编号，不能再写 object / clock");
                        return false;
                    }
                    targets.push_back(paramPath.index);
                    hasWindowTarget = true;
                } else if (paramPath.kind == ParamTargetKind::Object) {
                    if (hasWindowTarget || hasClockTarget) {
                        error = AtCode(L"WM7002", call.line, L"animateParameter 的 parameter 已经写了"
                                                      L"对象编号，不能再写 window / clock");
                        return false;
                    }
                    objectShape = paramPath.index;
                    objectIsClock = false;
                    objectIsShape = true;
                    hasObject = true;
                } else if (paramPath.kind == ParamTargetKind::Clock) {
                    if (hasObject || hasWindowTarget) {
                        error = AtCode(L"WM7002", call.line, L"animateParameter 的 parameter 已经写了"
                                                      L"计时器编号，不能再写 object / window");
                        return false;
                    }
                    clockTarget = paramPath.index;
                    hasClockTarget = true;
                    targetIsClock = true;
                }
            }
            if (paramPath.valid && !paramPath.hasTarget &&
                paramPath.kind == ParamTargetKind::Object && !hasObject) {
                error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + paramPath.prop +
                                              L" 要先用 object: object[N] / obj(N) 指定对象");
                return false;
            }
            if (hasObject) {
                targetIsClock = objectIsClock;
                if (objectIsClock) {
                    clockTarget = objectClock;
                } else {
                    targets = objectWindows;
                }
            } else if (hasClockTarget) {
                targetIsClock = true;
            } else {
                targets = hasWindowTarget ? windowTargets : call.windows;
                if (targets.empty()) {
                    targets.push_back(0);
                }
            }

            // Extended dot paths: object.scale / object.shape.radius / …
            if (paramPath.extended) {
                if (targetIsClock) {
                    error = AtCode(L"WM7007", call.line, L"animateParameter 指向计时器时只能改 bpm");
                    return false;
                }
                if (!hasObject || (!objectIsShape && !objectWindows.empty())) {
                    error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + paramPath.prop +
                                                  L" 要用 object: object[N] / obj(N) 指定一个对象");
                    return false;
                }
                const ChartObject* obj = chart.FindObject(objectShape);
                if (obj == nullptr) {
                    error = AtCode(L"WM5001", call.line, L"animateParameter 指向的对象 " +
                                                  std::to_wstring(objectShape) +
                                                  L" 还没有用 createObject 声明");
                    return false;
                }
                ObjectParamProp prop = ObjectParamProp::X;
                bool percent = false;
                double from = 0.0;
                double to = 0.0;
                std::wstring genParam;   // ShapeGen only
                int stateA = -1;         // ShapeGroup only: index into chart.shapeStates
                int stateB = -1;
                std::shared_ptr<shapemorph::FieldCache> stateCache;
                const std::wstring& p = paramPath.prop;

                if (p == L"shape") {
                    // parameter: object.shape, value: (identity, cross) — the whole
                    // outline morphs. Each end names a shape: `identity` is the
                    // object's own, `shape[N]` another createShape, and a bare type
                    // like `star(points: 7)` an inline one that inherits whatever it
                    // does not spell out.
                    if (obj->shapeIndex < 0) {
                        error = AtCode(L"WM7008", call.line, L"animateParameter 的 object.shape 只对带 "
                                                      L"createShape 的对象有效");
                        return false;
                    }
                    const ChartShape* base = chart.FindShape(obj->shapeIndex);
                    if (base == nullptr) {
                        error = AtCode(L"WM5004", call.line, L"对象 " + std::to_wstring(objectShape) +
                                                      L" 的形状 " + std::to_wstring(obj->shapeIndex) +
                                                      L" 还没有声明");
                        return false;
                    }
                    if (!hasValueRaw) {
                        error = AtCode(L"WM7008", call.line, L"animateParameter 的 object.shape 要给两端形状，"
                                                      L"写 value: (identity, cross)");
                        return false;
                    }
                    int users = 0;
                    for (const ChartObject& other : chart.objects) {
                        if (other.shapeIndex == obj->shapeIndex) {
                            ++users;
                        }
                    }
                    if (users > 1) {
                        error = AtCode(L"WM7008", call.line, L"形状 " +
                                                      std::to_wstring(obj->shapeIndex) + L" 被 " +
                                                      std::to_wstring(users) +
                                                      L" 个对象共用，变形轨道是按形状存的，不能"
                                                      L"各变各的；给这个对象单独写一份 createShape");
                        return false;
                    }
                    const std::vector<std::wstring> ends = SplitArgs(valueText);
                    if (ends.size() != 2) {
                        error = AtCode(L"WM7008", call.line, L"animateParameter 的 object.shape 的 value "
                                                      L"要写成 (起点形状, 终点形状)");
                        return false;
                    }
                    ChartShape shapeA;
                    ChartShape shapeB;
                    if (!ResolveShapeState(chart, *clock, objectShape, *base, startMs, ends[0], shapeA,
                                           call.line, error) ||
                        !ResolveShapeState(chart, *clock, objectShape, *base, startMs, ends[1],
                                           shapeB, call.line, error)) {
                        return false;
                    }
                    const bool sameOutline = shapeA.path.size() == shapeB.path.size() && [&] {
                        for (size_t i = 0; i < shapeA.path.size(); ++i) {
                            if (shapeA.path[i].cmd != shapeB.path[i].cmd) {
                                return false;
                            }
                            for (int k = 0; k < 3; ++k) {
                                if (std::fabs(shapeA.path[i].p[k].x - shapeB.path[i].p[k].x) > 1e-12 ||
                                    std::fabs(shapeA.path[i].p[k].y - shapeB.path[i].p[k].y) > 1e-12) {
                                    return false;
                                }
                            }
                        }
                        return true;
                    }();
                    if (sameOutline) {
                        error = AtCode(L"WM7008", call.line, L"animateParameter 的 object.shape 两端是同一个"
                                                      L"形状，没什么可变的");
                        return false;
                    }
                    stateA = static_cast<int>(chart.shapeStates.size());
                    chart.shapeStates.push_back(shapeA);
                    stateB = static_cast<int>(chart.shapeStates.size());
                    chart.shapeStates.push_back(shapeB);
                    stateCache = std::make_shared<shapemorph::FieldCache>();
                    prop = ObjectParamProp::ShapeGroup;
                } else {
                NumberLiteral fromLit;
                NumberLiteral toLit;
                bool fromIdentity = false;   // x / y / width / height accept identity
                bool toIdentity = false;
                if (hasValue) {
                    fromLit = valueFrom;
                    toLit = valueTo;
                } else if (hasFrom && hasTo) {
                    fromLit = fromOnly;
                    toLit = toOnly;
                } else if (hasValueRaw) {
                    // `identity` may stand in for either end of the pair.
                    const std::vector<std::wstring> ends = SplitArgs(valueText);
                    bool ok = (ends.size() == 2);
                    for (size_t e = 0; ok && e < ends.size(); ++e) {
                        bool& ident = (e == 0) ? fromIdentity : toIdentity;
                        NumberLiteral& lit = (e == 0) ? fromLit : toLit;
                        if (IsIdentityWord(ends[e])) {
                            ident = true;
                            continue;
                        }
                        if (!ParseLiteral(ends[e], lit)) {
                            ok = false;
                        }
                    }
                    if (!ok) {
                        error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + paramPath.prop +
                                                      L" 要给初末值，写 value: (from, to)");
                        return false;
                    }
                } else {
                    error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + paramPath.prop +
                                                  L" 要给初末值，写 value: (from, to)");
                    return false;
                }
                if (fromIdentity || toIdentity) {
                    error = AtCode(L"WM7008", call.line, L"animateParameter 的 " + p +
                                                  L" 不能用 identity（只有位置 / 尺寸 / "
                                                  L"object.shape 可以）");
                    return false;
                }
                if (p == L"scale" || p == L"zoom" || p == L"size") {
                    if (fromLit.unit != InlineUnit::Chart || toLit.unit != InlineUnit::Chart) {
                        error = AtCode(L"WM3002", call.line, L"animateParameter 的 " + p + L" 不能带单位");
                        return false;
                    }
                    from = fromLit.value;
                    to = toLit.value;
                    if (from < 0.0 || to < 0.0 || from > 1000.0 || to > 1000.0) {
                        error = AtCode(L"WM3005", call.line, L"animateParameter 的 scale 要在 0 到 1000 之间");
                        return false;
                    }
                    prop = ObjectParamProp::Scale;
                } else if (p == L"degree" || p == L"angle" || p == L"rotate" ||
                           p == L"rotation") {
                    if (fromLit.unit != InlineUnit::Chart || toLit.unit != InlineUnit::Chart) {
                        error = AtCode(L"WM3002", call.line, L"animateParameter 的 " + p + L" 不能带单位");
                        return false;
                    }
                    from = fromLit.value;
                    to = toLit.value;
                    if (std::fabs(from) > 100000.0 || std::fabs(to) > 100000.0) {
                        error = AtCode(L"WM3003", call.line, L"animateParameter 的角度超出允许范围");
                        return false;
                    }
                    prop = ObjectParamProp::Degree;
                } else if (p == L"transparent" || p == L"transparency" || p == L"opacity") {
                    if (fromLit.unit != InlineUnit::Chart || toLit.unit != InlineUnit::Chart) {
                        error = AtCode(L"WM3002", call.line, L"animateParameter 的 " + p + L" 不能带单位");
                        return false;
                    }
                    from = fromLit.value;
                    to = toLit.value;
                    if (from < 0.0 || from > 1.0 || to < 0.0 || to > 1.0) {
                        error = AtCode(L"WM3005", call.line, L"animateParameter 的 transparent 要在 0 到 1 之间");
                        return false;
                    }
                    if (p == L"opacity") {
                        from = 1.0 - from;
                        to = 1.0 - to;
                    }
                    prop = ObjectParamProp::Transparent;
                } else if (p == L"shape.width" || p == L"shape.w" ||
                           p == L"shape.height" || p == L"shape.h") {
                    const bool isWidth = (p == L"shape.width" || p == L"shape.w");
                    const bool view = !obj->freeSpace;
                    if (view) {
                        const bool defaultPercent =
                            isWidth ? obj->wPercent : obj->hPercent;
                        bool fromPercent = defaultPercent;
                        bool toPercent = defaultPercent;
                        if (!ViewLiteral(fromLit, defaultPercent, from, fromPercent) ||
                            !ViewLiteral(toLit, defaultPercent, to, toPercent) ||
                            fromPercent != toPercent) {
                            error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + p +
                                                          L" 在 space:view 对象上要用同一种单位"
                                                          L"（pt 与 px 不能互插）");
                            return false;
                        }
                        percent = fromPercent;
                    } else {
                        if (!CoordLiteral(fromLit, isWidth, from) ||
                            !CoordLiteral(toLit, isWidth, to)) {
                            error = AtCode(L"WM3002", call.line, L"animateParameter 的 " + p +
                                                          L" 单位不对（可用 px / pt）");
                            return false;
                        }
                        percent = chart.coords == CoordUnits::Percent;
                    }
                    if (from <= 0.0 || to <= 0.0 || from > 20000.0 || to > 20000.0) {
                        error = AtCode(L"WM3005", call.line, L"animateParameter 的 " + p +
                                                      L" 要大于 0（不超过 20000）");
                        return false;
                    }
                    prop = isWidth ? ObjectParamProp::ShapeWidth
                                   : ObjectParamProp::ShapeHeight;
                } else if (p == L"shape.radius" || p == L"shape.corner" ||
                           p == L"shape.r") {
                    bool fromPercent = obj->shapeRadiusPercent;
                    bool toPercent = obj->shapeRadiusPercent;
                    if (!ParseShapeRadiusLiteral(fromLit, fromPercent, from, fromPercent) ||
                        !ParseShapeRadiusLiteral(toLit, obj->shapeRadiusPercent, to,
                                                 toPercent) ||
                        fromPercent != toPercent) {
                        error = AtCode(L"WM3002", call.line, L"animateParameter 的 shape.radius "
                                                      L"单位不对（可用 px / pt），且初末单位要一致");
                        return false;
                    }
                    if (from < 0.0 || to < 0.0 || from > 20000.0 || to > 20000.0) {
                        error = AtCode(L"WM3003", call.line, L"animateParameter 的 shape.radius 超出允许范围");
                        return false;
                    }
                    percent = fromPercent;
                    prop = ObjectParamProp::ShapeRadius;
                } else if (p.size() > 6 && p.compare(0, 6, L"shape.") == 0) {
                    // A parameter of the shape's generator: shape.inner, shape.points…
                    // The compiler never learns what `inner` means; it only knows the
                    // generator was asked for a number, and bakes the curve it returns.
                    const std::wstring genKey = p.substr(6);
                    ChartShape* shape =
                        (obj->shapeIndex >= 0) ? chart.FindShape(obj->shapeIndex) : nullptr;
                    if (obj->shapeKind != ObjectShapeKind::Path || shape == nullptr ||
                        shape->generator.empty()) {
                        error = AtCode(L"WM7008", call.line, L"animateParameter 的 " + p +
                                                      L" 只对生成函数形状（star / ngon / …）有效；"
                                                      L"path 与 points 的顶点不能插值，"
                                                      L"整体变形用 parameter: object.shape");
                        return false;
                    }
                    if (hasMorphType) {
                        error = AtCode(L"WM5004", call.line, L"animateParameter 的 type 只用于 "
                                                      L"parameter: object.shape（整形状变形）");
                        return false;
                    }
                    int users = 0;
                    for (const ChartObject& other : chart.objects) {
                        if (other.shapeIndex == obj->shapeIndex) {
                            ++users;
                        }
                    }
                    if (users > 1) {
                        error = AtCode(L"WM7008", call.line, L"形状 " +
                                                      std::to_wstring(obj->shapeIndex) + L" 被 " +
                                                      std::to_wstring(users) +
                                                      L" 个对象共用，animateParameter 不能只改一个；"
                                                      L"给这个对象单独写一份 createShape");
                        return false;
                    }
                    if (fromLit.unit != InlineUnit::Chart || toLit.unit != InlineUnit::Chart) {
                        error = AtCode(L"WM3002", call.line, L"animateParameter 的 " + p + L" 不能带单位");
                        return false;
                    }
                    from = fromLit.value;
                    to = toLit.value;
                    // The generator is the authority on its own parameters: a value
                    // it rejects is a typo, and a name it never reads is a typo too.
                    std::vector<platform::PathOp> base;
                    std::vector<platform::PathOp> probe;
                    std::wstring why;
                    if (!ShapeOutlineAt(*shape, {}, base, why)) {
                        error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + p +
                                                      L" 无从校验：" + why);
                        return false;
                    }
                    if (!ShapeOutlineAt(*shape, {{genKey, from}}, probe, why)) {
                        error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + p +
                                                      L" 起点不对：" + why);
                        return false;
                    }
                    const bool fromMoved = (probe.size() != base.size()) || [&] {
                        for (size_t i = 0; i < probe.size(); ++i) {
                            if (probe[i].cmd != base[i].cmd) {
                                return true;
                            }
                            for (int k = 0; k < 3; ++k) {
                                if (std::fabs(probe[i].p[k].x - base[i].p[k].x) > 1e-12 ||
                                    std::fabs(probe[i].p[k].y - base[i].p[k].y) > 1e-12) {
                                    return true;
                                }
                            }
                        }
                        return false;
                    }();
                    if (!ShapeOutlineAt(*shape, {{genKey, to}}, probe, why)) {
                        error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + p +
                                                      L" 终点不对：" + why);
                        return false;
                    }
                    const bool toMoved = (probe.size() != base.size()) || [&] {
                        for (size_t i = 0; i < probe.size(); ++i) {
                            if (probe[i].cmd != base[i].cmd) {
                                return true;
                            }
                            for (int k = 0; k < 3; ++k) {
                                if (std::fabs(probe[i].p[k].x - base[i].p[k].x) > 1e-12 ||
                                    std::fabs(probe[i].p[k].y - base[i].p[k].y) > 1e-12) {
                                    return true;
                                }
                            }
                        }
                        return false;
                    }();
                    if (!fromMoved && !toMoved) {
                        error = AtCode(L"WM7008", call.line, L"animateParameter 的生成函数 " +
                                                      shape->generator + L" 没用到参数 “" +
                                                      genKey + L"”（参数名写错了？）");
                        return false;
                    }
                    percent = false;
                    genParam = genKey;
                    prop = ObjectParamProp::ShapeGen;
                } else if (p == L"color" || p == L"colour" || p == L"textcolor" ||
                           p == L"shape.kind" || p == L"shape.type") {
                    error = AtCode(L"WM7005", call.line, L"animateParameter 不能插值 " + p +
                                                  L"（资源编号 / 枚举不是连续数值）");
                    return false;
                } else {
                    error = AtCode(L"WM5004", call.line, L"animateParameter 不认识对象参数 “" + p +
                                                  L"”（可用 x / y / width / height / scale / "
                                                  L"degree / transparent / shape（整形状）/ "
                                                  L"shape.width / shape.height / shape.radius）");
                    return false;
                }
                }

                if ((prop == ObjectParamProp::ShapeWidth ||
                     prop == ObjectParamProp::ShapeHeight ||
                     prop == ObjectParamProp::ShapeRadius) &&
                    obj->shapeKind == ObjectShapeKind::None) {
                    error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + p +
                                                  L" 只对带 shape 的对象有效");
                    return false;
                }
                if ((prop == ObjectParamProp::ShapeWidth ||
                     prop == ObjectParamProp::ShapeHeight) &&
                    obj->shapeKind == ObjectShapeKind::Round) {
                    error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + p +
                                                  L" 只对 rectangle / rounded 有效；round 用 shape.radius");
                    return false;
                }
                if (prop == ObjectParamProp::ShapeRadius &&
                    obj->shapeKind == ObjectShapeKind::Rectangle) {
                    error = AtCode(L"WM7005", call.line, L"animateParameter 的 shape.radius "
                                                  L"只对 round / rounded 有效");
                    return false;
                }

                ObjectParamSegment seg{};
                seg.line = call.line;
                seg.startMs = startMs;
                seg.endMs = endMs;
                seg.group = call.group;
                seg.operation = call.tag.operation;
                seg.object = objectShape;
                seg.prop = prop;
                seg.genParam = genParam;
                seg.from = from;
                seg.to = to;
                seg.percent = percent;
                seg.stateA = stateA;
                seg.stateB = stateB;
                if (prop == ObjectParamProp::ShapeGroup) {
                    seg.method = hasMorphType ? morphMethod : shapemorph::Method::Auto;
                    seg.cache = stateCache;
                }
                clock->objParams.push_back(seg);
                continue;
            }

            // Which properties to animate.
            std::vector<int> slots;
            if (!paramName.empty()) {
                slots.push_back(SlotOf(paramName));
            } else {
                for (int slot = 0; slot < 5; ++slot) {
                    if (seen[slot]) {
                        slots.push_back(slot);
                    }
                }
            }
            if (slots.empty()) {
                error = AtCode(L"WM7009", call.line, L"animateParameter 至少要改一个参数"
                                              L"（x / y / width / height / bpm）");
                return false;
            }

            if (targetIsClock) {
                for (const int slot : slots) {
                    if (slot != 4) {
                        error = AtCode(L"WM7007", call.line, L"animateParameter 指向计时器时只能改 bpm");
                        return false;
                    }
                }
                if (!hasObject && !hasClockTarget) {
                    error = AtCode(L"WM7007", call.line, L"animateParameter 改 bpm 要写 object: clock(N)");
                    return false;
                }
                if (call.clockNumber != 0) {
                    error = AtCode(L"WM1011", call.line, L"animateParameter 改 bpm 只能写在顶层，不能挂在 <clock=N> 上");
                    return false;
                }
                if (clockTarget == 0) {
                    error = AtCode(L"WM7007", call.line, L"0 是主计时器，它的参数是基准，不能用 animateParameter 改");
                    return false;
                }

                double fromBpm = 0.0;
                double toBpm = 0.0;
                auto PlainBpm = [&](const NumberLiteral& lit) -> bool {
                    return lit.unit == InlineUnit::Chart;
                };
                if (seen[4]) {
                    if (!PlainBpm(pairValue[4][0]) || !PlainBpm(pairValue[4][1])) {
                        error = AtCode(L"WM3002", call.line, L"animateParameter 的 bpm 不能带单位");
                        return false;
                    }
                    fromBpm = pairValue[4][0].value;
                    toBpm = pairValue[4][1].value;
                } else if (hasValue) {
                    if (!PlainBpm(valueFrom) || !PlainBpm(valueTo)) {
                        error = AtCode(L"WM3002", call.line, L"animateParameter 的 bpm 不能带单位");
                        return false;
                    }
                    fromBpm = valueFrom.value;
                    toBpm = valueTo.value;
                } else if (hasFrom && hasTo) {
                    if (!PlainBpm(fromOnly) || !PlainBpm(toOnly)) {
                        error = AtCode(L"WM3002", call.line, L"animateParameter 的 bpm 不能带单位");
                        return false;
                    }
                    fromBpm = fromOnly.value;
                    toBpm = toOnly.value;
                } else {
                    error = AtCode(L"WM7007", call.line, L"animateParameter 改 bpm 要给初末值，写 value: (from, to)");
                    return false;
                }
                if (fromBpm <= 0.0 || fromBpm > 1000.0 || toBpm <= 0.0 || toBpm > 1000.0) {
                    error = AtCode(L"WM3005", call.line, L"animateParameter 的 bpm 要在 0 到 1000 之间");
                    return false;
                }
                Clock* target = nullptr;
                if (!FindClock(chart, clockTarget, &target)) {
                    error = AtCode(L"WM8001", call.line, L"animateParameter 指向的计时器 " +
                                                  std::to_wstring(clockTarget) +
                                                  L" 还没用 createClock 定义");
                    return false;
                }
                ParamSegment seg{};
                seg.line = call.line;
                seg.startMs = startMs;
                seg.endMs = endMs;
                seg.from = fromBpm;
                seg.to = toBpm;
                for (const ParamSegment& existing : target->params) {
                    if (seg.startMs < existing.endMs && seg.endMs > existing.startMs) {
                        error = AtCode(L"WM7006", call.line, L"animateParameter 对同一个计时器的时间段重叠了");
                        return false;
                    }
                }
                target->params.push_back(seg);
                continue;
            }

            if (objectIsShape) {
                // animateParameter(object: obj(3)): the object's own geometry.
                // Values stay in the declaration's units (percent stays percent),
                // so there is no toX/toY conversion here.
                // A pair's systems are the whole point of a pair: they are read here just as
                // they are for a window path, so an object side may name a system (or
                // inherit the block's) and the numbers are read there.
                const bool objTransform = call.hasTransform;
                for (const int slot : slots) {
                    if (slot == 4) {
                        error = AtCode(L"WM7007", call.line, L"animateParameter 指向对象时不支持 bpm");
                        return false;
                    }
                    if (slot >= 2 && (objTransform || call.reference >= 0)) {
                        error = AtCode(L"WM6009", call.line, L"<transform> / <reference> 只影响 x、y，"
                                                  L"宽高跟坐标系无关，直接用像素或百分比");
                        return false;
                    }
                }
                const ChartObject* shape = chart.FindObject(objectShape);
                if (shape == nullptr) {
                    error = AtCode(L"WM5001", call.line, L"animateParameter 指向的对象 " +
                                                  std::to_wstring(objectShape) +
                                                  L" 还没有用 createObject 声明");
                    return false;
                }
                // A pair crosses systems by construction, so it does not need the object to
                // declare one for itself: the conversion is what the pair is for.
                if ((objTransform || call.reference >= 0) && !shape->freeSpace &&
                    call.transform < 0) {
                    error = AtCode(L"WM6003", call.line, L"操作组 " + std::to_wstring(call.group) +
                                                  L" 用的是显示窗口的客户区坐标；先在 createObject 里 "
                                                  L"用 <reference> 或 <transform> 选好坐标系");
                    return false;
                }
                if (objTransform) {
                    for (const CoordSystem& cs : { call.fromCoord, call.toCoord }) {
                        if (cs.kind == CoordKind::Window && cs.index != 0 &&
                            chart.WindowAt(cs.index) == nullptr) {
                            error = AtCode(L"WM6008", call.line, L"<transform> 里的窗口 " +
                                                          std::to_wstring(cs.index) +
                                                          L" 还没有用 createWindow 声明");
                            return false;
                        }
                        if (cs.kind == CoordKind::Object &&
                            chart.FindObject(cs.index) == nullptr) {
                            error = AtCode(L"WM6008", call.line, L"<transform> 里的对象 " +
                                                          std::to_wstring(cs.index) +
                                                  L" 还没有用 createObject 声明");
                            return false;
                        }
                    }
                }

                for (const int slot : slots) {
                    NumberLiteral fromLit;
                    NumberLiteral toLit;
                    bool have = false;
                    bool fromIdentity = false;
                    bool toIdentity = false;
                    if (slot == SlotOf(paramName) && !paramName.empty()) {
                        if (hasValue) {
                            fromLit = valueFrom;
                            toLit = valueTo;
                            have = true;
                        } else if (hasFrom && hasTo) {
                            fromLit = fromOnly;
                            toLit = toOnly;
                            have = true;
                        } else if (hasValueRaw) {
                            // `identity` stands for the value the object was declared with.
                            const std::vector<std::wstring> ends = SplitArgs(valueText);
                            bool ok = (ends.size() == 2);
                            for (size_t e = 0; ok && e < ends.size(); ++e) {
                                bool& ident = (e == 0) ? fromIdentity : toIdentity;
                                NumberLiteral& lit = (e == 0) ? fromLit : toLit;
                                if (IsIdentityWord(ends[e])) {
                                    ident = true;
                                } else if (!ParseLiteral(ends[e], lit)) {
                                    ok = false;
                                }
                            }
                            have = ok;
                        } else if (seen[slot]) {
                            fromLit = pairValue[slot][0];
                            toLit = pairValue[slot][1];
                            have = true;
                        }
                        if (!have) {
                            error = AtCode(L"WM7001", call.line, L"animateParameter 的 parameter: " + paramName +
                                                          L" 要给初末值，写 value: (from, to)");
                            return false;
                        }
                    } else {
                        fromLit = pairValue[slot][0];
                        toLit = pairValue[slot][1];
                    }

                    const bool xAxis = (slot == 0 || slot == 2);
                    const bool defaultPercent = (slot == 0) ? shape->xPercent
                                                : (slot == 1) ? shape->yPercent
                                                : (slot == 2) ? shape->wPercent
                                                              : shape->hPercent;
                    const ObjectParamProp slotProp =
                        (slot == 0) ? ObjectParamProp::X
                      : (slot == 1) ? ObjectParamProp::Y
                      : (slot == 2) ? ObjectParamProp::Width
                                    : ObjectParamProp::Height;
                    // `identity` is the value this object has where the statement
                    // starts: whatever earlier statement is still running then, or
                    // its declaration when none is.
                    double identityValue = 0.0;
                    bool identityPercent = chartPercent;
                    if (fromIdentity || toIdentity) {
                        if (!IdentityScalarAt(*clock, objectShape, *shape, slotProp, startMs,
                                              identityValue, identityPercent, call.line, error,
                                              0)) {
                            return false;
                        }
                    }
                    double from = 0.0;
                    double to = 0.0;
                    bool percent = chartPercent;
                    if (shape->freeSpace) {
                        // Screen space: the chart's CoordUnits decides what a bare
                        // number means, and both units fold into screen coordinates
                        // here. `identity` reports the unit the field was declared
                        // with, which is that same one, so the ends always agree.
                        if (fromIdentity) {
                            from = identityValue;
                        } else if (!CoordLiteral(fromLit, xAxis, from)) {
                            error = AtCode(L"WM3002", call.line, L"animateParameter 的对象坐标单位不对"
                                                          L"（可用 px / pt）");
                            return false;
                        }
                        if (toIdentity) {
                            to = identityValue;
                        } else if (!CoordLiteral(toLit, xAxis, to)) {
                            error = AtCode(L"WM3002", call.line, L"animateParameter 的对象坐标单位不对"
                                                          L"（可用 px / pt）");
                            return false;
                        }
                        percent = chartPercent;
                    } else {
                        // A view field keeps one unit for life: `createObject` makes
                        // it pt (fraction of the client area) or px, and both scale
                        // against a client area that only exists while painting — so
                        // switching units mid-chart is refused, and `identity` (which
                        // reports the declared unit) can never bring in a second one.
                        // The two ends therefore always agree; only literals can be
                        // wrong, and that is reported as a unit clash with the
                        // declaration rather than a bare "wrong unit".
                        const auto unitClash = [&](const NumberLiteral& lit) {
                            std::wstring msg = L"space:view 下这个字段在 createObject 里写的是 ";
                            msg += defaultPercent ? L"pt" : L"px";
                            msg += L"，动画里只能继续用 ";
                            msg += defaultPercent ? L"pt" : L"px";
                            msg += L"（px 与 pt 按客户区换算，不能互插；这一段写的是 ";
                            msg += (lit.unit == InlineUnit::Pixels) ? L"px" : L"pt";
                            msg += L"）";
                            error = AtCode(L"WM3002", call.line, msg);
                        };
                        bool fromPercent = defaultPercent;
                        bool toPercent = defaultPercent;
                        if (fromIdentity) {
                            from = identityValue;
                            fromPercent = identityPercent;
                        } else if (!ViewLiteral(fromLit, defaultPercent, from, fromPercent)) {
                            if (fromLit.unit != InlineUnit::Chart) {
                                unitClash(fromLit);
                            } else {
                                error = AtCode(L"WM3002", call.line,
                                               L"animateParameter 的对象坐标单位不对（可用 px / pt）");
                            }
                            return false;
                        }
                        if (toIdentity) {
                            to = identityValue;
                            toPercent = identityPercent;
                        } else if (!ViewLiteral(toLit, defaultPercent, to, toPercent)) {
                            if (toLit.unit != InlineUnit::Chart) {
                                unitClash(toLit);
                            } else {
                                error = AtCode(L"WM3002", call.line,
                                               L"animateParameter 的对象坐标单位不对（可用 px / pt）");
                            }
                            return false;
                        }
                        percent = fromPercent;
                    }

                    if (slot >= 2) {
                        if (from <= 0.0 || to <= 0.0 || from > 20000.0 || to > 20000.0) {
                            error = AtCode(L"WM3005", call.line,
                                           L"animateParameter 改对象宽高时要大于 0（不超过 20000）");
                            return false;
                        }
                    } else if (std::fabs(from) > 100000.0 || std::fabs(to) > 100000.0) {
                        error = AtCode(L"WM3003", call.line, L"animateParameter 的对象坐标超出允许范围");
                        return false;
                    }

                    ObjectParamProp prop = ObjectParamProp::X;
                    if (slot == 1) {
                        prop = ObjectParamProp::Y;
                    } else if (slot == 2) {
                        prop = ObjectParamProp::Width;
                    } else if (slot == 3) {
                        prop = ObjectParamProp::Height;
                    }
                    ObjectParamSegment seg{};
                    seg.line = call.line;
                    seg.startMs = startMs;
                    seg.endMs = endMs;
                    seg.group = call.group;
                    seg.operation = call.tag.operation;
                    seg.object = objectShape;
                    seg.prop = prop;
                    seg.from = from;
                    seg.to = to;
                    seg.percent = percent;
                    seg.fromIdentity = fromIdentity;
                    seg.toIdentity = toIdentity;
                    if (objTransform) {
                        seg.hasTransform = true;
                        seg.fromCoord = call.fromCoord;
                        seg.toCoord = call.toCoord;
                    } else if (call.reference >= 0) {
                        seg.hasTransform = true;
                        if (call.reference == kScreenRef) {
                            seg.fromCoord = CoordSystem{};   // screen top-left
                        } else {
                            seg.fromCoord.kind = CoordKind::Window;
                            seg.fromCoord.index = call.reference;
                        }
                        seg.toCoord = seg.fromCoord;
                    }
                    if (call.transform >= 0) {
                        TransformSegment& tr = pairs[call.transform];
                        if (tr.group != 0 && seg.group != 0 && tr.group != seg.group) {
                            error = AtCode(L"WM1011", call.line,
                                           L"transform 的组号和语句上的组标记不一致");
                            return false;
                        }
                        if (tr.clock != call.clockNumber) {
                            error = AtCode(L"WM6006", call.line,
                                           L"transform 的两条轨迹要在同一个计时器里");
                            return false;
                        }
                        seg.masterStartMs = (clock->number == 0)
                                                ? seg.startMs
                                                : ClockMasterAt(*clock, seg.startMs, chart.bpm);
                        seg.masterEndMs = (clock->number == 0)
                                              ? seg.endMs
                                              : ClockMasterAt(*clock, seg.endMs, chart.bpm);
                        seg.group = tr.group;
                        // Object x / y are positions, so a pair may drive them;
                        // any other property has no two ends to blend.
                        if (!AttachObjectTrack(tr, call.transformSlot, seg, call.line, error)) {
                            return false;
                        }
                        continue;
                    }
                    clock->objParams.push_back(seg);
                }
                continue;
            }

            const bool wantsBpm = std::find(slots.begin(), slots.end(), 4) != slots.end();
            if (wantsBpm) {
                error = AtCode(L"WM7007", call.line, L"animateParameter 指向窗口时不支持 bpm");
                return false;
            }
            const bool inPair = (call.transform >= 0);
            if (inPair && std::find_if(slots.begin(), slots.end(),
                                       [](int s) { return s >= 2; }) != slots.end()) {
                // Size is not a position: it has no two ends to blend, so a pair
                // cannot carry it. The same animation is two controlSize calls,
                // one outside each block.
                error = AtCode(L"WM6005", call.line,
                               L"transform 块里只放位置动画：窗口的 x / y 可以，宽高请写在块外");
                return false;
            }
            if ((call.hasTransform || call.reference >= 0) &&
                std::find_if(slots.begin(), slots.end(),
                             [](int s) { return s >= 2; }) != slots.end()) {
                error = AtCode(L"WM6009", call.line, L"<transform> / <reference> 只影响 x、y，宽高与坐标系无关");
                return false;
            }
            for (const int index : targets) {
                if (chart.WindowAt(index) != nullptr) {
                    continue;
                }
                if (index == 0) {
                    error = AtCode(L"WM4006", call.line, L"0 号窗口（主窗口）还没用 createWindow 声明初始状态，"
                                                  L"例如 createWindow(index: 0, x: 0.2, y: 0.2, "
                                                  L"width: 0.4, height: 0.3, layer: 0)");
                } else {
                    error = AtCode(L"WM7005", call.line, L"animateParameter 的 " + std::to_wstring(index) +
                                                  L" 号窗口还没有用 createWindow 声明");
                }
                return false;
            }

            for (const int slot : slots) {
                NumberLiteral fromLit;
                NumberLiteral toLit;
                bool have = false;
                if (slot == SlotOf(paramName) && !paramName.empty()) {
                    if (hasValue) {
                        fromLit = valueFrom;
                        toLit = valueTo;
                        have = true;
                    } else if (hasFrom && hasTo) {
                        fromLit = fromOnly;
                        toLit = toOnly;
                        have = true;
                    } else if (seen[slot]) {
                        fromLit = pairValue[slot][0];
                        toLit = pairValue[slot][1];
                        have = true;
                    }
                    if (!have) {
                        error = AtCode(L"WM7001", call.line, L"animateParameter 的 parameter: " + paramName +
                                                      L" 要给初末值，写 value: (from, to)");
                        return false;
                    }
                } else {
                    fromLit = pairValue[slot][0];
                    toLit = pairValue[slot][1];
                }

                const bool xAxis = (slot == 0 || slot == 2);
                double from = 0.0;
                double to = 0.0;
                if (!CoordLiteral(fromLit, xAxis, from) || !CoordLiteral(toLit, xAxis, to)) {
                    error = AtCode(L"WM3002", call.line, L"animateParameter 的 " + paramName +
                                                  L" 单位不对（可用 px / pt）");
                    return false;
                }

                WindowParamProp prop = WindowParamProp::X;
                if (slot == 0) {
                    prop = WindowParamProp::X;
                    from = toX(from);
                    to = toX(to);
                } else if (slot == 1) {
                    prop = WindowParamProp::Y;
                    from = toY(from);
                    to = toY(to);
                } else if (slot == 2) {
                    prop = WindowParamProp::Width;
                    from = toW(from);
                    to = toW(to);
                } else {
                    prop = WindowParamProp::Height;
                    from = toH(from);
                    to = toH(to);
                }
                if (slot >= 2 && (from <= 0.0 || to <= 0.0 || from > 20000.0 || to > 20000.0)) {
                    error = AtCode(L"WM3003", call.line, L"animateParameter 的宽高要是大于 0 的值（不超过 20000）");
                    return false;
                }
                for (const int index : targets) {
                    WindowParamSegment seg{};
                    seg.line = call.line;
                    seg.startMs = startMs;
                    seg.endMs = endMs;
                    seg.group = call.group;
                    seg.operation = call.tag.operation;
                    seg.window = index;
                    seg.reference = call.reference;
                    seg.hasTransform = call.hasTransform;
                    seg.fromCoord = call.fromCoord;
                    seg.toCoord = call.toCoord;
                    seg.prop = prop;
                    seg.from = from;
                    seg.to = to;
                    if (inPair && (prop == WindowParamProp::X || prop == WindowParamProp::Y)) {
                        TransformSegment& pair = pairs[call.transform];
                        if (pair.group != 0 && seg.group != 0 && pair.group != seg.group) {
                            error = AtCode(L"WM1011", call.line,
                                           L"transform 的组号和语句上的组标记不一致");
                            return false;
                        }
                        if (pair.clock != call.clockNumber) {
                            error = AtCode(L"WM6006", call.line,
                                           L"transform 的两条轨迹要在同一个计时器里");
                            return false;
                        }
                        seg.masterStartMs = (clock->number == 0)
                                                ? seg.startMs
                                                : ClockMasterAt(*clock, seg.startMs, chart.bpm);
                        seg.masterEndMs = (clock->number == 0)
                                              ? seg.endMs
                                              : ClockMasterAt(*clock, seg.endMs, chart.bpm);
                        seg.group = pair.group;
                        if (!AttachWindowAxisTrack(pair, call.transformSlot, seg, call.fromCoord,
                                                   call.line, error)) {
                            return false;
                        }
                        continue;
                    }
                    clock->winParams.push_back(seg);
                }
            }
            continue;
        }

        if (fn == L"showobject" || fn == L"show_object" || fn == L"show") {
            // showObject(t1, t2, object: N [, window: W | (A, B)])
            // Visibility is a timed statement like any other: times follow the
            // clock it sits in, and <window=(…)> supplies the default targets.
            if (call.group != 0) {
                error = AtCode(L"WM1011", call.line, L"组标记只能加在动作上，showObject 不能打组");
                return false;
            }

            double t1 = 0.0;
            double t2 = 0.0;
            size_t positional = 0;
            bool hasObjectTarget = false;
            int  objectIndex = -1;
            bool hasWindows = false;
            std::vector<int> windows;

            for (const std::wstring& arg : parts) {
                std::wstring name;
                std::wstring value;
                if (!SplitNamed(arg, name, value)) {
                    double n = 0.0;
                    if (!TimeValue(arg, n)) {
                        error = AtCode(L"WM2001", call.line, L"“" + arg + L"” 不是时间（可用 ms / s / m / bt）");
                        return false;
                    }
                    if (positional == 0) {
                        t1 = n;
                    } else if (positional == 1) {
                        t2 = n;
                    } else {
                        error = AtCode(L"WM1006", call.line, L"showObject 前两个参数是时间，之后要写成 "
                                                      L"object: N, window: (0, 1)");
                        return false;
                    }
                    ++positional;
                    continue;
                }

                if (name == L"object" || name == L"obj" || name == L"shape") {
                    if (hasObjectTarget) {
                        error = AtCode(L"WM7002", call.line, L"showObject 的 object 只能写一次");
                        return false;
                    }
                    if (!ParseInteger(value, objectIndex) || objectIndex < 0 ||
                        objectIndex > 65535) {
                        error = AtCode(L"WM3004", call.line, L"showObject 的 object 要是 0 到 65535 的整数");
                        return false;
                    }
                    hasObjectTarget = true;
                    continue;
                }
                if (name == L"window" || name == L"windows" || name == L"win" ||
                    name == L"w") {
                    if (hasWindows) {
                        error = AtCode(L"WM7002", call.line, L"showObject 的 window 只能写一次");
                        return false;
                    }
                    hasWindows = true;
                    std::wstring inner = value;
                    if (!inner.empty() && inner.front() == L'(') {
                        if (inner.back() != L')') {
                            error = AtCode(L"WM1006", call.line, L"showObject 的 window 要写成 (0, 1) 或单个编号");
                            return false;
                        }
                        inner = inner.substr(1, inner.size() - 2);
                    }
                    for (const std::wstring& piece : SplitArgs(inner)) {
                        if (piece.empty()) {
                            continue;
                        }
                        int index = 0;
                        if (!ParseInteger(piece, index) || index < 0 || index > 255) {
                            error = AtCode(L"WM3004", call.line,
                                           L"showObject 的 window 里每一项都要是 0 到 255 的整数");
                            return false;
                        }
                        windows.push_back(index);
                    }
                    if (windows.empty()) {
                        error = AtCode(L"WM7009", call.line, L"showObject 的 window 里至少要写一个编号");
                        return false;
                    }
                    continue;
                }
                error = AtCode(L"WM1005", call.line, L"showObject 不支持参数 “" + name +
                                              L"”（目前只有 object / window）");
                return false;
            }

            if (positional < 2) {
                error = AtCode(L"WM1006", call.line, L"showObject 需要写成 "
                                              L"showObject(t1, t2, object: N, window: (0, 1))");
                return false;
            }
            if (!hasObjectTarget) {
                error = AtCode(L"WM7004", call.line, L"showObject 必须指明 object: N");
                return false;
            }
            const ChartObject* obj = chart.FindObject(objectIndex);
            if (!obj) {
                error = AtCode(L"WM5001", call.line, L"showObject 指向的对象 " +
                                              std::to_wstring(objectIndex) +
                                              L" 还没有用 createObject 声明");
                return false;
            }

            ObjectShowSegment seg{};
            seg.line = call.line;
            seg.object = objectIndex;
            seg.startMs = t1 * timeScale;
            seg.endMs = t2 * timeScale;
            if (seg.endMs <= seg.startMs) {
                error = AtCode(L"WM2002", call.line, L"showObject 的结束时间必须大于开始时间");
                return false;
            }
            if (call.reference >= 0) {
                error = AtCode(L"WM6009", call.line, L"showObject 不支持 <reference=N>，对象本来就跟着窗口走");
                return false;
            }
            seg.windows = hasWindows ? windows : call.windows;
            for (const int index : seg.windows) {
                if (index == 0) {
                    continue;
                }
                if (chart.WindowAt(index) == nullptr) {
                    error = AtCode(L"WM4001", call.line, L"showObject 的 " + std::to_wstring(index) +
                                                  L" 号窗口还没有用 createWindow 声明");
                    return false;
                }
            }
            clock->shows.push_back(std::move(seg));
            continue;
        }

        // `controlState` is no longer a kernel verb: it is a track entry of the
        // `motion` plugin, which writes one position track and one size ramp and
        // lets this dispatcher build both segments from the numbers (see the track
        // pass above, which is where its two channels become two calls).
        if (fn == L"moveposition" || fn == L"move") {
            // Numbers only. The text side -- arguments, `ms` / `s` / `m` / `bt`,
            // `px` / `pt` -- belongs to the `motion` plugin, which reads it with
            // the very same unit rules the rest of the language uses and hands
            // back numbers through `emit_motion`. Reaching this branch without
            // numbers therefore means no plugin wrote the trajectory, which with
            // `motion` being core can only be a build where it failed to register.
            if (call.numbers.empty()) {
                error = AtCode(L"WM1013", call.line,
                               L"movePosition 的轨迹要由 motion 插件读成数字，现在没有任何插件提供它");
                return false;
            }
            const std::vector<double>& v = call.numbers;
            if (v.size() < 6 || (v.size() - 2) % 2 != 0) {
                error = AtCode(L"WM1006", call.line, L"movePosition 需要写成 movePosition(t1, t2, x0, y0, x1, y1[, ...])，坐标至少两组");
                return false;
            }
            MoveSegment seg{};
            seg.line = call.line;
            seg.group = call.group;
            seg.operation = call.tag.operation;
            seg.windows = call.windows;
            seg.reference = call.reference;
            seg.hasTransform = call.hasTransform;
            seg.fromCoord = call.fromCoord;
            seg.toCoord = call.toCoord;
            if (seg.windows.empty()) {
                seg.windows.push_back(0);   // 未指定 window = 默认窗口 0
            }
            seg.startMs = v[0] * timeScale;
            seg.endMs = v[1] * timeScale;
            if (seg.endMs <= seg.startMs) {
                error = AtCode(L"WM2002", call.line, L"movePosition 的结束时间必须大于开始时间");
                return false;
            }
            for (size_t i = 2; i + 1 < v.size(); i += 2) {
                platform::Point p{};
                p.x = static_cast<int>(std::llround(toX(v[i])));
                p.y = static_cast<int>(std::llround(toY(v[i + 1])));
                if (std::fabs(p.x) > 100000 || std::fabs(p.y) > 100000) {
                    error = AtCode(L"WM3003", call.line, L"坐标超出允许范围");
                    return false;
                }
                seg.points.push_back(p);
            }
                        if (call.transform >= 0) {
                TransformSegment& tr = pairs[call.transform];
                if (tr.group != 0 && seg.group != 0 && tr.group != seg.group) {
                    error = AtCode(L"WM1011", call.line, L"transform 的组号和语句上的组标记不一致");
                    return false;
                }
                if (seg.hasTransform &&
                    (seg.fromCoord.kind != seg.toCoord.kind ||
                     seg.fromCoord.index != seg.toCoord.index)) {
                    error = AtCode(L"WM6005", call.line,
                                   L"transform 块里的语句要固定在一个坐标系里，写成 <transform:((S), (S))>");
                    return false;
                }
                if (tr.clock != call.clockNumber) {
                    error = AtCode(L"WM6006", call.line, L"transform 的两条轨迹要在同一个计时器里");
                    return false;
                }
                seg.masterStartMs = (clock->number == 0)
                                        ? seg.startMs
                                        : ClockMasterAt(*clock, seg.startMs, chart.bpm);
                seg.masterEndMs = (clock->number == 0)
                                      ? seg.endMs
                                      : ClockMasterAt(*clock, seg.endMs, chart.bpm);
                seg.group = tr.group;
                // A window statement that drives several windows is one track per
                // window -- the same curve, read in each window's own frame.
                std::vector<int> targets = seg.windows;
                if (targets.empty()) {
                    targets.push_back(0);
                }
                for (const int w : targets) {
                    if (!AttachWindowTrack(tr, call.transformSlot, w, seg.fromCoord, seg,
                                           call.line, error)) {
                        return false;
                    }
                }
            } else {
                clock->moves.push_back(std::move(seg));
            }
        } else if (fn == L"controlsize" || fn == L"size") {
            if (call.transform >= 0) {
                error = AtCode(L"WM6005", call.line,
                               L"transform 只过渡位置：尺寸请写在块外，或者用整个窗口的 movePosition");
                return false;
            }
            // Numbers only. `controlSize` reads its own arguments in the `motion`
            // plugin (times and sizes, with the chart's units) and hands back six
            // numbers; this branch only builds the segment.
            if (call.numbers.empty()) {
                error = AtCode(L"WM1013", call.line,
                               L"controlSize 的参数要由 motion 插件读成数字，现在没有任何插件提供它");
                return false;
            }
            const std::vector<double>& v = call.numbers;
            if (v.size() != 6) {
                error = AtCode(L"WM1006", call.line, L"controlSize 需要写成 controlSize(t1, t2, w0, h0, w1, h1)，宽高固定两组");
                return false;
            }
            SizeSegment seg{};
            seg.line = call.line;
            seg.group = call.group;
            seg.operation = call.tag.operation;
            seg.windows = call.windows;
            seg.reference = call.reference;
            if (seg.windows.empty()) {
                seg.windows.push_back(0);   // 未指定 window = 默认窗口 0
            }
            seg.startMs = v[0] * timeScale;
            seg.endMs = v[1] * timeScale;
            if (seg.endMs <= seg.startMs) {
                error = AtCode(L"WM2002", call.line, L"controlSize 的结束时间必须大于开始时间");
                return false;
            }
            seg.from.cx = toW(v[2]);
            seg.from.cy = toH(v[3]);
            seg.to.cx = toW(v[4]);
            seg.to.cy = toH(v[5]);
            if (seg.from.cx <= 0 || seg.from.cy <= 0 || seg.to.cx <= 0 || seg.to.cy <= 0 ||
                seg.from.cx > 20000 || seg.from.cy > 20000 || seg.to.cx > 20000 ||
                seg.to.cy > 20000) {
                error = AtCode(L"WM3003", call.line, L"宽高需要大于 0 且不超过 20000");
                return false;
            }
            clock->sizes.push_back(std::move(seg));
        } else if (fn == L"adjustclock" || fn == L"adjust") {
            if (call.group != 0) {
                error = AtCode(L"WM1011", call.line, L"组标记只能加在 movePosition / controlSize 上");
                return false;
            }
            if (call.clockNumber != 0) {
                error = AtCode(L"WM8005", call.line, L"adjustClock 只能写在顶层，它调的是别的计时器");
                return false;
            }

            double t1 = 0.0;
            double t2 = 0.0;
            int number = -1;
            bool hasNumber = false;
            double fromBpm = 0.0;
            double toBpm = 0.0;
            bool hasBpm = false;
            size_t positional = 0;

            for (const std::wstring& arg : parts) {
                std::wstring name;
                std::wstring value;
                if (!SplitNamed(arg, name, value)) {
                    double n = 0.0;
                    if (!TimeValue(arg, n)) {
                        error = AtCode(L"WM2001", call.line, L"“" + arg + L"” 不是时间（可用 ms / s / m / bt）");
                        return false;
                    }
                    if (positional == 0) {
                        t1 = n;
                    } else if (positional == 1) {
                        t2 = n;
                    } else {
                        error = AtCode(L"WM1006", call.line, L"adjustClock 前两个参数是时间，之后要写成 name: value");
                        return false;
                    }
                    ++positional;
                    continue;
                }
                if (name == L"number" || name == L"n" || name == L"id" || name == L"index") {
                    if (!ParseInteger(value, number)) {
                        error = AtCode(L"WM3004", call.line, L"adjustClock 的 number 要是整数");
                        return false;
                    }
                    hasNumber = true;
                } else if (name == L"bpm" || name == L"speed") {
                    if (!ParsePair(value, fromBpm, toBpm) || fromBpm <= 0.0 || toBpm <= 0.0) {
                        error = AtCode(L"WM1006", call.line, L"adjustClock 的 bpm 要写成 bpm: (初值, 末值)，两个都要大于 0");
                        return false;
                    }
                    hasBpm = true;
                } else if (name == L"start" || name == L"begin" || name == L"from" ||
                           name == L"duration" || name == L"life" || name == L"length") {
                    error = AtCode(L"WM8005", call.line, L"adjustClock 不能改 “" + name +
                                                  L"”：存在时长和起始时间是计时器的身份，不该随时间变");
                    return false;
                } else {
                    error = AtCode(L"WM1005", call.line, L"adjustClock 不支持参数 “" + name + L"”（目前只有 bpm）");
                    return false;
                }
            }

            if (positional < 2) {
                error = AtCode(L"WM1006", call.line, L"adjustClock 需要写成 adjustClock(t1, t2, number: N, bpm: (初值, 末值))");
                return false;
            }
            if (!hasNumber) {
                error = AtCode(L"WM8005", call.line, L"adjustClock 必须指明 number: N");
                return false;
            }
            if (number == 0) {
                error = AtCode(L"WM8004", call.line, L"主计时器是基准，参数不可修改（adjustClock 不能改 clock=0）");
                return false;
            }
            if (!hasBpm) {
                error = AtCode(L"WM8005", call.line, L"adjustClock 目前只能调整 bpm，请写 bpm: (初值, 末值)");
                return false;
            }

            Clock* target = nullptr;
            if (!FindClock(chart, number, &target)) {
                error = AtCode(L"WM8001", call.line, L"adjustClock 找不到 clock=" + std::to_wstring(number) +
                                              L"，先用 createClock 定义它");
                return false;
            }

            ParamSegment seg{};
            seg.line = call.line;
            seg.startMs = t1 * timeScale;
            seg.endMs = t2 * timeScale;
            if (seg.endMs <= seg.startMs) {
                error = AtCode(L"WM2002", call.line, L"adjustClock 的结束时间必须大于开始时间");
                return false;
            }
            seg.from = fromBpm;
            seg.to = toBpm;

            for (const ParamSegment& p : target->params) {
                if (seg.startMs < p.endMs && seg.endMs > p.startMs) {
                    error = AtCode(L"WM7006", call.line, L"adjustClock 对同一个计时器的时间段重叠了");
                    return false;
                }
            }
            target->params.push_back(seg);
        } else if (fn == L"createcolor" || fn == L"create_color" || fn == L"color") {
            // Declarations were parsed in their own pass; nothing timed here.
            continue;
        } else {
            // The generator functions lost their old `addXxx` spelling.
            static const struct { const wchar_t* was; const wchar_t* now; } kRenamed[] = {
                { L"addcolor", L"createColor" },   { L"add_color", L"createColor" },
                { L"addobject", L"createObject" }, { L"add_object", L"createObject" },
                { L"addshape", L"createShape" },   { L"add_shape", L"createShape" },
                { L"addwindow", L"createWindow" }, { L"add_window", L"createWindow" },
                { L"addclock", L"createClock" },   { L"add_clock", L"createClock" },
                { L"add", L"createClock" },
            };
            for (const auto& renamed : kRenamed) {
                if (fn == renamed.was) {
                    error = AtCode(L"WM1004", call.line, L"“" + call.name + L"” 改名了，现在写 " +
                                                  renamed.now);
                    return false;
                }
            }
            error = AtCode(L"WM1003", call.line, L"不认识的函数 “" + call.name + L"”");
            return false;
        }
    }

    if (chart.Empty() && pairs.empty() && chart.handlerEvents.empty()) {
        error = AtFile(L"WM1002", L"谱面里没有任何 movePosition / controlSize / animateParameter / createObject");
        return false;
    }
    for (const Tangent& t : tangents) {
        Group* group = nullptr;
        for (Group& g : chart.groups) {
            if (g.number == t.number) {
                group = &g;
                break;
            }
        }
        if (!group) {
            error = AtCode(L"WM6003", t.line, L"tangent 找不到操作组 " + std::to_wstring(t.number) +
                                       L"，先给语句打上 =[group:" + std::to_wstring(t.number) + L"]");
            return false;
        }
        if (!group->curve.name.empty()) {
            error = AtCode(L"WM6004", t.line, L"操作组 " + std::to_wstring(t.number) + L" 的动画效果已经调整过了");
            return false;
        }
        group->curve = t.curve;
    }

    // Every track must have been written twice: a position that only one block
    // names has nothing to blend with, so it is a mistake rather than a plain
    // animation. The two sides also have to span the same time, since one blend
    // progress drives both; a track that reads the frame of the very window it
    // drives is circular (the window is wherever the curve puts it).
    for (TransformSegment& tr : pairs) {
        if (tr.tracks.empty()) {
            error = AtCode(L"WM6006", tr.line,
                           L"transform 的两个“{}”块里都要有位置动画"
                           L"（movePosition / 窗口或对象的 x、y）");
            return false;
        }
        for (const BlendTrack& track : tr.tracks) {
            const std::wstring what = TrackName(track);
            if (!track.a.filled || !track.b.filled) {
                error = AtCode(L"WM6006", tr.line,
                               L"transform 的两块里都要写" + what + L"，现在只有一边有");
                return false;
            }
            const double aStart = (track.kind == BlendKind::WindowPosition)
                                      ? track.a.move.startMs
                                      : (track.kind == BlendKind::WindowAxis)
                                            ? track.a.win.startMs
                                            : track.a.param.startMs;
            const double aEnd = (track.kind == BlendKind::WindowPosition)
                                    ? track.a.move.endMs
                                    : (track.kind == BlendKind::WindowAxis)
                                          ? track.a.win.endMs
                                          : track.a.param.endMs;
            const double bStart = (track.kind == BlendKind::WindowPosition)
                                      ? track.b.move.startMs
                                      : (track.kind == BlendKind::WindowAxis)
                                            ? track.b.win.startMs
                                            : track.b.param.startMs;
            const double bEnd = (track.kind == BlendKind::WindowPosition)
                                    ? track.b.move.endMs
                                    : (track.kind == BlendKind::WindowAxis)
                                          ? track.b.win.endMs
                                          : track.b.param.endMs;
            if (std::fabs(aStart - bStart) > 0.5 || std::fabs(aEnd - bEnd) > 0.5) {
                error = AtCode(L"WM6006", tr.line,
                               L"transform 的两条" + what + L"要同一时间段");
                return false;
            }
            if (track.kind != BlendKind::ObjectParam) {
                // A window cannot be its own frame: it is wherever the curve puts
                // it, so reading its position in itself has no answer.
                for (const CoordSystem& cs : { track.coordA, track.coordB }) {
                    if (cs.kind == CoordKind::Window && cs.index == track.index) {
                        error = AtCode(L"WM6008", tr.line,
                                       L"<transform> 不能拿这条轨迹自己动的窗口 " +
                                           std::to_wstring(cs.index) + L" 当坐标原点");
                        return false;
                    }
                }
            }
        }
        chart.transforms.push_back(std::move(tr));
    }

    auto byStart = [](const auto& a, const auto& b) { return a.startMs < b.startMs; };

    // Overall length comes from the master clock only.
    double masterMs = 0.0;
    for (const MoveSegment& m : chart.clocks[0].moves) {
        masterMs = std::max(masterMs, m.endMs);
    }
    for (const SizeSegment& s : chart.clocks[0].sizes) {
        masterMs = std::max(masterMs, s.endMs);
    }
    for (const TransformSegment& tr : chart.transforms) {
        for (const BlendTrack& track : tr.tracks) {
            if (track.kind == BlendKind::WindowPosition) {
                masterMs = std::max(masterMs, std::max(track.a.move.masterEndMs,
                                                       track.b.move.masterEndMs));
            } else if (track.kind == BlendKind::WindowAxis) {
                masterMs = std::max(masterMs, std::max(track.a.win.masterEndMs,
                                                       track.b.win.masterEndMs));
            } else {
                masterMs = std::max(masterMs, std::max(track.a.param.masterEndMs,
                                                       track.b.param.masterEndMs));
            }
        }
    }
    if (declaredDuration > masterMs) {
        masterMs = declaredDuration;
    }
    if (masterMs <= 0.0) {
        error = AtFile(L"WM1002", L"主计时器（clock=0）里没有动作，请用 Duration: 声明总时长");
        return false;
    }
    chart.durationMs = masterMs;
    chart.clocks[0].endMs = masterMs;

    // Two segments on the same clock may run at the same time as long as they
    // drive different windows; only a shared window turns it into a clash.
    const auto TrackClash = [](const auto& segs, size_t i) -> bool {
        for (size_t j = 0; j < i; ++j) {
            if (segs[i].startMs >= segs[j].endMs || segs[i].endMs <= segs[j].startMs) {
                continue;
            }
            std::vector<int> a = segs[i].windows;
            std::vector<int> b = segs[j].windows;
            if (a.empty()) {
                a.push_back(0);
            }
            if (b.empty()) {
                b.push_back(0);
            }
            for (const int x : a) {
                for (const int y : b) {
                    if (x == y) {
                        return true;
                    }
                }
            }
        }
        return false;
    };

    for (size_t ci = 1; ci < chart.clocks.size(); ++ci) {
        Clock& c = chart.clocks[ci];
        std::stable_sort(c.moves.begin(), c.moves.end(), byStart);
        std::stable_sort(c.sizes.begin(), c.sizes.end(), byStart);
        std::stable_sort(c.params.begin(), c.params.end(),
                         [](const ParamSegment& a, const ParamSegment& b) {
                             return a.startMs < b.startMs;
                         });

        for (size_t i = 1; i < c.moves.size(); ++i) {
            if (TrackClash(c.moves, i)) {
                error = AtCode(L"WM7006", c.moves[i].line,
                               L"movePosition 和同一个窗口的上一段时段重叠了");
                return false;
            }
        }
        for (size_t i = 1; i < c.sizes.size(); ++i) {
            if (TrackClash(c.sizes, i)) {
                error = AtCode(L"WM7006", c.sizes[i].line,
                               L"controlSize 和同一个窗口的上一段时段重叠了");
                return false;
            }
        }

        c.endMs = (c.lifeMs >= 0.0) ? (c.startMs + c.lifeMs) : chart.durationMs;
        if (c.startMs >= chart.durationMs) {
            error = AtFile(L"WM2003", L"clock=" + std::to_wstring(c.number) + L" 的起始时间 " +
                                  std::to_wstring(static_cast<long long>(c.startMs)) +
                                  L" ms 已经超出主计时器时长 " +
                                  std::to_wstring(static_cast<long long>(chart.durationMs)) +
                                  L" ms");
            return false;
        }
        if (c.endMs > chart.durationMs) {
            c.endMs = chart.durationMs;
        }
        if (c.endMs <= c.startMs) {
            error = AtFile(L"WM2003", L"clock=" + std::to_wstring(c.number) + L" 的存在时长为 0，什么也播不了");
            return false;
        }
    }

    // Master's tracks need sorting too, and the same overlap rule applies.
    std::stable_sort(chart.clocks[0].moves.begin(), chart.clocks[0].moves.end(), byStart);
    std::stable_sort(chart.clocks[0].sizes.begin(), chart.clocks[0].sizes.end(), byStart);
    for (size_t i = 1; i < chart.clocks[0].moves.size(); ++i) {
        if (TrackClash(chart.clocks[0].moves, i)) {
            error = AtCode(L"WM7006", chart.clocks[0].moves[i].line,
                               L"movePosition 和同一个窗口的上一段时段重叠了");
            return false;
        }
    }
    for (size_t i = 1; i < chart.clocks[0].sizes.size(); ++i) {
        if (TrackClash(chart.clocks[0].sizes, i)) {
            error = AtCode(L"WM7006", chart.clocks[0].sizes[i].line,
                               L"controlSize 和同一个窗口的上一段时段重叠了");
            return false;
        }
    }

    // Every statement also needs its span on the master timeline: that is what a
    // group range (and the automatic group range) is measured in.
    for (Clock& c : chart.clocks) {
        for (MoveSegment& m : c.moves) {
            m.masterStartMs = ClockMasterAt(c, m.startMs, chart.bpm);
            m.masterEndMs = ClockMasterAt(c, m.endMs, chart.bpm);
        }
        for (SizeSegment& s : c.sizes) {
            s.masterStartMs = ClockMasterAt(c, s.startMs, chart.bpm);
            s.masterEndMs = ClockMasterAt(c, s.endMs, chart.bpm);
        }
        for (WindowParamSegment& p : c.winParams) {
            p.masterStartMs = ClockMasterAt(c, p.startMs, chart.bpm);
            p.masterEndMs = ClockMasterAt(c, p.endMs, chart.bpm);
        }
        for (ObjectShowSegment& s : c.shows) {
            s.masterStartMs = ClockMasterAt(c, s.startMs, chart.bpm);
            s.masterEndMs = ClockMasterAt(c, s.endMs, chart.bpm);
        }
        for (ObjectParamSegment& p : c.objParams) {
            p.masterStartMs = ClockMasterAt(c, p.startMs, chart.bpm);
            p.masterEndMs = ClockMasterAt(c, p.endMs, chart.bpm);
        }
    }

    // A group without an explicit range spans the union of its members.
    for (Group& g : chart.groups) {
        if (g.hasRange) {
            continue;
        }
        double lo = 0.0;
        double hi = 0.0;
        bool any = false;
        for (const Clock& c : chart.clocks) {
            for (const MoveSegment& m : c.moves) {
                if (m.group != g.number) {
                    continue;
                }
                lo = any ? std::min(lo, m.masterStartMs) : m.masterStartMs;
                hi = any ? std::max(hi, m.masterEndMs) : m.masterEndMs;
                any = true;
            }
            for (const SizeSegment& s : c.sizes) {
                if (s.group != g.number) {
                    continue;
                }
                lo = any ? std::min(lo, s.masterStartMs) : s.masterStartMs;
                hi = any ? std::max(hi, s.masterEndMs) : s.masterEndMs;
                any = true;
            }
            for (const WindowParamSegment& p : c.winParams) {
                if (p.group != g.number) {
                    continue;
                }
                lo = any ? std::min(lo, p.masterStartMs) : p.masterStartMs;
                hi = any ? std::max(hi, p.masterEndMs) : p.masterEndMs;
                any = true;
            }
            for (const ObjectParamSegment& p : c.objParams) {
                if (p.group != g.number) {
                    continue;
                }
                lo = any ? std::min(lo, p.masterStartMs) : p.masterStartMs;
                hi = any ? std::max(hi, p.masterEndMs) : p.masterEndMs;
                any = true;
            }
        }
        for (const TransformSegment& tr : chart.transforms) {
            if (tr.group != g.number) {
                continue;
            }
            for (const BlendTrack& track : tr.tracks) {
                const double start = (track.kind == BlendKind::WindowPosition)
                                         ? track.a.move.masterStartMs
                                         : (track.kind == BlendKind::WindowAxis)
                                               ? track.a.win.masterStartMs
                                               : track.a.param.masterStartMs;
                const double end = (track.kind == BlendKind::WindowPosition)
                                       ? track.a.move.masterEndMs
                                       : (track.kind == BlendKind::WindowAxis)
                                             ? track.a.win.masterEndMs
                                             : track.a.param.masterEndMs;
                lo = any ? std::min(lo, start) : start;
                hi = any ? std::max(hi, end) : end;
                any = true;
            }
        }
        if (!any) {
            error = AtCode(L"WM6003", g.line, L"操作组 " + std::to_wstring(g.number) + L" 没有任何语句");
            return false;
        }
        g.hasRange = true;
        g.startMs = lo;
        g.endMs = (hi > lo) ? hi : (lo + 1.0);
    }

    // animateParameter tracks: sorted by target + property, one segment at a time.
    for (Clock& c : chart.clocks) {
        std::stable_sort(c.winParams.begin(), c.winParams.end(),
                         [](const WindowParamSegment& a, const WindowParamSegment& b) {
                             if (a.window != b.window) {
                                 return a.window < b.window;
                             }
                             if (a.prop != b.prop) {
                                 return static_cast<int>(a.prop) < static_cast<int>(b.prop);
                             }
                             return a.startMs < b.startMs;
                         });
        for (size_t i = 1; i < c.winParams.size(); ++i) {
            const WindowParamSegment& prev = c.winParams[i - 1];
            const WindowParamSegment& cur = c.winParams[i];
            if (prev.window != cur.window || prev.prop != cur.prop) {
                continue;
            }
            if (cur.startMs < prev.endMs) {
                error = AtCode(L"WM7006", cur.line, L"animateParameter 对同一个参数的时段重叠了");
                return false;
            }
        }
        std::stable_sort(c.objParams.begin(), c.objParams.end(),
                         [](const ObjectParamSegment& a, const ObjectParamSegment& b) {
                             if (a.object != b.object) {
                                 return a.object < b.object;
                             }
                             if (a.prop != b.prop) {
                                 return static_cast<int>(a.prop) < static_cast<int>(b.prop);
                             }
                             if (a.genParam != b.genParam) {
                                 return a.genParam < b.genParam;   // shape.shaft vs shape.head
                             }
                             return a.startMs < b.startMs;
                         });
        for (size_t i = 1; i < c.objParams.size(); ++i) {
            const ObjectParamSegment& prev = c.objParams[i - 1];
            const ObjectParamSegment& cur = c.objParams[i];
            if (prev.object != cur.object || prev.prop != cur.prop ||
                prev.genParam != cur.genParam) {
                continue;
            }
            if (cur.startMs < prev.endMs) {
                error = AtCode(L"WM7006", cur.line, L"animateParameter 对一个对象的同一参数时段重叠了");
                return false;
            }
        }
    }

    // "When" for an event, resolved now that every other statement is timed: the
    // start of the scope it was written in. A scope is a block, and a block's
    // start is the earliest moment any statement inside it settles on -- that is
    // the only reading of "起点" that does not need the author to repeat a time
    // the block already implies. A block with nothing timed in it, and the top
    // level itself, start at 0 ms.
    if (!chart.handlerEvents.empty()) {
        std::map<size_t, double> firstAtLine;
        std::map<size_t, double> lastAtLine;
        const auto note = [&](size_t line, double from, double to) {
            const auto it = firstAtLine.find(line);
            if (it == firstAtLine.end() || from < it->second) {
                firstAtLine[line] = from;
            }
            const auto end = lastAtLine.find(line);
            if (end == lastAtLine.end() || to > end->second) {
                lastAtLine[line] = to;
            }
        };
        for (const Clock& c : chart.clocks) {
            for (const MoveSegment& m : c.moves) note(m.line, m.masterStartMs, m.masterEndMs);
            for (const SizeSegment& s : c.sizes) note(s.line, s.masterStartMs, s.masterEndMs);
            for (const WindowParamSegment& p : c.winParams) {
                note(p.line, p.masterStartMs, p.masterEndMs);
            }
            for (const ObjectParamSegment& p : c.objParams) {
                note(p.line, p.masterStartMs, p.masterEndMs);
            }
            for (const ObjectShowSegment& s : c.shows) note(s.line, s.masterStartMs, s.masterEndMs);
            for (const ParamSegment& p : c.params) note(p.line, p.startMs, p.endMs);
        }
        for (HandlerEvent& ev : chart.handlerEvents) {
            ev.timeMs = 0.0;
            ev.endMs = 0.0;
            if (ev.block <= 0 || static_cast<size_t>(ev.block) > blockLines.size()) {
                continue;
            }
            const std::pair<size_t, size_t>& span =
                blockLines[static_cast<size_t>(ev.block - 1)];
            bool any = false;
            double last = 0.0;
            for (const auto& one : firstAtLine) {
                if (one.first < span.first || one.first > span.second) {
                    continue;
                }
                if (!any || one.second < ev.timeMs) {
                    ev.timeMs = one.second;
                }
                const auto end = lastAtLine.find(one.first);
                const double stop = (end == lastAtLine.end()) ? one.second : end->second;
                if (!any || stop > last) {
                    last = stop;
                }
                any = true;
            }
            // The other end of the same block, and only for an event that runs:
            // a method or a `<compile=tween>` verb is driven while the playhead is
            // inside [start, end), and the block is the one thing in the language
            // that already says how long something lasts. An event that happens at
            // one moment would be lying if it claimed a span, so it keeps
            // end == start.
            const bool runs = !ev.methodName.empty() || ev.opcode == 2 || ev.opcode == 4;
            if (runs && any && last > ev.timeMs) {
                ev.endMs = last;
            }
        }
    }

    // Advice, not failure: the chart is built, so this is the only moment where
    // a plugin that was declared and never used can still be mentioned.
    plugins::ReportUnused(chart.plugins);

    return true;
}

// The whole front end over text already in memory. Used by the self test and by
// anything that generates a chart without writing a file first.
bool ParseChartSource(const std::wstring& text, const std::wstring& path,
                      Chart& chart, std::wstring& error) {
    preproc::Result source;
    if (!preproc::RunText(text, path, source, error)) {
        return false;
    }
    g_lineOrigins = &source.origins;
    g_modules = &source;
    const bool ok = ParseChartText(source.text, chart, error);
    if (ok) {
        // Bytes plugins emitted while baking belong to the chart, not to the host:
        // the host is a scratchpad that the next parse reuses.
        chart.pluginChunks = plugins::Chunks();
    }
    g_modules = nullptr;
    g_lineOrigins = nullptr;
    return ok;
}

bool LoadChartFile(const std::wstring& path, Chart& chart, std::wstring& error) {
    // The language front end: #module / #include / #define / using are resolved
    // before a single statement is parsed. The parser below therefore only ever
    // sees plain statements, and knows nothing about modules.
    preproc::Result source;
    if (!preproc::Run(path, source, error)) {
        WriteErrorFile(path, error);
        return false;
    }

    g_lineOrigins = &source.origins;
    g_modules = &source;
    const bool parsed = ParseChartText(source.text, chart, error);
    if (parsed) {
        chart.pluginChunks = plugins::Chunks();
    }
    g_modules = nullptr;
    g_lineOrigins = nullptr;
    if (!parsed) {
        WriteErrorFile(path, error);
        return false;
    }
    chart.sourcePath = path;

    // Image fills are resolved relative to the chart file. Absolute paths are
    // accepted; they are merely discouraged because they do not travel with the
    // chart. A missing image is a warning, never a fatal parse error.
    size_t slash = path.find_last_of(L"\\/");
    const std::wstring dir = (slash == std::wstring::npos) ? L"" : path.substr(0, slash);
    static std::map<std::wstring, bool> warnedImages;
    for (ChartObject& obj : chart.objects) {
        if (obj.fillKind != FillKind::Image || obj.imagePath.empty()) {
            continue;
        }
        bool absolute = (obj.imagePath.size() >= 2 &&
                         ((obj.imagePath[0] == L'\\' && obj.imagePath[1] == L'\\') ||
                          (obj.imagePath.size() >= 3 && obj.imagePath[1] == L':' &&
                           (obj.imagePath[2] == L'\\' || obj.imagePath[2] == L'/'))));
        std::wstring full = obj.imagePath;
        if (!absolute && !dir.empty()) {
            full = platform::JoinPath(dir, obj.imagePath);
        }
        full = platform::AbsolutePath(full);
        if (!platform::FileExists(full)) {
            if (warnedImages.find(full) == warnedImages.end()) {
                warnedImages[full] = true;
                WarnStderr(L"[WARN] 图片不存在: " + full);
            }
        }
        obj.imagePath = full;
    }

    // A chart that parses again should not leave a stale report behind.
    platform::RemoveFile(ErrorFilePath(path));
    return true;
}

ChartSample SampleChartDepth(const Chart& chart, double tMs, int windowIndex, int depth);
ObjectScreenBox ObjectScreenBoxDepth(const Chart& chart, double tMs, int objectIndex, int depth);

namespace {

// Screen box in px, so percent values can be read back into fractions.
struct ScreenBox {
    double left = 0.0, top = 0.0, w = 1.0, h = 1.0;
};

const ScreenBox& Screen() {
    static const ScreenBox box = [] {
        platform::Rect vs = platform::VirtualScreenRect();
        ScreenBox b;
        b.left = static_cast<double>(vs.left);
        b.top = static_cast<double>(vs.top);
        b.w = static_cast<double>(vs.right - vs.left);
        b.h = static_cast<double>(vs.bottom - vs.top);
        if (b.w < 1.0) {
            b.w = 1.0;
        }
        if (b.h < 1.0) {
            b.h = 1.0;
        }
        return b;
    }();
    return box;
}

// <reference=N> frame: the rect of window N at this instant, in px.
struct LocalFrame {
    bool   ok = false;
    double left = 0.0;
    double top = 0.0;
    double w = 0.0;
    double h = 0.0;
    // Reference point inside the rect, relative to left/top. The screen frame
    // pins it to (0, 0); an ordinary window defaults to its centre.
    double ax = 0.0;
    double ay = 0.0;
};

LocalFrame FrameOf(const Chart& chart, double tMs, int refIndex, int depth) {
    LocalFrame f;
    if (refIndex < 0) {
        return f;
    }
    if (refIndex == kScreenRef) {
        // screen == window(-1): the virtual desktop, origin fixed at top-left.
        f.ok = true;
        f.left = Screen().left;
        f.top = Screen().top;
        f.w = Screen().w;
        f.h = Screen().h;
        f.ax = 0.0;
        f.ay = 0.0;
        return f;
    }

    const ChartSample rs = SampleChartDepth(chart, tMs, refIndex, depth + 1);
    double cx = 0.0, cy = 0.0, w = 0.0, h = 0.0;
    bool haveX = false, haveY = false, haveW = false, haveH = false;

    if (rs.hasSize) {
        w = rs.size.cx;
        h = rs.size.cy;
        haveW = haveH = true;
    }
    if (rs.hasPosition) {
        cx = rs.center.x;
        cy = rs.center.y;
        haveX = haveY = true;
    } else {
        if (rs.hasX) { cx = rs.x; haveX = true; }
        if (rs.hasY) { cy = rs.y; haveY = true; }
    }

    // Whatever the motion did not say yet comes from the window's declared state.
    if (!haveW || !haveH || !haveX || !haveY) {
        if (const ChartWindow* w0 = chart.WindowAt(refIndex)) {
            if (!haveW || !haveH) {
                w = static_cast<double>(w0->width);
                h = static_cast<double>(w0->height);
                haveW = haveH = true;
            }
            if (!haveX || !haveY) {
                cx = static_cast<double>(w0->x) + w / 2.0;
                cy = static_cast<double>(w0->y) + h / 2.0;
                haveX = haveY = true;
            }
        }
    }

    if (!haveW || !haveH || !haveX || !haveY || w <= 0.0 || h <= 0.0) {
        return f;
    }
    f.ok = true;
    f.w = w;
    f.h = h;
    f.left = cx - w / 2.0;
    f.top = cy - h / 2.0;
    f.ax = w / 2.0;
    f.ay = h / 2.0;
    if (const ChartWindow* w0 = chart.WindowAt(refIndex)) {
        f.ax = w0->anchorX * w;
        f.ay = w0->anchorY * h;
    }
    return f;
}

// <reference=N> means "the reference window's position plus this offset": the
// written value is an offset from the reference window's centre, in the chart's
// own unit (percent = a fraction of the screen, px = pixels). Sizes are not
// positions, so they stay absolute.
double LocalToScreenX(const Chart& chart, const LocalFrame& f, double x) {
    if (!f.ok) {
        return x;
    }
    if (chart.coords == CoordUnits::Percent) {
        return f.left + f.ax + (x - Screen().left);
    }
    return f.left + f.ax + x;
}

double LocalToScreenY(const Chart& chart, const LocalFrame& f, double y) {
    if (!f.ok) {
        return y;
    }
    if (chart.coords == CoordUnits::Percent) {
        return f.top + f.ay + (y - Screen().top);
    }
    return f.top + f.ay + y;
}

// Sizes keep their own (absolute) meaning under a reference frame.
double LocalToScreenW(const Chart&, const LocalFrame&, double w) {
    return w;
}

double LocalToScreenH(const Chart&, const LocalFrame&, double h) {
    return h;
}

// A coordinate system resolved to a point in screen pixels. Screen is the
// virtual desktop's top-left, a window is its anchor (centre by default), an
// object is its centre.
struct CoordOrigin {
    bool   ok = false;
    double x = 0.0;
    double y = 0.0;
};

CoordOrigin OriginOf(const Chart& chart, double tMs, const CoordSystem& system, int depth) {
    CoordOrigin out;
    if (depth > 8) {
        return out;
    }
    if (system.kind == CoordKind::Screen) {
        out.ok = true;
        out.x = Screen().left;
        out.y = Screen().top;
        return out;
    }
    if (system.kind == CoordKind::Window) {
        const LocalFrame f = FrameOf(chart, tMs, system.index, depth + 1);
        if (f.ok) {
            out.ok = true;
            out.x = f.left + f.ax;
            out.y = f.top + f.ay;
        }
        return out;
    }
    const ObjectScreenBox box = ObjectScreenBoxDepth(chart, tMs, system.index, depth + 1);
    if (box.ok) {
        out.ok = true;
        out.x = box.x + box.width / 2.0;
        out.y = box.y + box.height / 2.0;
    }
    return out;
}

// Written value (already converted to screen px at parse time) -> position in
// the given system. Screen keeps it as is; relative systems add the offset to
// the origin. `percent` values were converted against the virtual screen, so
// the offset is (value - screen origin) in every case.
double InSystemX(const Chart& chart, const CoordOrigin& origin, double px) {
    const double offset =
        (chart.coords == CoordUnits::Percent) ? (px - Screen().left) : px;
    return origin.x + offset;
}

double InSystemY(const Chart& chart, const CoordOrigin& origin, double px) {
    const double offset =
        (chart.coords == CoordUnits::Percent) ? (px - Screen().top) : px;
    return origin.y + offset;
}

// How far a pair has travelled at this instant, and what that means on the
// local clock. `w` is the share of side B (0 = only A, 1 = only B). False when
// the pair's clock is not running now, in which case the pair has no say and
// the plain animation speaks.
bool BlendPhase(const Chart& chart, const TransformSegment& tr, const BlendTrack& track,
                double tMs, double& w, double& local) {
    local = tMs;
    if (tr.clock != 0) {
        const Clock* tc = nullptr;
        for (const Clock& c : chart.clocks) {
            if (c.number == tr.clock) {
                tc = &c;
                break;
            }
        }
        if (!tc || tMs < tc->startMs || tMs >= tc->endMs) {
            return false;
        }
        local = ClockLocalMs(*tc, tMs, chart.bpm);
    }
    double lo = (track.kind == BlendKind::WindowPosition) ? track.a.move.masterStartMs
                : (track.kind == BlendKind::WindowAxis) ? track.a.win.masterStartMs
                                                        : track.a.param.masterStartMs;
    double hi = (track.kind == BlendKind::WindowPosition) ? track.a.move.masterEndMs
                : (track.kind == BlendKind::WindowAxis) ? track.a.win.masterEndMs
                                                        : track.a.param.masterEndMs;
    const Group* g = (tr.group != 0) ? chart.FindGroup(tr.group) : nullptr;
    if (g) {
        lo = g->startMs;
        hi = g->endMs;
    }
    const double span = hi - lo;
    const double p = (span > 0.0) ? std::clamp((tMs - lo) / span, 0.0, 1.0) : 1.0;
    if (tr.overlay <= 1e-9) {
        w = (p >= tr.offset) ? 1.0 : 0.0;
    } else {
        const double half = tr.overlay * 0.5;
        w = std::clamp((p - (tr.offset - half)) / tr.overlay, 0.0, 1.0);
    }
    // A group's curve shapes the crossfade as well as its members' progress: if
    // the group asked for a curve, that curve decides where the blend is; a group
    // with no curve blends linearly.
    if (g && g->curve.fn != nullptr) {
        w = EaseProgress(g->curve, w);
    }
    return true;
}

} // namespace

// Reference windows ask for another window's sample at the same instant, and a
// single sample at one instant is asked for many times (every move with
// <reference=N> resolves it again). A one-instant memo keeps that from turning
// into O(moves^2) work; it is thrown away as soon as the instant changes.
namespace {
struct SampleMemo {
    const Chart* chart;
    double       t;
    int          index;
    ChartSample  sample;
};
thread_local std::vector<SampleMemo> g_sampleMemo;
} // namespace

ChartSample SampleChartDepth(const Chart& chart, double tMs, int windowIndex, int depth) {
    ChartSample out{};
    if (depth > 8) {
        return out;   // reference chain guard, a chart cannot nest deeper than this
    }
    if (depth == 0) {
        // A top-level query starts a fresh instant: anything cached belongs to
        // the previous chart or the previous time and must not be reused.
        g_sampleMemo.clear();
    }
    for (const SampleMemo& m : g_sampleMemo) {
        if (m.chart == &chart && m.index == windowIndex && m.t == tMs) {
            return m.sample;
        }
    }

    // Statements speak only for the windows they target; an empty list means
    // the main window (index 0).
    const auto TargetsWindow = [windowIndex](const std::vector<int>& ws) {
        if (ws.empty()) {
            return windowIndex == 0;
        }
        for (const int w : ws) {
            if (w == windowIndex) {
                return true;
            }
        }
        return false;
    };

    // Clocks are applied from the lowest priority up, so a higher priority clock
    // overwrites whatever the lower ones produced. Equal priorities keep the
    // declaration order: the clock written later wins.
    std::vector<const Clock*> ordered;
    ordered.reserve(chart.clocks.size());
    for (const Clock& c : chart.clocks) {
        ordered.push_back(&c);
    }
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const Clock* a, const Clock* b) { return a->priority < b->priority; });

    for (const Clock* cp : ordered) {
        const Clock& c = *cp;
        double local = tMs;
        if (c.number != 0) {
            // A sub clock only exists inside its window. Statements that run past
            // the window are cut there, they never play.
            if (tMs < c.startMs || tMs >= c.endMs) {
                continue;
            }
            local = ClockLocalMs(c, tMs, chart.bpm);
        }

        // A group owns a timeline of its own: eased group progress picks a master
        // time, which is mapped back into this clock's local time. Every member
        // is looked up there, so members of different lengths move as one gesture.
        auto GroupLocal = [&](const Group& g) -> double {
            const double span = g.endMs - g.startMs;
            if (span <= 0.0) {
                return local;
            }
            const double f = EaseProgress(g.curve, (tMs - g.startMs) / span);
            const double master = g.startMs + f * span;
            if (c.number == 0) {
                // Master clock: master time and local time are the same axis, and
                // easing may push it before 0 (that is the overshoot).
                return master - c.startMs;
            }
            return ClockLocalMs(c, master, chart.bpm);
        };

        // Position: inside a segment follow the Bezier curve, otherwise hold the
        // last point that was reached.
        bool wrotePosition = false;
        for (const MoveSegment& m : c.moves) {
            if (!TargetsWindow(m.windows)) {
                continue;
            }
            const LocalFrame frame =
                (!m.hasTransform && m.reference >= 0)
                    ? FrameOf(chart, tMs, m.reference, depth)
                    : LocalFrame{};
            // Places a written point (screen px, as converted at parse time).
            // With <transform> the origin slides from the start system to the
            // end system as the curve advances, so the path starts where the
            // start frame says and lands where the end frame says.
            const auto Place = [&](double x, double y, double u) -> platform::Point {
                if (m.hasTransform) {
                    CoordOrigin a = OriginOf(chart, tMs, m.fromCoord, depth);
                    CoordOrigin b = OriginOf(chart, tMs, m.toCoord, depth);
                    if (!a.ok) {
                        a = b;
                    }
                    if (!b.ok) {
                        b = a;
                    }
                    if (a.ok) {
                        const double f = std::clamp(u, 0.0, 1.0);
                        CoordOrigin mixed;
                        mixed.ok = true;
                        mixed.x = a.x + (b.x - a.x) * f;
                        mixed.y = a.y + (b.y - a.y) * f;
                        x = InSystemX(chart, mixed, x);
                        y = InSystemY(chart, mixed, y);
                    }
                } else if (frame.ok) {
                    x = LocalToScreenX(chart, frame, x);
                    y = LocalToScreenY(chart, frame, y);
                }
                platform::Point p{};
                p.x = static_cast<int>(std::llround(x));
                p.y = static_cast<int>(std::llround(y));
                out.hasExactCenter = true;
                out.exactCenterX = x;
                out.exactCenterY = y;
                return p;
            };
            const Group* g = (m.group != 0) ? chart.FindGroup(m.group) : nullptr;
            double lt = local;
            if (g) {
                if (tMs < g->startMs) {
                    continue;   // the group has not begun
                }
                out.hasPosition = true;
                wrotePosition = true;
                if (tMs >= g->endMs) {
                    const platform::Point p = Place(static_cast<double>(m.points.back().x),
                                          static_cast<double>(m.points.back().y), 1.0);
                    out.center = p;
                    continue;
                }
                lt = GroupLocal(*g);   // may run past the segment on purpose
            } else {
                if (local < m.startMs) {
                    break;
                }
                out.hasPosition = true;
                wrotePosition = true;
                if (local >= m.endMs) {
                    const platform::Point p = Place(static_cast<double>(m.points.back().x),
                                          static_cast<double>(m.points.back().y), 1.0);
                    out.center = p;
                    continue;
                }
            }
            const double span = m.endMs - m.startMs;
            double u = (span > 0.0) ? (lt - m.startMs) / span : 1.0;
            if (g) {
                // Only a statement that fills the whole group may run past its own
                // ends (that is the overshoot); a shorter member holds its endpoint.
                const bool whole = std::fabs(m.masterStartMs - g->startMs) < 0.5 &&
                                   std::fabs(m.masterEndMs - g->endMs) < 0.5;
                if (!whole) {
                    u = std::clamp(u, 0.0, 1.0);
                }
            }
            double x = 0.0;
            double y = 0.0;
            EvaluateBezier(m.points, u, x, y);
            wrotePosition = true;
            out.center = Place(x, y, u);
        }

        // Size: linear between the two declared sizes, held afterwards.
        for (const SizeSegment& s : c.sizes) {
            if (!TargetsWindow(s.windows)) {
                continue;
            }
            const LocalFrame frame =
                (s.reference >= 0) ? FrameOf(chart, tMs, s.reference, depth) : LocalFrame{};
            const Group* g = (s.group != 0) ? chart.FindGroup(s.group) : nullptr;
            auto EmitSize = [&](double w, double h) {
                if (frame.ok) {
                    w = LocalToScreenW(chart, frame, w);
                    h = LocalToScreenH(chart, frame, h);
                }
                out.hasExactSize = true;
                out.exactSizeW = w;
                out.exactSizeH = h;
                out.size.cx = static_cast<int>(std::llround(w));
                out.size.cy = static_cast<int>(std::llround(h));
            };
            double lt = local;
            if (g) {
                if (tMs < g->startMs) {
                    continue;
                }
                out.hasSize = true;
                if (tMs >= g->endMs) {
                    EmitSize(static_cast<double>(s.to.cx), static_cast<double>(s.to.cy));
                    continue;
                }
                lt = GroupLocal(*g);
            } else {
                if (local < s.startMs) {
                    break;
                }
                out.hasSize = true;
                if (local >= s.endMs) {
                    EmitSize(static_cast<double>(s.to.cx), static_cast<double>(s.to.cy));
                    continue;
                }
            }
            const double span = s.endMs - s.startMs;
            double u = (span > 0.0) ? (lt - s.startMs) / span : 1.0;
            if (g) {
                const bool whole = std::fabs(s.masterStartMs - g->startMs) < 0.5 &&
                                   std::fabs(s.masterEndMs - g->endMs) < 0.5;
                if (!whole) {
                    u = std::clamp(u, 0.0, 1.0);
                }
            }
            double w = static_cast<double>(s.from.cx) +
                       (static_cast<double>(s.to.cx) - s.from.cx) * u;
            double h = static_cast<double>(s.from.cy) +
                       (static_cast<double>(s.to.cy) - s.from.cy) * u;
            EmitSize(w, h);
        }
        // Mirror this clock's centre into the per-axis fields only when this clock
        // actually produced a position; a later clock that only tweaks bpm must not
        // wipe what an animateParameter track put into x / y.
        if (wrotePosition) {
            out.hasX = true;
            out.hasY = true;
            out.x = out.hasExactCenter ? out.exactCenterX : static_cast<double>(out.center.x);
            out.y = out.hasExactCenter ? out.exactCenterY : static_cast<double>(out.center.y);
        }

        // animateParameter tracks override the property they animate, but only
        // while they are running; outside their span move/size speak again.
        for (const WindowParamSegment& p : c.winParams) {
            if (p.window != windowIndex) {
                continue;
            }
            const Group* pg = (p.group != 0) ? chart.FindGroup(p.group) : nullptr;
            double lt = local;
            if (pg) {
                if (tMs < pg->startMs) {
                    continue;
                }
                lt = (tMs < pg->endMs) ? GroupLocal(*pg) : p.endMs;
            } else {
                if (local < p.startMs || local >= p.endMs) {
                    continue;
                }
            }
            const double span = p.endMs - p.startMs;
            double u = (span > 0.0) ? (lt - p.startMs) / span : 1.0;
            u = std::clamp(u, 0.0, 1.0);
            double value = p.from + (p.to - p.from) * u;
            if (p.hasTransform && (p.prop == WindowParamProp::X ||
                                   p.prop == WindowParamProp::Y)) {
                CoordOrigin a = OriginOf(chart, tMs, p.fromCoord, depth);
                CoordOrigin b = OriginOf(chart, tMs, p.toCoord, depth);
                if (!a.ok) {
                    a = b;
                }
                if (!b.ok) {
                    b = a;
                }
                if (a.ok) {
                    CoordOrigin mixed;
                    mixed.ok = true;
                    mixed.x = a.x + (b.x - a.x) * u;
                    mixed.y = a.y + (b.y - a.y) * u;
                    value = (p.prop == WindowParamProp::X) ? InSystemX(chart, mixed, value)
                                                           : InSystemY(chart, mixed, value);
                }
            } else if (p.reference >= 0) {
                const LocalFrame frame = FrameOf(chart, tMs, p.reference, depth);
                if (frame.ok) {
                    if (p.prop == WindowParamProp::X) {
                        value = LocalToScreenX(chart, frame, value);
                    } else if (p.prop == WindowParamProp::Y) {
                        value = LocalToScreenY(chart, frame, value);
                    } else if (p.prop == WindowParamProp::Width) {
                        value = LocalToScreenW(chart, frame, value);
                    } else {
                        value = LocalToScreenH(chart, frame, value);
                    }
                }
            }
            if (p.prop == WindowParamProp::X || p.prop == WindowParamProp::Y) {
                if (p.prop == WindowParamProp::X) {
                    out.hasX = true;
                    out.x = value;
                } else {
                    out.hasY = true;
                    out.y = value;
                }
            } else {
                out.hasSize = true;
                if (p.prop == WindowParamProp::Width) {
                    out.size.cx = static_cast<int>(std::llround(value));
                } else {
                    out.size.cy = static_cast<int>(std::llround(value));
                }
            }
        }

    }

    // transform(…) { A } { B }: for every track whose target is this window, the
    // result leaves A and enters B around `offset`, across a zone `overlay` wide,
    // eased by the group's tangent. A pair can carry several tracks, so a window
    // takes every track that names it and nothing else.
    for (const TransformSegment& tr : chart.transforms) {
        bool any = false;
        double bx = 0.0;
        double by = 0.0;
        for (const BlendTrack& track : tr.tracks) {
            if (track.kind != BlendKind::WindowPosition || track.index != windowIndex) {
                continue;
            }
            double w = 0.0;
            double local = 0.0;
            if (!BlendPhase(chart, tr, track, tMs, w, local)) {
                continue;
            }
            const auto PositionOf = [&](const MoveSegment& m, const CoordSystem& cs) {
                const double span = m.endMs - m.startMs;
                double u = (span > 0.0) ? (local - m.startMs) / span : 1.0;
                u = std::clamp(u, 0.0, 1.0);
                double x = 0.0;
                double y = 0.0;
                EvaluateBezier(m.points, u, x, y);
                if (cs.kind != CoordKind::Screen) {
                    const CoordOrigin o = OriginOf(chart, tMs, cs, depth + 1);
                    if (o.ok) {
                        x = InSystemX(chart, o, x);
                        y = InSystemY(chart, o, y);
                    }
                }
                return std::pair<double, double>{ x, y };
            };
            const auto pa = PositionOf(track.a.move, track.coordA);
            const auto pb = PositionOf(track.b.move, track.coordB);
            bx = pa.first + (pb.first - pa.first) * w;
            by = pa.second + (pb.second - pa.second) * w;
            any = true;
        }
        if (any) {
            out.hasPosition = true;
            out.hasX = true;
            out.hasY = true;
            out.x = bx;
            out.y = by;
            out.center.x = static_cast<int>(std::llround(bx));
            out.center.y = static_cast<int>(std::llround(by));
        }
    }

    // A pair may also drive one axis of this window on its own, written as
    // `animateParameter(parameter: x / y)`. Same crossing, same meeting point:
    // each side is read in its own system, the two ends meet in screen pixels, and
    // only the axis the track names is written back -- the other keeps whatever
    // the clocks and plain animations said.
    for (const TransformSegment& tr : chart.transforms) {
        for (const BlendTrack& track : tr.tracks) {
            if (track.kind != BlendKind::WindowAxis || track.index != windowIndex) {
                continue;
            }
            double w = 0.0;
            double local = 0.0;
            if (!BlendPhase(chart, tr, track, tMs, w, local)) {
                continue;
            }
            const bool xAxis = (track.prop == ObjectParamProp::X);
            const auto SidePx = [&](const WindowParamSegment& p, const CoordSystem& cs) {
                const double span = p.endMs - p.startMs;
                double u = (span > 0.0) ? (local - p.startMs) / span : 1.0;
                u = std::clamp(u, 0.0, 1.0);
                double value = p.from + (p.to - p.from) * u;
                if (cs.kind != CoordKind::Screen) {
                    const CoordOrigin o = OriginOf(chart, tMs, cs, depth + 1);
                    if (o.ok) {
                        value = xAxis ? InSystemX(chart, o, value) : InSystemY(chart, o, value);
                    }
                }
                return value;
            };
            const double pa = SidePx(track.a.win, track.coordA);
            const double pb = SidePx(track.b.win, track.coordB);
            const double px = pa + (pb - pa) * w;
            if (xAxis) {
                out.hasX = true;
                out.x = px;
            } else {
                out.hasY = true;
                out.y = px;
            }
        }
    }

    if (out.hasX && out.hasY) {
        out.hasPosition = true;
        out.center.x = static_cast<int>(std::llround(out.x));
        out.center.y = static_cast<int>(std::llround(out.y));
    }

    for (SampleMemo& m : g_sampleMemo) {
        if (m.chart == &chart && m.t != tMs) {
            g_sampleMemo.clear();
            break;
        }
    }
    if (g_sampleMemo.size() < 64) {
        g_sampleMemo.push_back(SampleMemo{ &chart, tMs, windowIndex, out });
    }
    return out;
}

ChartSample SampleChart(const Chart& chart, double tMs, int windowIndex) {
    return SampleChartDepth(chart, tMs, windowIndex, 0);
}

ObjectGeometry SampleObject(const Chart& chart, double tMs, int objectIndex);

namespace {

double PxOfX(const Chart& chart, double v) {
    return (chart.coords == CoordUnits::Percent) ? Screen().left + v * Screen().w : v;
}

double PxOfY(const Chart& chart, double v) {
    return (chart.coords == CoordUnits::Percent) ? Screen().top + v * Screen().h : v;
}

} // namespace

ObjectGeometry SampleObjectDepth(const Chart& chart, double tMs, int objectIndex, int depth) {
    ObjectGeometry out;
    const ChartObject* obj = chart.FindObject(objectIndex);
    if (!obj) {
        return out;
    }
    out.x = obj->x - obj->anchorX * obj->width;
    out.y = obj->y - obj->anchorY * obj->height;
    out.width = obj->width;
    out.height = obj->height;
    out.xPercent = obj->xPercent;
    out.yPercent = obj->yPercent;
    out.wPercent = obj->wPercent;
    out.hPercent = obj->hPercent;
    out.scale = obj->scale;
    out.degree = obj->degree;
    out.transparent = obj->transparent;
    out.centerX = obj->centerX;
    out.centerY = obj->centerY;
    out.shapeWidth = obj->shapeWidth;
    out.shapeHeight = obj->shapeHeight;
    out.shapeWidthPercent = obj->hasShapeWidth ? obj->shapeWidthPercent : obj->wPercent;
    out.shapeHeightPercent = obj->hasShapeHeight ? obj->shapeHeightPercent : obj->hPercent;
    out.hasShapeWidth = obj->hasShapeWidth;
    out.hasShapeHeight = obj->hasShapeHeight;
    out.shapeRadius = obj->shapeRadius;
    out.shapeRadiusPercent = obj->shapeRadiusPercent;
    out.shapeRadiusSet = obj->hasShapeRadius;

    // Where the object lives: an explicit system (screen / window / object) or
    // the client box of the window that shows it (the original behaviour).
    LocalFrame home{};
    CoordOrigin base{};
    if (obj->freeSpace) {
        base = OriginOf(chart, tMs, obj->space, depth + 1);
        if (!base.ok) {
            base.ok = true;   // a broken reference falls back to the screen frame
            base.x = Screen().left;
            base.y = Screen().top;
        }
    } else {
        home = FrameOf(chart, tMs, obj->window, depth + 1);
    }

    bool xPct = obj->xPercent;
    bool yPct = obj->yPercent;
    bool wPct = obj->wPercent;
    bool hPct = obj->hPercent;
    const auto SX = [&](double v, bool pct) {
        if (obj->freeSpace) {
            return InSystemX(chart, base, PxOfX(chart, v));
        }
        return home.ok ? home.left + (pct ? v * home.w : v) : PxOfX(chart, v);
    };
    const auto SY = [&](double v, bool pct) {
        if (obj->freeSpace) {
            return InSystemY(chart, base, PxOfY(chart, v));
        }
        return home.ok ? home.top + (pct ? v * home.h : v) : PxOfY(chart, v);
    };
    const auto SW = [&](double v, bool pct) {
        if (obj->freeSpace) {
            return pct ? v * Screen().w : v;
        }
        if (!home.ok) {
            return pct ? v * Screen().w : v;
        }
        return pct ? v * home.w : v;
    };
    const auto SH = [&](double v, bool pct) {
        if (obj->freeSpace) {
            return pct ? v * Screen().h : v;
        }
        if (!home.ok) {
            return pct ? v * Screen().h : v;
        }
        return pct ? v * home.h : v;
    };

    out.hasBox = true;
    out.boxWidth = SW(out.width, wPct);
    out.boxHeight = SH(out.height, hPct);
    double sx = SX(out.x, xPct);
    double sy = SY(out.y, yPct);

    std::vector<const Clock*> ordered;
    ordered.reserve(chart.clocks.size());
    for (const Clock& c : chart.clocks) {
        ordered.push_back(&c);
    }
    std::stable_sort(ordered.begin(), ordered.end(),
                     [](const Clock* a, const Clock* b) { return a->priority < b->priority; });

    for (const Clock* cp : ordered) {
        const Clock& c = *cp;
        double local = tMs;
        if (c.number != 0) {
            if (tMs < c.startMs || tMs >= c.endMs) {
                continue;
            }
            local = ClockLocalMs(c, tMs, chart.bpm);
        }

        auto GroupLocal = [&](const Group& g) -> double {
            const double span = g.endMs - g.startMs;
            if (span <= 0.0) {
                return local;
            }
            const double f = EaseProgress(g.curve, (tMs - g.startMs) / span);
            const double master = g.startMs + f * span;
            if (c.number == 0) {
                return master - c.startMs;
            }
            return ClockLocalMs(c, master, chart.bpm);
        };

        for (const ObjectParamSegment& p : c.objParams) {
            if (p.object != objectIndex) {
                continue;
            }
            const Group* pg = (p.group != 0) ? chart.FindGroup(p.group) : nullptr;
            double lt = local;
            if (pg) {
                if (tMs < pg->startMs) {
                    continue;
                }
                lt = (tMs < pg->endMs) ? GroupLocal(*pg) : p.endMs;
            } else if (local < p.startMs || local >= p.endMs) {
                continue;
            }
            const double span = p.endMs - p.startMs;
            double u = (span > 0.0) ? (lt - p.startMs) / span : 1.0;
            u = std::clamp(u, 0.0, 1.0);
            const double value = p.from + (p.to - p.from) * u;

            // A track can carry its own <transform>: x and y may then land in
            // different systems, so each axis resolves its own origin here.
            CoordOrigin mixed{};
            if (p.hasTransform) {
                CoordOrigin a = OriginOf(chart, tMs, p.fromCoord, depth + 1);
                CoordOrigin b = OriginOf(chart, tMs, p.toCoord, depth + 1);
                if (!a.ok) {
                    a = b;
                }
                if (!b.ok) {
                    b = a;
                }
                if (a.ok) {
                    mixed.ok = true;
                    mixed.x = a.x + (b.x - a.x) * u;
                    mixed.y = a.y + (b.y - a.y) * u;
                }
            }

            switch (p.prop) {
            case ObjectParamProp::X:
                out.xPercent = p.percent;
                xPct = p.percent;
                out.x = value - obj->anchorX * out.width;
                sx = mixed.ok ? InSystemX(chart, mixed, PxOfX(chart, value)) -
                                    obj->anchorX * SW(out.width, xPct)
                              : SX(out.x, xPct);
                break;
            case ObjectParamProp::Y:
                out.yPercent = p.percent;
                yPct = p.percent;
                out.y = value - obj->anchorY * out.height;
                sy = mixed.ok ? InSystemY(chart, mixed, PxOfY(chart, value)) -
                                    obj->anchorY * SH(out.height, yPct)
                              : SY(out.y, yPct);
                break;
            case ObjectParamProp::Width: {
                const double ax = out.x + obj->anchorX * out.width;
                out.width = value;
                wPct = p.percent;
                out.wPercent = wPct;
                out.x = ax - obj->anchorX * out.width;
                out.boxWidth = SW(value, wPct);
                sx = SX(out.x, xPct);
                break;
            }
            case ObjectParamProp::Height: {
                const double ay = out.y + obj->anchorY * out.height;
                out.height = value;
                hPct = p.percent;
                out.hPercent = hPct;
                out.y = ay - obj->anchorY * out.height;
                out.boxHeight = SH(value, hPct);
                sy = SY(out.y, yPct);
                break;
            }
            case ObjectParamProp::Scale:
                out.scale = value;
                break;
            case ObjectParamProp::Degree:
                out.degree = value;
                break;
            case ObjectParamProp::Transparent:
                out.transparent = std::clamp(value, 0.0, 1.0);
                break;
            case ObjectParamProp::ShapeWidth:
                out.shapeWidth = value;
                out.shapeWidthPercent = p.percent;
                out.hasShapeWidth = true;
                break;
            case ObjectParamProp::ShapeHeight:
                out.shapeHeight = value;
                out.shapeHeightPercent = p.percent;
                out.hasShapeHeight = true;
                break;
            case ObjectParamProp::ShapeRadius:
                out.shapeRadius = value;
                out.shapeRadiusPercent = p.percent;
                out.shapeRadiusSet = true;
                break;
            case ObjectParamProp::ShapeGen: {
                bool seen = false;
                for (auto& entry : out.genParams) {
                    if (entry.first == p.genParam) {
                        entry.second = value;   // a later clock wins, as above
                        seen = true;
                        break;
                    }
                }
                if (!seen) {
                    out.genParams.push_back({p.genParam, value});
                }
                break;
            }
            case ObjectParamProp::ShapeGroup:
                // The whole outline morphs. `u` is the blend, not a number: the
                // two ends live in chart.shapeStates, baked at parse time.
                out.morphOn = true;
                out.morphA = p.stateA;
                out.morphB = p.stateB;
                out.morphT = u;
                out.morphMethod = p.method;
                out.morphCache = p.cache.get();
                break;
            }
        }
    }

    // A transform pair drives this object's x or y just as it drives a window.
    // Each side is read in its own system -- that is what a pair is for -- so the
    // two ends meet in screen pixels, where they are comparable, and the blend is
    // carried back into the object's own unit afterwards. A side names a frame,
    // not a unit: the number keeps the object's own unit and is placed in that
    // frame, which is exactly what "read in another system" means.
    const double homeX = obj->freeSpace ? base.x : home.left;
    const double homeY = obj->freeSpace ? base.y : home.top;
    const auto FrameShiftX = [&](const CoordSystem& cs, bool hasSystem) {
        if (!hasSystem || cs.kind == CoordKind::Screen) {
            return 0.0;
        }
        const CoordOrigin o = OriginOf(chart, tMs, cs, depth + 1);
        return o.ok ? o.x - homeX : 0.0;
    };
    const auto FrameShiftY = [&](const CoordSystem& cs, bool hasSystem) {
        if (!hasSystem || cs.kind == CoordKind::Screen) {
            return 0.0;
        }
        const CoordOrigin o = OriginOf(chart, tMs, cs, depth + 1);
        return o.ok ? o.y - homeY : 0.0;
    };
    const auto ValueOf = [&](const ObjectParamSegment& p, double local) {
        const double span = p.endMs - p.startMs;
        double u = (span > 0.0) ? (local - p.startMs) / span : 1.0;
        u = std::clamp(u, 0.0, 1.0);
        return p.from + (p.to - p.from) * u;
    };
    // Screen pixel back to the number SX/SY would turn into that pixel.
    const auto UnX = [&](double px) {
        if (obj->freeSpace) {
            return (chart.coords == CoordUnits::Percent) ? (px - base.x) / Screen().w
                                                         : px - base.x;
        }
        if (!home.ok) {
            return (chart.coords == CoordUnits::Percent) ? (px - Screen().left) / Screen().w : px;
        }
        return xPct ? (px - home.left) / home.w : (px - home.left);
    };
    const auto UnY = [&](double px) {
        if (obj->freeSpace) {
            return (chart.coords == CoordUnits::Percent) ? (px - base.y) / Screen().h
                                                         : px - base.y;
        }
        if (!home.ok) {
            return (chart.coords == CoordUnits::Percent) ? (px - Screen().top) / Screen().h : px;
        }
        return yPct ? (px - home.top) / home.h : (px - home.top);
    };
    for (const TransformSegment& tr : chart.transforms) {
        for (const BlendTrack& track : tr.tracks) {
            if (track.kind != BlendKind::ObjectParam || track.index != objectIndex) {
                continue;
            }
            double w = 0.0;
            double local = 0.0;
            if (!BlendPhase(chart, tr, track, tMs, w, local)) {
                continue;
            }
            const bool xAxis = (track.prop == ObjectParamProp::X);
            const auto SidePx = [&](const ObjectParamSegment& p, const CoordSystem& cs,
                                    bool hasSystem) {
                const double v = ValueOf(p, local);
                const double px = xAxis ? SX(v, p.percent) : SY(v, p.percent);
                return px + (xAxis ? FrameShiftX(cs, hasSystem) : FrameShiftY(cs, hasSystem));
            };
            const double pa = SidePx(track.a.param, track.coordA, track.sysA);
            const double pb = SidePx(track.b.param, track.coordB, track.sysB);
            const double px = pa + (pb - pa) * w;
            if (xAxis) {
                xPct = obj->xPercent;
                out.xPercent = xPct;
                out.x = UnX(px) - obj->anchorX * out.width;
                sx = SX(out.x, xPct);
            } else {
                yPct = obj->yPercent;
                out.yPercent = yPct;
                out.y = UnY(px) - obj->anchorY * out.height;
                sy = SY(out.y, yPct);
            }
        }
    }

    // Uniform scale. The transform pivots around position.center, and the
    // object is translated afterwards so position.anchor stays put.
    const double scale = std::clamp(out.scale, 0.0, 1000.0);
    out.scale = scale;
    const double baseW = out.width;
    const double baseH = out.height;
    const double anchorX = out.x + obj->anchorX * baseW;
    const double anchorY = out.y + obj->anchorY * baseH;
    out.width = baseW * scale;
    out.height = baseH * scale;
    out.x = anchorX - obj->anchorX * out.width;
    out.y = anchorY - obj->anchorY * out.height;
    sx = SX(out.x, xPct);
    sy = SY(out.y, yPct);
    out.boxWidth = SW(out.width, wPct);
    out.boxHeight = SH(out.height, hPct);

    if (!out.hasShapeWidth) {
        out.shapeWidth = out.width;
        out.shapeWidthPercent = wPct;
    } else {
        out.shapeWidth *= scale;
    }
    if (!out.hasShapeHeight) {
        out.shapeHeight = out.height;
        out.shapeHeightPercent = hPct;
    } else {
        out.shapeHeight *= scale;
    }
    if (!out.shapeRadiusPercent) {
        out.shapeRadius *= scale;
    }

    out.boxX = sx;
    out.boxY = sy;
    return out;
}

ObjectGeometry SampleObject(const Chart& chart, double tMs, int objectIndex) {
    return SampleObjectDepth(chart, tMs, objectIndex, 0);
}

ObjectScreenBox ObjectScreenBoxDepth(const Chart& chart, double tMs, int objectIndex, int depth) {
    ObjectScreenBox box;
    const ObjectGeometry g = SampleObjectDepth(chart, tMs, objectIndex, depth);
    if (!g.hasBox) {
        return box;
    }
    box.ok = true;
    box.x = g.boxX;
    box.y = g.boxY;
    box.width = g.boxWidth;
    box.height = g.boxHeight;
    return box;
}

ObjectScreenBox ObjectScreenBoxAt(const Chart& chart, double tMs, int objectIndex) {
    return ObjectScreenBoxDepth(chart, tMs, objectIndex, 0);
}


std::vector<int> ObjectWindowsAt(const Chart& chart, double tMs, int objectIndex) {
    std::vector<int> windows;
    const ChartObject* obj = chart.FindObject(objectIndex);
    if (!obj) {
        return windows;
    }
    auto addDefault = [&]() {
        if (obj->window >= 0) {
            windows.push_back(obj->window);
        } else {
            for (const ChartWindow& w : chart.windows) {
                windows.push_back(w.index);
            }
        }
    };
    bool anyShow = false;
    for (const Clock& c : chart.clocks) {
        for (const ObjectShowSegment& s : c.shows) {
            if (s.object != objectIndex) {
                continue;
            }
            anyShow = true;
            if (tMs < s.masterStartMs || tMs >= s.masterEndMs) {
                continue;
            }
            if (s.windows.empty()) {
                addDefault();
            } else {
                windows.insert(windows.end(), s.windows.begin(), s.windows.end());
            }
        }
    }
    if (!anyShow) {
        addDefault();   // no showObject: all stage windows unless a legacy home is set
    }
    std::sort(windows.begin(), windows.end());
    windows.erase(std::unique(windows.begin(), windows.end()), windows.end());
    return windows;
}

std::vector<DrawnObject> ObjectsForWindow(const Chart& chart, double tMs, int windowIndex) {
    // Alpha scaled by the object's `transparent`, resolved once per object and
    // handed to the assembler as a lookup instead of a paint routine.
    const PaintLookup paint = [&chart](int colorIndex, double transparent, ColorPaint& dst) {
        const ChartColor* c = chart.FindColor(colorIndex);
        if (c == nullptr) {
            return false;
        }
        const double keep = 1.0 - std::clamp(transparent, 0.0, 1.0);
        dst.kind = c->kind;
        dst.r = c->r;
        dst.g = c->g;
        dst.b = c->b;
        dst.a = static_cast<uint8_t>(std::lround(static_cast<double>(c->a) * keep));
        dst.direction = c->direction;
        dst.controlX = c->controlX;
        dst.controlY = c->controlY;
        dst.stops = c->stops;
        for (ColorStop& s : dst.stops) {
            s.a = static_cast<uint8_t>(std::lround(static_cast<double>(s.a) * keep));
        }
        return true;
    };

    std::vector<DrawnObject> out;
    out.reserve(chart.objects.size());
    for (const ChartObject& o : chart.objects) {
        const std::vector<int> windows = ObjectWindowsAt(chart, tMs, o.index);
        if (std::find(windows.begin(), windows.end(), windowIndex) == windows.end()) {
            continue;
        }
        const ObjectGeometry g = SampleObject(chart, tMs, o.index);

        ObjectFrame f;
        if (o.freeSpace) {
            const ObjectScreenBox box = ObjectScreenBoxDepth(chart, tMs, o.index, 0);
            if (!box.ok) {
                continue;
            }
            f.space = 1;
            f.x = box.x;
            f.y = box.y;
            f.width = box.width;
            f.height = box.height;
        } else {
            f.x = g.x;
            f.y = g.y;
            f.width = g.width;
            f.height = g.height;
            f.xPercent = g.xPercent;
            f.yPercent = g.yPercent;
            f.wPercent = g.wPercent;
            f.hPercent = g.hPercent;
        }
        f.shapeRadius = g.shapeRadius;
        f.shapeRadiusPercent = g.shapeRadiusPercent;
        f.shapeRadiusSet = g.shapeRadiusSet;
        f.hasShapeWidth = g.hasShapeWidth;
        f.hasShapeHeight = g.hasShapeHeight;
        if (g.hasShapeWidth) {
            // A screen-space object's percent shape width is a fraction of the
            // virtual screen, resolved here so the painter never guesses.
            f.shapeWidth = (o.freeSpace && g.shapeWidthPercent) ? g.shapeWidth * Screen().w
                                                               : g.shapeWidth;
            f.shapeWidthPercent = o.freeSpace ? false : g.shapeWidthPercent;
        }
        if (g.hasShapeHeight) {
            f.shapeHeight = (o.freeSpace && g.shapeHeightPercent) ? g.shapeHeight * Screen().h
                                                                 : g.shapeHeight;
            f.shapeHeightPercent = o.freeSpace ? false : g.shapeHeightPercent;
        }
        f.degree = g.degree;
        f.centerX = g.centerX;
        f.centerY = g.centerY;
        f.transparent = g.transparent;
        // An animated generator is re-run here, once per frame: program mode pays a
        // few shape builds instead of storing a table of them (see compiled.cpp for
        // the baked form of the same curve). `morph` lives for this object only and
        // the assembler copies the outline, so the frame owns what it draws.
        std::vector<platform::PathOp> morph;
        if (o.shapeKind == ObjectShapeKind::Path && o.shapeIndex >= 0) {
            if (const ChartShape* shape = chart.FindShape(o.shapeIndex)) {
                // A generator has to be asked even when nothing moves: an
                // `object.shape` span rests between its two outlines, and
                // `shape.path` is only the identity side.
                if (shape->generator.empty() && !g.morphOn) {
                    f.path = &shape->path;
                } else {
                    std::wstring why;
                    if (ObjectOutlineAt(chart, g, *shape, morph, why)) {
                        f.path = &morph;
                    } else {
                        f.path = &shape->path;   // 参数跑到生成函数不接受的值：退回静态轮廓
                    }
                }
            }
        }

        ObjectStyle st;
        st.index = o.index;
        st.layer = o.layer;
        st.text = o.text;
        st.shapeKind = static_cast<int>(o.shapeKind);
        st.imagePath = o.imagePath;
        st.fillKind = static_cast<int>(o.fillKind);
        st.color = o.colorIndex;
        st.textColor = o.textColorIndex;
        st.borderKind = static_cast<int>(o.borderKind);
        st.borderLine = static_cast<int>(o.borderLine);
        st.borderColor = o.borderColorIndex;
        st.borderThick = o.borderThick;
        st.borderThickPercent = o.borderThickPercent;
        st.fontFamily = o.fontFamily;
        st.fontSize = o.fontSize;
        st.fontSizePercent = o.fontSizePercent;
        st.hasFontSize = o.hasFontSize;
        st.fontWeight = o.fontWeight;
        st.italic = o.italic;
        st.textAlign = static_cast<int>(o.textAlign);
        st.textDirection = static_cast<int>(o.textDirection);
        st.marginTop = o.marginTop;
        st.marginRight = o.marginRight;
        st.marginBottom = o.marginBottom;
        st.marginLeft = o.marginLeft;
        st.marginPercent = o.marginPercent;

        out.push_back(AssembleDrawnObject(st, f, paint));
    }
    SortDrawn(out);
    return out;
}

} // namespace wmove



