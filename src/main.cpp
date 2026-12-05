// Entry point. Everything here is OS-neutral: parse the command line, dispatch
// to a console command or to the front end, and let the platform layer own
// start-up and teardown. No <windows.h> belongs in this file.

#include <cstdio>
#include <string>
#include <vector>

#include "app.h"
#include "cli.h"
#include "platform/system.h"
#include "selftest.h"

int main(int argc, char** argv) {
    (void)argc;
    (void)argv;

    wmove::platform::Init();

    const std::vector<std::wstring> args = wmove::platform::CommandLineArgs();

    std::wstring chartFile;
    std::wstring checkFile;
    std::wstring diffFile;
    std::wstring compileFile;
    std::wstring compileOut;
    bool wantInfo = false;
    bool wantPlugins = false;
    bool wantSelfTest = false;
    bool wantBench = false;

    const int argw = static_cast<int>(args.size());
    for (int i = 1; i < argw; ++i) {
        const std::wstring& a = args[static_cast<size_t>(i)];
        if (a == L"--play" && i + 1 < argw) {
            chartFile = args[static_cast<size_t>(++i)];
        } else if (a.rfind(L"--play=", 0) == 0) {
            chartFile = a.substr(7);
        } else if (a == L"--check" && i + 1 < argw) {
            checkFile = args[static_cast<size_t>(++i)];
        } else if (a.rfind(L"--check=", 0) == 0) {
            checkFile = a.substr(8);
        } else if (a == L"--compile" && i + 1 < argw) {
            compileFile = args[static_cast<size_t>(++i)];
            if (i + 1 < argw && args[static_cast<size_t>(i + 1)][0] != L'-') {
                compileOut = args[static_cast<size_t>(++i)];
            }
        } else if (a.rfind(L"--compile=", 0) == 0) {
            compileFile = a.substr(10);
        } else if (a == L"--diff" && i + 1 < argw) {
            diffFile = args[static_cast<size_t>(++i)];
        } else if (a == L"--info") {
            wantInfo = true;
        } else if (a == L"--plugins") {
            wantPlugins = true;
        } else if (a == L"--selftest") {
            wantSelfTest = true;
        } else if (a == L"--bench") {
            wantBench = true;
        }
    }

    int result = 0;
    bool anyConsoleTask = false;

    if (wantInfo) {
        cli::PrintMonitors();
        anyConsoleTask = true;
    }
    if (wantPlugins) {
        cli::PrintPlugins();
        anyConsoleTask = true;
    }
    if (wantSelfTest) {
        result = RunSelfTest();
        anyConsoleTask = true;
    }
    if (wantBench) {
        result = cli::RunBench(200);
        anyConsoleTask = true;
    }
    if (!compileFile.empty()) {
        const int rc = cli::RunCompile(compileFile, compileOut);
        if (rc != 0) {
            result = rc;
        }
        anyConsoleTask = true;
    }
    if (!diffFile.empty()) {
        const int rc = cli::RunDiff(diffFile);
        if (rc != 0) {
            result = rc;
        }
        anyConsoleTask = true;
    }
    if (!checkFile.empty()) {
        const int rc = cli::RunCheck(checkFile);
        if (rc != 0) {
            result = rc;
        }
        anyConsoleTask = true;
    }

    if (!anyConsoleTask) {
        result = app::Run(chartFile);
    }

    wmove::platform::Shutdown();
    return result;
}