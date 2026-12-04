#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include "pathfile.h"

#include <cstdint>
#include <cwchar>
#include <cwctype>
#include <string>
#include <vector>

namespace wmove {
namespace {

bool ReadAllBytes(const std::wstring& path, std::vector<char>& out, std::wstring& error) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        error = L"打不开文件（错误码 " + std::to_wstring(GetLastError()) + L"）";
        return false;
    }

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(f, &size) || size.QuadPart > 4 * 1024 * 1024) {
        error = L"文件为空或超过 4 MB";
        CloseHandle(f);
        return false;
    }

    out.resize(static_cast<size_t>(size.QuadPart));
    size_t got = 0;
    while (got < out.size()) {
        DWORD chunk = 0;
        DWORD want = static_cast<DWORD>(out.size() - got);
        if (!ReadFile(f, out.data() + got, want, &chunk, nullptr) || chunk == 0) {
            break;
        }
        got += chunk;
    }
    out.resize(got);
    CloseHandle(f);
    return true;
}

std::wstring DecodeText(const std::vector<char>& bytes) {
    if (bytes.size() >= 2 &&
        static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        std::wstring s(reinterpret_cast<const wchar_t*>(bytes.data() + 2),
                       (bytes.size() - 2) / sizeof(wchar_t));
        return s;
    }

    size_t skip = 0;
    if (bytes.size() >= 3 &&
        static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        skip = 3;
    }

    if (bytes.empty()) {
        return std::wstring();
    }

    int need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                   bytes.data() + skip,
                                   static_cast<int>(bytes.size() - skip), nullptr, 0);
    if (need > 0) {
        std::wstring s(static_cast<size_t>(need), L'\0');
        MultiByteToWideChar(CP_UTF8, 0, bytes.data() + skip,
                            static_cast<int>(bytes.size() - skip), s.data(), need);
        return s;
    }

    // Not valid UTF-8: treat it as the local ANSI code page.
    need = MultiByteToWideChar(CP_ACP, 0, bytes.data() + skip,
                               static_cast<int>(bytes.size() - skip), nullptr, 0);
    if (need <= 0) {
        return std::wstring();
    }
    std::wstring s(static_cast<size_t>(need), L'\0');
    MultiByteToWideChar(CP_ACP, 0, bytes.data() + skip,
                        static_cast<int>(bytes.size() - skip), s.data(), need);
    return s;
}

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

std::wstring Lower(std::wstring s) {
    for (wchar_t& c : s) {
        c = static_cast<wchar_t>(std::towlower(c));
    }
    return s;
}

bool ParseDouble(const std::wstring& text, double& value) {
    if (text.empty()) {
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
    return end && *end == L'\0';
}

// Accepts "300,250", "(300, 250)" and "300 250".
bool ParsePoint(const std::wstring& text, POINT& out) {
    std::wstring s = text;
    for (wchar_t& c : s) {
        if (c == L',' || c == L';' || c == L'(' || c == L')' || c == L'x' || c == L'X') {
            c = L' ';
        }
    }

    const wchar_t* p = s.c_str();
    while (*p && std::iswspace(*p) != 0) {
        ++p;
    }

    wchar_t* end = nullptr;
    double x = std::wcstod(p, &end);
    if (end == p) {
        return false;
    }
    p = end;
    while (*p && std::iswspace(*p) != 0) {
        ++p;
    }
    double y = std::wcstod(p, &end);
    if (end == p) {
        return false;
    }
    while (*end && std::iswspace(*end) != 0) {
        ++end;
    }
    if (*end != L'\0') {
        return false;
    }

    out.x = static_cast<LONG>(x);
    out.y = static_cast<LONG>(y);
    return true;
}

std::wstring LineError(size_t line, const std::wstring& what) {
    return L"第 " + std::to_wstring(line) + L" 行：" + what;
}

} // namespace

bool LoadPathScript(const std::wstring& filePath, PathScript& script, std::wstring& error) {
    script = PathScript{};
    script.sourcePath = filePath;
    error.clear();

    std::vector<char> bytes;
    if (!ReadAllBytes(filePath, bytes, error)) {
        return false;
    }

    std::wstring text = DecodeText(bytes);
    if (text.empty()) {
        error = L"文件是空的";
        return false;
    }

    size_t lineNo = 0;
    size_t pos = 0;
    while (pos <= text.size()) {
        size_t nl = text.find(L'\n', pos);
        std::wstring line = text.substr(pos, (nl == std::wstring::npos ? text.size() : nl) - pos);
        pos = (nl == std::wstring::npos ? text.size() + 1 : nl + 1);
        ++lineNo;

        if (!line.empty() && line.back() == L'\r') {
            line.pop_back();
        }
        Trim(line);

        if (line.empty() || line[0] == L'#' || line.rfind(L"//", 0) == 0) {
            continue;
        }

        size_t eq = line.find(L'=');
        if (eq == std::wstring::npos) {
            POINT pt{};
            if (!ParsePoint(line, pt)) {
                error = LineError(lineNo, L"看不懂这一行，路径点应写成 300,250");
                return false;
            }
            script.waypoints.push_back(pt);
            continue;
        }

        std::wstring key = Lower(line.substr(0, eq));
        Trim(key);
        std::wstring value = line.substr(eq + 1);
        Trim(value);

        if (key == L"target" || key == L"title" || key == L"window") {
            script.targetTitle = value;
        } else if (key == L"speed") {
            double v = 0.0;
            if (!ParseDouble(value, v) || v < 10.0 || v > 5000.0) {
                error = LineError(lineNo, L"speed 需要 10 到 5000 之间的数字");
                return false;
            }
            script.speedPxPerSec = v;
        } else if (key == L"ease") {
            std::wstring v = Lower(value);
            if (v == L"cosine" || v == L"ease" || v == L"ease-in-out") {
                script.linear = false;
            } else if (v == L"linear" || v == L"none") {
                script.linear = true;
            } else {
                error = LineError(lineNo, L"ease 只能是 cosine 或 linear");
                return false;
            }
        } else if (key == L"loop") {
            std::wstring v = Lower(value);
            if (v == L"1" || v == L"true" || v == L"yes" || v == L"on") {
                script.loop = true;
            } else if (v == L"0" || v == L"false" || v == L"no" || v == L"off" || v.empty()) {
                script.loop = false;
            } else {
                error = LineError(lineNo, L"loop 只能是 0 或 1");
                return false;
            }
        } else if (key == L"point" || key == L"p") {
            POINT pt{};
            if (!ParsePoint(value, pt)) {
                error = LineError(lineNo, L"路径点坐标格式不对");
                return false;
            }
            script.waypoints.push_back(pt);
        } else {
            error = LineError(lineNo, L"不认识的项 " + key);
            return false;
        }
    }

    if (script.waypoints.size() < 2) {
        error = L"至少要两个路径点才能形成路径";
        return false;
    }
    return true;
}

} // namespace wmove
