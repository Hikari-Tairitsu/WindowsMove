#pragma once

// Loading a plugin module, phrased without any OS header. The host asks for one
// file; the platform layer answers with the registration function the module
// exports -- or with a reason it could not.
//
// Only the platform layer knows what a DLL is. Everything above this line talks
// about "a module that hands over a table", which is also how a built-in plugin
// is described, so `plugins.cpp` runs one code path for both.
//
// A loaded module is never unloaded: its registration table lives in the
// module's static storage, and every entry the kernel kept points into it.
// Freeing the library would leave the host holding dangling function pointers,
// which is a crash waiting for the next chart that declares the plugin.

#include <string>

#include "wmove_plugin.h"

namespace wmove {
namespace platform {

// Reads the registration table out of the module at `path`. On success `out` is
// non-null and stays valid for the life of the process.
bool LoadPluginModule(const std::wstring& path, WmRegisterFn& out, std::wstring& error);

} // namespace platform
} // namespace wmove