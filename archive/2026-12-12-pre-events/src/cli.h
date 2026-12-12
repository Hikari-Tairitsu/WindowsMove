#pragma once

// Console commands: --info, --plugins, --compile, --check, --diff, --bench.
// Nothing here knows about a window toolkit; the panel is started separately.

#include <string>

#include "chart.h"

namespace cli {

void PrintMonitors();
// --plugins: what is installed, what each plugin offers, and what failed to load.
void PrintPlugins();
void PrintChartSummary(const wmove::Chart& chart);

// --compile: text score -> compiled table (the step between authoring and playback).
int RunCompile(const std::wstring& file, const std::wstring& outPath);
// --check: parse (or load) and report; also writes <file>.error.txt on failure.
int RunCheck(const std::wstring& file);
// --diff: compile in memory and compare the table against direct sampling.
int RunDiff(const std::wstring& file);
// --bench: measure frame pacing.
int RunBench(int frames);

} // namespace cli