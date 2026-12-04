#pragma once

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>

#include <string>

#include "chart.h"

namespace app {

// Default object syntax for the panel before the user changes the combo.
void SetDefaultSyntax(wmove::ChartSyntax syntax);

// Creates the control panel. Returns false on failure.
bool Init(HINSTANCE instance);

// Destroys windows and stops playback.
void Shutdown();

HWND Window();

// Called from the message loop.
void OnHotkey(int hotkeyId);

// Playback is driven by the main loop (one call per displayed frame); the loop
// only enters FrameTick() while Playing() reports true.
bool Playing();
void FrameTick();

// Loads a chart file into the panel. When playNow is true playback starts as
// soon as a target window is available.
bool LoadChart(const std::wstring& path, bool playNow);

// Stops playback (and cancels anything in flight).
void StopAll();

// Playback rate: 1.0 = real time.
void SetSpeedScale(double scale);

enum HotkeyId {
    kSnapLeft = 1,
    kSnapRight = 2,
    kMaximize = 3,
    kCenter = 4,
    kNextMonitor = 5,
    kQuit = 6,
    kReload = 7,
    kPlayToggle = 8,
    kStopAll = 9,
    kMonitorBase = 20,
};

} // namespace app
