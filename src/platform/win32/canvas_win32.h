#pragma once

// Win32 side of the canvas: wraps a device context in a platform::Canvas.
// Only Win32 front ends (the stage window) include this.

#include <memory>

#include "platform/canvas.h"

namespace wmove {
namespace platform {

// `nativeDc` is an HDC (passed as void* so this header stays windows.h-free).
// The canvas does not own the DC and must not outlive it. Returns null when the
// drawing engine cannot be started.
std::unique_ptr<Canvas> WrapDc(void* nativeDc, int width, int height);

} // namespace platform
} // namespace wmove