#pragma once

// Test support. The self test needs real windows to push around, but the test
// itself must stay free of OS headers, so the backend hands out throwaway
// top-level windows and answers z-order questions about them.

#include <string>

#include "platform/types.h"
#include "platform/window.h"

namespace wmove {
namespace platform {

// A plain top-level window that is never shown: it steals no focus and covers
// nothing, yet it takes part in the real z-order like any other window.
WindowId CreateProbeWindow(const std::wstring& title, const Rect& frame);
void     DestroyProbeWindow(WindowId id);

// Position in the top-level z-order counted from the bottom-most window, so a
// larger number is higher on screen. 0 when the window is gone.
int ZOrderIndex(WindowId id);

} // namespace platform
} // namespace wmove