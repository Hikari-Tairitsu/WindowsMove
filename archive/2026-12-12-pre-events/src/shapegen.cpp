#include "shapegen.h"

#include <algorithm>
#include <cmath>
#include <cwctype>
#include <utility>

namespace wmove::shapegen {
namespace {

struct Entry {
    std::wstring type;
    Builder      build = nullptr;
};

// Function-local so registration from other translation units is safe no matter
// the static-initialisation order.
std::vector<Entry>& Table() {
    static std::vector<Entry> table;
    return table;
}

// The plugin host installs this once; empty until then, which is exactly the
// behaviour of a build with no plugins at all.
Fallback& FallbackSlot() {
    static Fallback fallback = nullptr;
    return fallback;
}

std::wstring Trim(std::wstring text) {
    const auto notSpace = [](wchar_t ch) {
        return ch != L' ' && ch != L'\t' && ch != L'\r' && ch != L'\n';
    };
    text.erase(text.begin(), std::find_if(text.begin(), text.end(), notSpace));
    text.erase(std::find_if(text.rbegin(), text.rend(), notSpace).base(), text.end());
    return text;
}

bool ParseNumber(const std::wstring& text, double& out) {
    const std::wstring trimmed = Trim(text);
    if (trimmed.empty()) {
        return false;
    }
    wchar_t* end = nullptr;
    const double value = std::wcstod(trimmed.c_str(), &end);
    if (end == nullptr || *end != L'\0') {
        return false;
    }
    out = value;
    return true;
}

} // namespace

std::wstring Request::Get(std::wstring_view key) const {
    for (const Param& param : params) {
        if (param.key == key) {
            return Trim(param.value);
        }
    }
    return std::wstring();
}

bool Request::Take(const wchar_t* key, double& out) const {
    bool found = false;
    for (const Param& param : params) {
        if (param.key != key) {
            continue;
        }
        if (!ParseNumber(param.value, out)) {
            return false;
        }
        found = true;
    }
    return found;
}

bool Request::TakeFraction(const wchar_t* key, double& out, std::wstring& why) const {
    std::wstring text = Get(key);
    if (text.empty()) {
        return false;
    }
    bool percent = false;
    if (!text.empty() && text.back() == L'%') {
        percent = true;
        text.pop_back();
    }
    if (!ParseNumber(text, out)) {
        why = std::wstring(L"“") + key + L"” 要写数字，现在写的是 “" + Get(key) + L"”";
        return false;
    }
    if (percent) {
        out /= 100.0;
    }
    if (out < -0.001 || out > 1.001) {
        why = std::wstring(L"“") + key + L"” 是比例，要写在 0 到 1 之间（或写成 38%）";
        return false;
    }
    out = std::clamp(out, 0.0, 1.0);
    return true;
}

bool Request::TakeCount(const wchar_t* key, int& out, std::wstring& why) const {
    double value = 0.0;
    if (!Take(key, value)) {
        return false;
    }
    if (value < 1.0 || value > 512.0 || std::fabs(value - std::floor(value)) > 0.0001) {
        why = std::wstring(L"“") + key + L"” 要写 1 到 512 之间的整数";
        return false;
    }
    out = static_cast<int>(std::lround(value));
    return true;
}

std::wstring Request::TakeWord(const wchar_t* key) const {
    return Get(key);
}

bool Register(std::wstring_view type, Builder builder) {
    if (type.empty() || builder == nullptr) {
        return false;
    }
    const std::wstring name(type);
    if (Has(name)) {
        return false;
    }
    Table().push_back(Entry{name, builder});
    return true;
}

Builder Find(std::wstring_view type) {
    for (const Entry& entry : Table()) {
        if (entry.type == type) {
            return entry.build;
        }
    }
    return nullptr;
}

bool Has(std::wstring_view type) {
    return Find(type) != nullptr;
}

bool Build(const Request& request, std::vector<platform::PathOp>& out, std::wstring& why) {
    Builder builder = Find(request.type);
    out.clear();
    if (builder == nullptr) {
        if (FallbackSlot() != nullptr) {
            return FallbackSlot()(request, out, why);
        }
        return false;
    }
    return builder(request, out, why);
}

void SetFallback(Fallback fallback) { FallbackSlot() = fallback; }

std::vector<std::wstring> Types() {
    std::vector<std::wstring> names;
    names.reserve(Table().size());
    for (const Entry& entry : Table()) {
        names.push_back(entry.type);
    }
    std::sort(names.begin(), names.end());
    return names;
}

} // namespace wmove::shapegen