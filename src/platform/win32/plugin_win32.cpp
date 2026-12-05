// Plugin modules on Windows: LoadLibraryExW plus one exported symbol.
//
// The load is deliberately narrow. `LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR` and
// `LOAD_LIBRARY_SEARCH_SYSTEM32` mean a plugin may pull in DLLs that sit beside
// it or ship with Windows, and nothing else -- the current directory and PATH
// are not searched, so dropping a same-named DLL next to a chart cannot hijack
// a plugin's dependency.

#include <windows.h>

#include <string>

#include "platform/plugin.h"

namespace wmove {
namespace platform {
namespace {

std::wstring LastErrorText(DWORD code) {
    if (code == 0) {
        return L"没有给出错误码";
    }
    wchar_t* buffer = nullptr;
    const DWORD len = FormatMessageW(
        FORMAT_MESSAGE_ALLOCATE_BUFFER | FORMAT_MESSAGE_FROM_SYSTEM |
            FORMAT_MESSAGE_IGNORE_INSERTS,
        nullptr, code, 0, reinterpret_cast<wchar_t*>(&buffer), 0, nullptr);
    std::wstring text;
    if (len != 0 && buffer != nullptr) {
        text.assign(buffer, len);
        while (!text.empty() && (text.back() == L'\r' || text.back() == L'\n' ||
                                 text.back() == L' ')) {
            text.pop_back();
        }
    }
    if (buffer != nullptr) {
        LocalFree(buffer);
    }
    if (text.empty()) {
        text = L"错误码 " + std::to_wstring(code);
    }
    return text;
}

} // namespace

bool LoadPluginModule(const std::wstring& path, WmRegisterFn& out, std::wstring& error) {
    out = nullptr;
    const HMODULE module = LoadLibraryExW(path.c_str(), nullptr,
                                          LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR |
                                              LOAD_LIBRARY_SEARCH_SYSTEM32);
    if (module == nullptr) {
        error = L"载入失败：" + LastErrorText(GetLastError());
        return false;
    }
    // The module stays loaded on purpose; see the note in platform/plugin.h.
    const FARPROC symbol = GetProcAddress(module, "wmove_plugin_register");
    if (symbol == nullptr) {
        error = L"没有导出 wmove_plugin_register（这不是一个 WindowsMove 插件）";
        return false;
    }
    out = reinterpret_cast<WmRegisterFn>(symbol);
    return true;
}

} // namespace platform
} // namespace wmove