// v0.1 第四批：.wmb 读写 + 播放。
// 一条命令一件事：--check 全跑一遍，--compile 摊开给人看，--at 取样核对，
// --emit 出二进制，--dump 读回来，--play 走时间轴。

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "ast.h"
#include "compile.h"
#include "comp.h"
#include "diag.h"
#include "lex.h"
#include "parse.h"
#include "player.h"
#include "sema.h"
#include "sym.h"
#include "wmb.h"

namespace {

const char* kVersion = "0.1.0-batch4";

bool readFile(const std::string& path, std::string& out, std::string& err) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || f == nullptr) {
        err = "cannot open file";
        return false;
    }
    std::string bytes;
    char buf[4096];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) {
        bytes.append(buf, n);
    }
    fclose(f);
    if (bytes.size() >= 3 && static_cast<unsigned char>(bytes[0]) == 0xEF &&
        static_cast<unsigned char>(bytes[1]) == 0xBB &&
        static_cast<unsigned char>(bytes[2]) == 0xBF) {
        bytes.erase(0, 3);
    }
    out = std::move(bytes);
    return true;
}

void printDiags(const std::string& path, const std::vector<wm::Diag>& diags) {
    for (const wm::Diag& d : diags) {
        std::printf("%s(%d,%d): %s %s: %s\n", path.c_str(), d.line, d.col,
                    wm::levelText(d.level), wm::codeText(d).c_str(), d.msg.c_str());
    }
}

void printValue(const wm::Value& v) {
    switch (v.kind) {
    case wm::VKind::number:
        std::printf("%g%s", v.num, v.unit.empty() ? "" : v.unit.c_str());
        break;
    case wm::VKind::expr:
        std::printf("$%s$%s", v.text.c_str(), v.num == 0.0 ? "" : "…");
        break;
    case wm::VKind::str:
        std::printf("\"%s\"", v.text.c_str());
        break;
    case wm::VKind::tuple:
    case wm::VKind::params: {
        std::printf("(");
        for (size_t i = 0; i < v.items.size(); ++i) {
            if (i) std::printf(", ");
            if (!v.keys[i].empty()) std::printf("%s:", v.keys[i].c_str());
            printValue(v.items[i]);
        }
        std::printf(")");
        break;
    }
    default:
        std::printf("%s", v.text.c_str());
        break;
    }
}

void dumpStmts(const std::vector<wm::Stmt>& stmts, int depth) {
    const std::string pad(static_cast<size_t>(depth) * 2, ' ');
    for (const wm::Stmt& s : stmts) {
        std::printf("%s", pad.c_str());
        for (const wm::Modifier& m : s.mods) {
            std::printf("<%s", m.name.c_str());
            if (m.hasValue) {
                std::printf(":");
                printValue(m.value);
            }
            std::printf(">");
        }
        if (!s.mods.empty()) std::printf(" ");

        if (s.hasHead) {
            std::printf("%s", s.head.c_str());
            if (!s.args.empty()) {
                std::printf("(");
                for (size_t i = 0; i < s.args.size(); ++i) {
                    if (i) std::printf(", ");
                    if (!s.args[i].key.empty()) std::printf("%s:", s.args[i].key.c_str());
                    printValue(s.args[i].value);
                }
                std::printf(")");
            }
        } else if (s.block) {
            std::printf("<block>");
        }

        if (s.hasObject) {
            std::printf("  => ");
            for (size_t i = 0; i < s.objectPath.size(); ++i) {
                if (i) std::printf(".");
                std::printf("%s", s.objectPath[i].c_str());
            }
        }
        if (s.isAssign) {
            std::printf("  =()=");
            if (s.hasAssignTime) {
                std::printf(" ");
                printValue(s.assignTime);
            }
            for (const wm::Value& v : s.assignValues) {
                std::printf(" ");
                printValue(v);
            }
        }
        std::printf("\n");

        if (s.block) dumpStmts(s.block->body, depth + 1);
    }
}

void dumpObjects(const wm::World& world) {
    std::printf("%-3s %-16s %s\n", "id", "name", "components");
    for (const wm::ObjectDef& o : world.objects) {
        std::printf("%-3d %-16s basicInfo", o.id, o.name.c_str());
        for (const std::string& c : o.components) std::printf(", %s", c.c_str());
        std::printf("\n");
    }
    std::printf("\n%zu object(s), next id = %d", world.objects.size(), world.nextId);
    if (!world.unit.empty()) std::printf(", unit = %s", world.unit.c_str());
    std::printf("\n");
}

void dumpSymbols(const wm::SymTable& tbl) {
    for (const wm::Sym& s : tbl.items()) {
        if (s.kind == wm::SymKind::verb) {
            std::printf("%-10s %-12s %s\n", wm::symKindText(s.kind), wm::verbClassText(s.vclass), s.name.c_str());
        } else {
            std::printf("%-10s %-12s %s\n", wm::symKindText(s.kind), "-", s.name.c_str());
        }
    }
    std::printf("\n%zu entries\n", tbl.items().size());
}

const char* trackKindText(wm::TrackKind k) {
    switch (k) {
    case wm::TrackKind::fromTo: return "from-to";
    case wm::TrackKind::expr:   return "expr";
    case wm::TrackKind::set:    return "set";
    }
    return "?";
}

void dumpProgram(const wm::Program& prog) {
    std::printf("objects (%zu)\n", prog.objects.size());
    for (const wm::ObjectDef& o : prog.objects) {
        std::printf("  #%-3d %-14s", o.id, o.name.c_str());
        bool first = true;
        for (const std::string& c : o.components) {
            std::printf("%s%s", first ? " " : ", ", c.c_str());
            first = false;
        }
        std::printf("\n");
    }

    std::printf("\ninit (%zu)\n", prog.inits.size());
    for (const wm::InitEntry& e : prog.inits) {
        std::printf("  %-34s %-10g%s\n", e.path.c_str(), e.value, e.fromChart ? "" : "  (default)");
    }

    std::printf("\ntracks (%zu)\n", prog.tracks.size());
    for (size_t i = 0; i < prog.tracks.size(); ++i) {
        const wm::Track& tr = prog.tracks[i];
        std::printf("  #%-3zu %-34s %8g .. %-8g  %-8s", i, tr.pathText.c_str(), tr.start, tr.end,
                    trackKindText(tr.kind));
        switch (tr.kind) {
        case wm::TrackKind::fromTo:
            std::printf(" %g -> %g", tr.from, tr.to);
            break;
        case wm::TrackKind::expr:
            std::printf(" %s", wm::exprText(tr.expr.root).c_str());
            if (tr.expr.offset != 0.0) std::printf("  (shifted by %g)", tr.expr.offset);
            break;
        case wm::TrackKind::set:
            std::printf(" = %g", tr.to);
            break;
        }
        std::printf("\n");
    }

    std::printf("\nevents (%zu)\n", prog.events.size());
    for (const wm::Event& ev : prog.events) {
        std::printf("  %8gms  -> track #%d\n", ev.time, ev.track);
    }
}

void dumpSamples(const wm::Program& prog, const std::vector<double>& times) {
    for (double t : times) {
        std::printf("t = %gms\n", t);
        for (const auto& kv : wm::sampleAt(prog, t)) {
            std::printf("  %-34s %10.4f\n", kv.first.c_str(), kv.second);
        }
        std::printf("\n");
    }
}

// 一份谱面的完整前半程：词法 → 解析 → 预处理 → 名字 → 编译
struct Loaded {
    std::vector<wm::Token>      toks;
    std::vector<wm::Stmt>       stmts;
    wm::World                   world;
    wm::Program                 prog;
    std::vector<wm::Diag>       diags;
    bool                        readOk = false;
};

Loaded loadChart(const std::string& path, const wm::SymTable& kernel) {
    Loaded out;
    std::string src;
    std::string err;
    if (!readFile(path, src, err)) {
        wm::push(out.diags, wm::Layer::wm, wm::Level::error, 1001, 0, 0, err + ": " + path);
        return out;
    }
    out.readOk = true;
    out.toks   = wm::lex(src, out.diags);
    out.stmts  = wm::parse(out.toks, out.diags);
    wm::scanDirectives(out.stmts, out.world, out.diags);
    wm::buildObjects(out.stmts, out.world, kernel, out.diags);
    wm::checkNames(out.stmts, out.world, kernel, out.diags);
    if (out.world.beginCount == 0) {
        wm::push(out.diags, wm::Layer::wm, wm::Level::error, 2001, 1, 1,
                 "the chart has no 'begin': it never leaves the init section");
    }
    if (wm::errorCount(out.diags) == 0) {
        wm::compileChart(out.stmts, out.world, kernel, out.prog, out.diags);
    }
    return out;
}

int countWarnings(const std::vector<wm::Diag>& diags) {
    int n = 0;
    for (const wm::Diag& d : diags) {
        if (d.level == wm::Level::warn) ++n;
    }
    return n;
}

void usage() {
    std::printf("wm01 %s - WindowsMove v0.1, batch 4 (wmb + player)\n\n", kVersion);
    std::printf("  wm01 --check <file.wmc>              lex, parse, objects, names, compile\n");
    std::printf("  wm01 --compile <file.wmc>            dump objects / init / tracks / events\n");
    std::printf("  wm01 --at <ms[,ms…]> <file.wmc>      sample every parameter at those times\n");
    std::printf("  wm01 --emit <file.wmc> <out.wmb>     compile and write the binary\n");
    std::printf("  wm01 --dump <file.wmb>               read a binary back and dump it\n");
    std::printf("  wm01 --play <file.wmb> [title]       play it; with a title, drive that window\n");
    std::printf("  wm01 --frames <ms> <file.wmc>        headless run of a chart, one line per step\n");
    std::printf("  wm01 --ast <file.wmc>                dump the statement tree\n");
    std::printf("  wm01 --objects <file.wmc>            dump the object table\n");
    std::printf("  wm01 --tokens <file.wmc>             dump the token stream\n");
    std::printf("  wm01 --symbols                       dump the kernel symbol table\n");
    std::printf("  wm01 --version\n");
}

} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);

    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    if (args.empty()) {
        usage();
        return 0;
    }

    const std::string& cmd = args[0];
    if (cmd == "--version") {
        std::printf("wm01 %s\n", kVersion);
        return 0;
    }
    if (cmd == "--help" || cmd == "-h") {
        usage();
        return 0;
    }

    std::vector<wm::Diag> kernelDiags;
    wm::SymTable kernel = wm::kernelSymbols(kernelDiags);

    if (cmd == "--symbols") {
        if (!kernelDiags.empty()) printDiags("<kernel>", kernelDiags);
        dumpSymbols(kernel);
        return kernelDiags.empty() ? 0 : 1;
    }

    const bool isCheck   = (cmd == "--check");
    const bool isCompile = (cmd == "--compile");
    const bool isAt      = (cmd == "--at");
    const bool isAst     = (cmd == "--ast");
    const bool isObjects = (cmd == "--objects");
    const bool isTokens  = (cmd == "--tokens");
    const bool isEmit    = (cmd == "--emit");
    const bool isDump    = (cmd == "--dump");
    const bool isPlay    = (cmd == "--play");
    const bool isFrames  = (cmd == "--frames");
    if (!isCheck && !isCompile && !isAt && !isAst && !isObjects && !isTokens &&
        !isEmit && !isDump && !isPlay && !isFrames) {
        std::printf("unknown command: %s\n\n", cmd.c_str());
        usage();
        return 2;
    }

    // --dump / --play 吃的是二进制，不走编译
    if (isDump || isPlay) {
        if (args.size() < 2) {
            std::printf("%s needs a .wmb file\n", cmd.c_str());
            return 2;
        }
        wm::Program prog;
        std::vector<wm::Diag> diags;
        const std::string path = args[1];
        if (!wm::readWmb(path, kernel, prog, diags)) {
            printDiags(path, diags);
            return 1;
        }
        if (isDump) {
            dumpProgram(prog);
            return 0;
        }
        const double duration = wm::programDuration(prog);
        if (args.size() >= 3) {
            void* hwnd = nullptr;
            std::string title;
            if (!wm::findWindowByTitle(args[2], &hwnd, title)) {
                std::printf("no visible window whose title contains \"%s\"\n", args[2].c_str());
                return 2;
            }
            std::printf("playing on \"%s\" for %gms\n", title.c_str(), duration);
            std::string err;
            if (!wm::playToWindow(prog, hwnd, duration, err)) {
                std::printf("playback failed: %s\n", err.c_str());
                return 1;
            }
            return 0;
        }
        // 没有窗口名：走 headless，一步一步打给人看
        wm::playHeadless(prog, 100.0, duration, [](double t, const wm::Frame& frame) {
            std::printf("%6.0fms", t);
            for (const auto& kv : frame) std::printf("  %s=%.3f", kv.first.c_str(), kv.second);
            std::printf("\n");
        });
        return 0;
    }

    // --at / --emit / --frames 的参数顺序各自不同，先理出来
    std::vector<double> times;
    double frameStep = 100.0;
    size_t pathArg = 1;
    std::string outPath;

    if (isAt) {
        if (args.size() < 3) {
            std::printf("--at needs a time list and a file: --at 0,450,900 chart.wmc\n");
            return 2;
        }
        const std::string list = args[1];
        size_t start = 0;
        for (;;) {
            const size_t comma = list.find(',', start);
            const std::string one = list.substr(start, comma == std::string::npos
                                                           ? std::string::npos
                                                           : comma - start);
            if (!one.empty()) times.push_back(std::atof(one.c_str()));
            if (comma == std::string::npos) break;
            start = comma + 1;
        }
        pathArg = 2;
    } else if (isFrames) {
        if (args.size() < 3) {
            std::printf("--frames needs a step and a file: --frames 100 chart.wmc\n");
            return 2;
        }
        frameStep = std::atof(args[1].c_str());
        pathArg   = 2;
    } else if (isEmit) {
        if (args.size() < 3) {
            std::printf("--emit needs a chart and an output file: --emit chart.wmc out.wmb\n");
            return 2;
        }
        outPath = args[2];
    }

    if (args.size() <= pathArg) {
        std::printf("%s needs a file\n", cmd.c_str());
        return 2;
    }
    const std::string path = args[pathArg];

    if (isTokens) {
        Loaded loaded = loadChart(path, kernel);
        if (!loaded.readOk) {
            printDiags(path, loaded.diags);
            return 2;
        }
        for (const wm::Token& t : loaded.toks) {
            std::printf("%4d:%-3d %-9s", t.line, t.col, wm::tokText(t.kind));
            if (t.kind == wm::Tok::number) {
                std::printf(" %g (%s)\n", t.value, t.unit.empty() ? "ms" : t.unit.c_str());
            } else if (t.kind == wm::Tok::eol || t.kind == wm::Tok::end) {
                std::printf("\n");
            } else {
                std::printf(" %s\n", t.text.c_str());
            }
        }
        if (!loaded.diags.empty()) printDiags(path, loaded.diags);
        return wm::errorCount(loaded.diags) == 0 ? 0 : 1;
    }

    Loaded loaded = loadChart(path, kernel);
    if (!loaded.readOk) {
        printDiags(path, loaded.diags);
        return 2;
    }
    const int errs = wm::errorCount(loaded.diags);

    if (isAst) {
        dumpStmts(loaded.stmts, 0);
        if (!loaded.diags.empty()) printDiags(path, loaded.diags);
        return errs == 0 ? 0 : 1;
    }
    if (isObjects) {
        dumpObjects(loaded.world);
        if (!loaded.diags.empty()) printDiags(path, loaded.diags);
        return errs == 0 ? 0 : 1;
    }
    if (isCompile) {
        if (errs == 0) dumpProgram(loaded.prog);
        if (!loaded.diags.empty()) printDiags(path, loaded.diags);
        return errs == 0 ? 0 : 1;
    }
    if (isAt) {
        if (errs == 0) dumpSamples(loaded.prog, times);
        if (!loaded.diags.empty()) printDiags(path, loaded.diags);
        return errs == 0 ? 0 : 1;
    }
    if (isEmit) {
        if (!loaded.diags.empty()) printDiags(path, loaded.diags);
        if (errs != 0) return 1;
        if (!wm::writeWmb(outPath, loaded.prog, loaded.diags)) {
            printDiags(outPath, loaded.diags);
            return 1;
        }
        std::printf("[WMB] %s  %zu objects, %zu tracks, %zu events\n", outPath.c_str(),
                    loaded.prog.objects.size(), loaded.prog.tracks.size(),
                    loaded.prog.events.size());
        return 0;
    }
    if (isFrames) {
        if (!loaded.diags.empty()) printDiags(path, loaded.diags);
        if (errs != 0) return 1;
        const double duration = wm::programDuration(loaded.prog);
        wm::playHeadless(loaded.prog, frameStep, duration, [](double t, const wm::Frame& frame) {
            std::printf("%6.0fms", t);
            for (const auto& kv : frame) std::printf("  %s=%.3f", kv.first.c_str(), kv.second);
            std::printf("\n");
        });
        return 0;
    }

    if (!loaded.diags.empty()) printDiags(path, loaded.diags);
    const int warns = countWarnings(loaded.diags);
    if (isCheck) {
        if (errs == 0) {
            std::printf("[OK] %s  %zu tokens, %zu statements, %zu objects, %zu tracks, %zu events, %d warning(s)\n",
                        path.c_str(), loaded.toks.size(), loaded.stmts.size(),
                        loaded.world.objects.size(), loaded.prog.tracks.size(),
                        loaded.prog.events.size(), warns);
        } else {
            std::printf("[FAIL] %s  %d error(s), %d warning(s)\n", path.c_str(), errs, warns);
        }
    }
    return errs == 0 ? 0 : 1;
}