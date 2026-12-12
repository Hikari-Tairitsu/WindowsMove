#pragma once

// The interactive front end, behind one function. Today the only implementation
// is the Win32 panel (src/platform/win32/app_win32.cpp); a port adds its own.

#include <string>

namespace app {

// Creates the panel, registers the hotkeys, plays `chartFile` when it is not
// empty, and pumps messages until the panel quits. Returns the process result.
int Run(const std::wstring& chartFile);

} // namespace app