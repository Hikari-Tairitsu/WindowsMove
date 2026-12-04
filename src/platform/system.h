#pragma once

// Process-level OS services: start-up, clocks, sleeping.
// No platform header may leak out of here; implementations live under
// src/platform/win32.

#include <cstdint>
#include <string>
#include <vector>

#include "platform/types.h"

namespace wmove {
namespace platform {

// One-time per-process setup (DPI awareness, timer resolution, drawing engine).
// Returns false when the backend cannot provide its services.
bool Init();
void Shutdown();

// High-resolution monotonic time, in seconds.
double NowSeconds();
// Monotonic tick used for wall-clock deltas; same base as NowSeconds().
std::uint64_t NowTicks();

void SleepMs(int ms);

// Blocks until the compositor has taken the next frame, if the backend has such
// a notion; otherwise a no-op. Keeps playback in step with the screen.
void WaitForFrame();

// Directory holding the running executable, with a trailing separator.
std::wstring ExecutableDir();

// Local wall-clock time formatted as "YYYY-MM-DD HH:MM:SS".
std::wstring LocalTimeStamp();

// Value of an environment variable, empty when unset.
std::wstring EnvironmentVariable(const std::wstring& name);

// Wide <-> UTF-8 conversion for console output.
std::string  ToUtf8(const std::wstring& text);
std::wstring ToWide(const std::string& text);

// Writes a wide string to standard output, encoded for whatever the console
// accepts. Empty strings are ignored. No trailing newline is added.
void WriteStdout(const std::wstring& text);

// The process command line as wide arguments; [0] is the executable.
std::vector<std::wstring> CommandLineArgs();

} // namespace platform
} // namespace wmove