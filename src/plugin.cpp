// Version expressions for `#plugin name(version)`.
//
// The grammar is deliberately smaller than anything a package manager would
// accept: dots and digits, optionally followed by one '+'. Ranges and ">="
// would give the same bracket two spellings, and the point of the declaration
// is to be read at a glance.

#include "plugin.h"

namespace wmove {

namespace {

bool IsDigit(wchar_t c) { return c >= L'0' && c <= L'9'; }

} // namespace

bool ParsePluginVersion(const std::wstring& text, PluginVersion& out) {
    out = PluginVersion{};
    if (text.empty()) {
        return true;   // "any version"
    }

    std::wstring body = text;
    if (body.back() == L'+') {
        out.atLeast = true;
        body.pop_back();
        if (body.empty()) {
            return false;   // a lone '+'
        }
    }

    out.any = false;
    std::size_t i = 0;
    while (true) {
        if (i >= body.size() || !IsDigit(body[i])) {
            return false;
        }
        int value = 0;
        while (i < body.size() && IsDigit(body[i])) {
            // Guard against a number that cannot be a version component; the
            // check also keeps the arithmetic below well defined.
            if (value > 100000) {
                return false;
            }
            value = value * 10 + static_cast<int>(body[i] - L'0');
            ++i;
        }
        out.parts.push_back(value);
        if (i >= body.size()) {
            return true;
        }
        if (body[i] != L'.') {
            return false;
        }
        ++i;   // skip the dot; a trailing dot fails the digit check above
    }
}

bool PluginVersionSatisfied(const PluginVersion& need, const PluginVersion& have) {
    if (need.any) {
        return true;
    }
    if (have.any) {
        // "Some version" cannot promise "1.2 or newer".
        return false;
    }
    const std::size_t n = need.parts.size() > have.parts.size()
                              ? need.parts.size()
                              : have.parts.size();
    int order = 0;   // -1 lower, 0 equal, 1 higher
    for (std::size_t i = 0; i < n; ++i) {
        const int a = i < need.parts.size() ? need.parts[i] : 0;
        const int b = i < have.parts.size() ? have.parts[i] : 0;
        if (b != a) {
            order = b > a ? 1 : -1;
            break;
        }
    }
    return need.atLeast ? order >= 0 : order == 0;
}

std::wstring DescribePluginVersion(const PluginVersion& v) {
    if (v.any) {
        return L"any version";
    }
    std::wstring out;
    for (std::size_t i = 0; i < v.parts.size(); ++i) {
        if (i != 0) {
            out += L'.';
        }
        out += std::to_wstring(v.parts[i]);
    }
    if (v.atLeast) {
        out += L'+';
    }
    return out;
}

} // namespace wmove