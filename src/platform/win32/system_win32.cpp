// Win32 backend for platform/system.h: DPI awareness, timer resolution,
// high-resolution clock, compositor pacing, executable directory, and string
// conversion for the console.

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <dwmapi.h>
#include <mmsystem.h>
#include <shellapi.h>

#include <cstdio>
#include <string>
#include <vector>

#include "platform/system.h"

#pragma comment(lib, "winmm.lib")
#pragma comment(lib, "dwmapi.lib")

namespace wmove {
namespace platform {
namespace {

LARGE_INTEGER Frequency() {
    static const LARGE_INTEGER freq = [] {
        LARGE_INTEGER f{};
        QueryPerformanceFrequency(&f);
        return f;
    }();
    return freq;
}

bool CompositionEnabled() {
    static const bool enabled = [] {
        BOOL value = FALSE;
        return SUCCEEDED(DwmIsCompositionEnabled(&value)) && value == TRUE;
    }();
    return enabled;
}

} // namespace

bool Init() {
    SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
    // 1 ms timer resolution keeps frame pacing from quantising to ~15.6 ms.
    timeBeginPeriod(1);
    return true;
}

void Shutdown() {
    timeEndPeriod(1);
}

double NowSeconds() {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return static_cast<double>(counter.QuadPart) /
           static_cast<double>(Frequency().QuadPart);
}

std::uint64_t NowTicks() {
    LARGE_INTEGER counter{};
    QueryPerformanceCounter(&counter);
    return static_cast<std::uint64_t>(counter.QuadPart);
}

void SleepMs(int ms) {
    if (ms > 0) {
        Sleep(static_cast<DWORD>(ms));
    }
}

void WaitForFrame() {
    if (!CompositionEnabled()) {
        Sleep(8);
        return;
    }

    LARGE_INTEGER before{};
    LARGE_INTEGER after{};
    QueryPerformanceCounter(&before);
    const HRESULT hr = DwmFlush();
    QueryPerformanceCounter(&after);

    const double waitedMs =
        static_cast<double>(after.QuadPart - before.QuadPart) * 1000.0 /
        static_cast<double>(Frequency().QuadPart);
    if (FAILED(hr) || waitedMs < 1.0) {
        // DwmFlush returned at once (compositor gone or no pending frame):
        // do not spin, just pace the loop.
        Sleep(8);
    }
}

std::wstring ExecutableDir() {
    std::wstring path(MAX_PATH, L'\0');
    for (;;) {
        const DWORD len = GetModuleFileNameW(nullptr, path.data(),
                                            static_cast<DWORD>(path.size()));
        if (len == 0) {
            return std::wstring();
        }
        if (len < path.size()) {
            path.resize(len);
            break;
        }
        path.resize(path.size() * 2);
    }
    const size_t slash = path.find_last_of(L"\\/");
    if (slash == std::wstring::npos) {
        return std::wstring();
    }
    return path.substr(0, slash + 1);
}

std::wstring LocalTimeStamp() {
    SYSTEMTIME st{};
    GetLocalTime(&st);
    wchar_t stamp[64] = {};
    swprintf_s(stamp, L"%04u-%02u-%02u %02u:%02u:%02u", st.wYear, st.wMonth,
               st.wDay, st.wHour, st.wMinute, st.wSecond);
    return std::wstring(stamp);
}

std::wstring EnvironmentVariable(const std::wstring& name) {
    const DWORD need = GetEnvironmentVariableW(name.c_str(), nullptr, 0);
    if (need == 0) {
        return std::wstring();
    }
    std::wstring value(need, L'\0');
    const DWORD got = GetEnvironmentVariableW(name.c_str(), value.data(), need);
    value.resize(got);
    return value;
}

std::string ToUtf8(const std::wstring& text) {
    if (text.empty()) {
        return std::string();
    }
    const int need = WideCharToMultiByte(CP_UTF8, 0, text.c_str(),
                                         static_cast<int>(text.size()), nullptr, 0,
                                         nullptr, nullptr);
    if (need <= 0) {
        return std::string();
    }
    std::string out(static_cast<size_t>(need), '\0');
    WideCharToMultiByte(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        out.data(), need, nullptr, nullptr);
    return out;
}

std::wstring ToWide(const std::string& text) {
    if (text.empty()) {
        return std::wstring();
    }
    const int need = MultiByteToWideChar(CP_UTF8, 0, text.c_str(),
                                         static_cast<int>(text.size()), nullptr, 0);
    if (need <= 0) {
        return std::wstring();
    }
    std::wstring out(static_cast<size_t>(need), L'\0');
    MultiByteToWideChar(CP_UTF8, 0, text.c_str(), static_cast<int>(text.size()),
                        out.data(), need);
    return out;
}

// Console code pages cannot print wide strings directly, so convert first.
void WriteStdout(const std::wstring& text) {
    if (text.empty()) {
        return;
    }
    UINT cp = GetConsoleOutputCP();
    if (cp == 0) {
        cp = CP_ACP;
    }
    const int need = WideCharToMultiByte(cp, 0, text.c_str(), -1, nullptr, 0, nullptr,
                                         nullptr);
    if (need <= 0) {
        return;
    }
    std::vector<char> buf(static_cast<size_t>(need));
    WideCharToMultiByte(cp, 0, text.c_str(), -1, buf.data(), need, nullptr, nullptr);
    fputs(buf.data(), stdout);
}

std::vector<std::wstring> CommandLineArgs() {
    std::vector<std::wstring> args;
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) {
        return args;
    }
    args.reserve(static_cast<size_t>(argc));
    for (int i = 0; i < argc; ++i) {
        args.emplace_back(argv[i]);
    }
    LocalFree(argv);
    return args;
}

} // namespace platform
} // namespace wmove