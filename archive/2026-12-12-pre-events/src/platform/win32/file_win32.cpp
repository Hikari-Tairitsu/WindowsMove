// Win32 backend for platform/file.h.

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <string>
#include <vector>

#include "platform/file.h"
#include "platform/system.h"

namespace wmove {
namespace platform {

bool ReadAllBytes(const std::wstring& path, std::vector<char>& out,
                  std::wstring& error, size_t limitBytes) {
    HANDLE f = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                           OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        error = L"打不开文件（错误码 " + std::to_wstring(GetLastError()) + L"）";
        return false;
    }

    LARGE_INTEGER size{};
    if (!GetFileSizeEx(f, &size) || size.QuadPart <= 0 ||
        static_cast<size_t>(size.QuadPart) > limitBytes) {
        error = L"文件为空或超过 8 MB";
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
    return got > 0;
}

std::wstring DecodeText(const std::vector<char>& bytes) {
    if (bytes.size() >= 2 &&
        static_cast<unsigned char>(bytes[0]) == 0xFF &&
        static_cast<unsigned char>(bytes[1]) == 0xFE) {
        return std::wstring(reinterpret_cast<const wchar_t*>(bytes.data() + 2),
                            (bytes.size() - 2) / sizeof(wchar_t));
    }

    size_t skip = 0;
    if (bytes.size() >= 3 &&
        static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        skip = 3;
    }

    const int count = static_cast<int>(bytes.size() - skip);
    int need = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS,
                                   bytes.data() + skip, count, nullptr, 0);
    if (need <= 0) {
        need = MultiByteToWideChar(CP_ACP, 0, bytes.data() + skip, count, nullptr, 0);
        if (need <= 0) {
            return std::wstring();
        }
        std::wstring s(static_cast<size_t>(need), L'\0');
        MultiByteToWideChar(CP_ACP, 0, bytes.data() + skip, count, s.data(), need);
        return s;
    }

    std::wstring s(static_cast<size_t>(need), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, bytes.data() + skip, count, s.data(), need);
    return s;
}

bool WriteUtf8File(const std::wstring& path, const std::wstring& text, bool withBom) {
    const std::string utf8 = ToUtf8(text);
    HANDLE f = CreateFileW(path.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_ALWAYS,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (f == INVALID_HANDLE_VALUE) {
        return false;
    }
    bool ok = true;
    DWORD wrote = 0;
    if (withBom) {
        const char bom[3] = {'\xEF', '\xBB', '\xBF'};
        ok = WriteFile(f, bom, 3, &wrote, nullptr) != FALSE && wrote == 3;
    }
    if (ok && !utf8.empty()) {
        ok = WriteFile(f, utf8.data(), static_cast<DWORD>(utf8.size()), &wrote,
                       nullptr) != FALSE &&
             wrote == utf8.size();
    }
    CloseHandle(f);
    return ok;
}

bool RemoveFile(const std::wstring& path) {
    return DeleteFileW(path.c_str()) != FALSE;
}

bool FileExists(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) == 0;
}

bool DirectoryExists(const std::wstring& path) {
    const DWORD attrs = GetFileAttributesW(path.c_str());
    return attrs != INVALID_FILE_ATTRIBUTES && (attrs & FILE_ATTRIBUTE_DIRECTORY) != 0;
}

std::uint64_t FileSizeBytes(const std::wstring& path) {
    WIN32_FILE_ATTRIBUTE_DATA fa{};
    if (!GetFileAttributesExW(path.c_str(), GetFileExInfoStandard, &fa)) {
        return 0;
    }
    return (static_cast<std::uint64_t>(fa.nFileSizeHigh) << 32) | fa.nFileSizeLow;
}

std::wstring AbsolutePath(const std::wstring& path) {
    if (path.empty()) {
        return path;
    }
    wchar_t resolved[MAX_PATH * 4] = {};
    const DWORD n = GetFullPathNameW(path.c_str(),
                                     static_cast<DWORD>(std::size(resolved)),
                                     resolved, nullptr);
    if (n == 0 || n >= std::size(resolved)) {
        return path;
    }
    return std::wstring(resolved, n);
}

std::wstring JoinPath(const std::wstring& dir, const std::wstring& name) {
    if (dir.empty()) {
        return name;
    }
    const wchar_t last = dir.back();
    if (last == L'\\' || last == L'/') {
        return dir + name;
    }
    return dir + L"\\" + name;
}

std::wstring TempDirectory() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetTempPathW(static_cast<DWORD>(path.size()), path.data());
        if (len == 0) {
            return std::wstring();
        }
        if (len < path.size()) {
            path.resize(len);
            return path;
        }
        path.resize(path.size() * 2);
    }
}

} // namespace platform
} // namespace wmove