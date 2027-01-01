// v0.1 第四批：.wmb 读写 + 播放。
// 一条命令一件事：--check 全跑一遍，--compile 摊开给人看，--at 取样核对，
// --emit 出二进制，--dump 读回来，--play 走时间轴。

#include <windows.h>

#include <cstdio>
#include <cstdlib>
#include <string>
#include <vector>

#include "ast.h"
#include "buffer.h"
#include "comp.h"
#include "diag.h"
#include "gen.h"
#include "lex.h"
#include "parse.h"
#include "pipeline.h"
#include "render.h"
#include "selftest.h"
#include "seeds.h"
#include "pre.h"
#include "sym.h"
#include "wmb.h"
#include "wma.h"

namespace {

const char* kVersion = "0.1.0-batch10";

using wm::Loaded;
using wm::loadChart;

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
        std::printf("  %-34s %-10s%s\n", e.path.c_str(), wm::valText(e.value).c_str(),
                    e.fromChart ? "" : "  (default)");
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
        }
        std::printf("\n");
    }

    std::printf("\nevents (%zu)\n", prog.events.size());
    for (const wm::Event& ev : prog.events) {
        switch (ev.kind) {
        case wm::EventKind::track: {
            const char* path = "-";
            if (ev.track >= 0 && static_cast<size_t>(ev.track) < prog.tracks.size()) {
                path = prog.tracks[static_cast<size_t>(ev.track)].pathText.c_str();
            }
            std::printf("  %8gms  track  #%-3d %s\n", ev.time, ev.track, path);
            break;
        }
        case wm::EventKind::set:
            std::printf("  %8gms  set    %-34s = %s\n", ev.time, ev.path.c_str(),
                        wm::valText(ev.value).c_str());
            break;
        case wm::EventKind::spawn:
            std::printf("  %8gms  spawn  %s\n", ev.time, ev.object.c_str());
            break;
        }
    }
}

void dumpSamples(const wm::Program& prog, const std::vector<double>& times) {
    for (double t : times) {
        std::printf("t = %gms\n", t);
        for (const auto& kv : wm::sampleAt(prog, t)) {
            std::printf("  %-34s %10s\n", kv.first.c_str(), wm::valText(kv.second).c_str());
        }
        std::printf("\n");
    }
}

// 一份谱面的完整前半程搬到了 pipeline.h（--check / --selftest 共用一条路），
// 这里只留打印与命令分发。

// 这份谱面有没有对自己的窗口说过点什么活法（说了就走真窗口，不说了就走 headless）
const char* kindText(wm::ValKind k) {
    if (k == wm::ValKind::boo) return "bool";
    if (k == wm::ValKind::text) return "text";
    return "num";
}

// 采样表里已经没有语法了，只剩名字、值和时刻——这就是"缓冲区之后只有值"的样子
void dumpSampled(const wm::Sampled& sm) {
    std::printf("sampled table: %gms, step %gms, %zu objects, %zu channels, %zu own windows\n",
                sm.duration, sm.step, sm.objects.size(), sm.channels.size(),
                sm.ownWindows.size());

    for (const wm::SampledObject& o : sm.objects) {
        std::printf("  object %-14s window:%s arranged:%s\n", o.name.c_str(),
                    o.hasWindow ? "yes" : "no", o.arranged ? "yes" : "no");
    }
    for (const wm::OwnWindow& ow : sm.ownWindows) {
        std::printf("  own window %-12s at %gms\n", ow.object.c_str(), ow.start);
    }

    std::printf("\nchannels (%zu)\n", sm.channels.size());
    for (const wm::SampleChannel& ch : sm.channels) {
        if (ch.kind == wm::ValKind::num) {
            const double first = ch.grid.empty() ? 0.0 : ch.grid.front();
            const double last  = ch.grid.empty() ? 0.0 : ch.grid.back();
            std::printf("  %-34s num   %5zu cells  %g .. %g\n", ch.path.c_str(),
                        ch.grid.size(), first, last);
        } else {
            std::printf("  %-34s %-5s %5zu marks", ch.path.c_str(),
                        kindText(ch.kind), ch.marks.size());
            for (const auto& mark : ch.marks) {
                std::printf("  %g=%s", mark.first, wm::valText(mark.second).c_str());
            }
            std::printf("\n");
        }
    }
}

bool hasWindowWork(const wm::Program& prog) {
    for (const wm::Event& ev : prog.events) {
        if (ev.kind == wm::EventKind::spawn) return true;
        if (ev.kind == wm::EventKind::set && ev.path.find(".window.") != std::string::npos) {
            return true;
        }
    }
    for (const wm::InitEntry& e : prog.inits) {
        if (!e.fromChart) continue;
        if (e.path.find(".window.") == std::string::npos) continue;
        if (e.path.find("ifBind") != std::string::npos ||
            e.path.find("targetTitle") != std::string::npos) {
            return true;
        }
    }
    return false;
}

int countWarnings(const std::vector<wm::Diag>& diags) {
    int n = 0;
    for (const wm::Diag& d : diags) {
        if (d.level == wm::Level::warn) ++n;
    }
    return n;
}

void usage() {
    std::printf("wm01 %s - WindowsMove v0.1, batch 10 (sampled tables)\n\n", kVersion);
    std::printf("  wm01 --check <file.wmc>              lex, parse, objects, names, compile\n");
    std::printf("  wm01 --compile <file.wmc>            dump objects / init / tracks / events\n");
    std::printf("  wm01 --at <ms[,ms…]> <file.wmc>      sample every parameter at those times\n");
    std::printf("  wm01 --emit <file.wmc> <out.wmb>     compile and write the binary\n");
    std::printf("  wm01 --dump <file.wmb>               read a binary back and dump it\n");
    std::printf("  wm01 --play <file.wmb|wma> [title]   play it; a title binds the windows the chart leaves alone\n");
    std::printf("  wm01 --bake <chart.wmc> <out.wma> [stepMs]  bake the values into a pure table\n");
    std::printf("  wm01 --pack <file.wma> <out.exe>     wrap a table into a self-playing exe\n");
    std::printf("  wm01 --frames <ms> <file.wmc>        headless run of a chart, one line per step\n");
    std::printf("  wm01 --ast <file.wmc>                dump the statement tree\n");
    std::printf("  wm01 --objects <file.wmc>            dump the object table\n");
    std::printf("  wm01 --tokens <file.wmc>             dump the token stream\n");
    std::printf("  wm01 --symbols                       dump the kernel symbol table\n");
    std::printf("  wm01 --selftest                      run the built-in regression (no files)\n");
    std::printf("  wm01 --rect <title>                  print a window's screen rect (diagnostic)\n");
    std::printf("  wm01 --version\n");
}

} // namespace

int main(int argc, char** argv) {
    SetConsoleOutputCP(CP_UTF8);

    std::vector<std::string> args;
    for (int i = 1; i < argc; ++i) args.emplace_back(argv[i]);
    if (args.empty()) {
        // 打包出来的 exe：无参启动时，尾巴上那份采样表就是全部内容
        wm::Sampled sm;
        std::string err;
        if (wm::embeddedSample(sm, err)) {
            if (!wm::playSampled(sm, std::string(), sm.duration, err)) {
                std::printf("playback failed: %s\n", err.c_str());
                return 1;
            }
            return 0;
        }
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

    if (cmd == "--selftest") {
        if (!kernelDiags.empty()) {
            printDiags("<kernel>", kernelDiags);
            return 1;
        }
        return wm::runSelfTest(kernel) == 0 ? 0 : 1;
    }

    // 量一个窗口现在的屏幕矩形：播放前后各跑一次，就知道窗口有没有真的动
    if (cmd == "--rect") {
        if (args.size() < 2) {
            std::printf("--rect needs a window title\n");
            return 2;
        }
        void* hwnd = nullptr;
        std::string title;
        if (!wm::findWindowByTitle(args[1], &hwnd, title)) {
            std::printf("no visible window whose title contains \"%s\"\n", args[1].c_str());
            return 2;
        }
        int l = 0;
        int t = 0;
        int w = 0;
        int h = 0;
        if (!wm::windowRect(hwnd, l, t, w, h)) {
            std::printf("cannot read the rect of \"%s\"\n", title.c_str());
            return 1;
        }
        std::printf("%s  L=%d T=%d W=%d H=%d\n", title.c_str(), l, t, w, h);
        return 0;
    }

    // 生成器：把值打包成 .wma / .exe。它不在播放链路上，只是缓冲区的下游
    if (cmd == "--bake") {
        if (args.size() < 3) {
            std::printf("--bake needs a chart and an output file: --bake chart.wmc out.wma [stepMs]\n");
            return 2;
        }
        const double step = args.size() >= 4 ? std::atof(args[3].c_str()) : 10.0;
        Loaded loaded = loadChart(args[1], kernel);
        if (!loaded.readOk) {
            printDiags(args[1], loaded.diags);
            return 2;
        }
        if (!loaded.diags.empty()) printDiags(args[1], loaded.diags);
        if (wm::errorCount(loaded.diags) != 0) return 1;
        std::string err;
        if (!wm::bakeToWma(loaded.prog, step, args[2], err)) {
            std::printf("bake failed: %s\n", err.c_str());
            return 1;
        }
        return 0;
    }

    if (cmd == "--pack") {
        if (args.size() < 3) {
            std::printf("--pack needs a table and an output exe: --pack in.wma out.exe\n");
            return 2;
        }
        std::string err;
        if (!wm::packExe(args[1], args[2], err)) {
            std::printf("pack failed: %s\n", err.c_str());
            return 1;
        }
        return 0;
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

    // --dump / --play 吃的是二进制产物，不走编译：.wmb 是缓冲区，.wma 是采样表
    if (isDump || isPlay) {
        if (args.size() < 2) {
            std::printf("%s needs a .wmb or .wma file\n", cmd.c_str());
            return 2;
        }
        const std::string path = args[1];
        const bool isTable =
            path.size() >= 4 && path.compare(path.size() - 4, 4, ".wma") == 0;
        if (isDump && isTable) {
            wm::Sampled sm;
            std::string err;
            if (!wm::readWma(path, sm, err)) {
                std::printf("%s: %s\n", path.c_str(), err.c_str());
                return 1;
            }
            dumpSampled(sm);
            return 0;
        }
        if (isPlay && isTable) {
            wm::Sampled sm;
            std::string err;
            if (!wm::readWma(path, sm, err)) {
                std::printf("%s: %s\n", path.c_str(), err.c_str());
                return 1;
            }
            bool arrangesWindows = !sm.ownWindows.empty();
            for (const wm::SampledObject& o : sm.objects) {
                if (o.arranged) arrangesWindows = true;
            }
            if (args.size() >= 3 || arrangesWindows) {
                const std::string fallback = args.size() >= 3 ? args[2] : std::string();
                if (!fallback.empty()) std::printf("fallback title \"%s\"\n", fallback.c_str());
                std::printf("playing %gms from a sampled table\n", sm.duration);
                if (!wm::playSampled(sm, fallback, sm.duration, err)) {
                    std::printf("playback failed: %s\n", err.c_str());
                    return 1;
                }
                return 0;
            }
            wm::playHeadless(sm, 100.0, sm.duration, [](double t, const wm::Frame& frame) {
                std::printf("%6.0fms", t);
                for (const auto& kv : frame) std::printf("  %s=%s", kv.first.c_str(), wm::valText(kv.second).c_str());
                std::printf("\n");
            });
            return 0;
        }

        wm::Program prog;
        std::vector<wm::Diag> diags;
        if (!wm::readWmb(path, kernel, prog, diags)) {
            printDiags(path, diags);
            return 1;
        }
        // 谱面声明的选取方式名在 .wmb 里，是本机得提供的一档。
        // 名字查不到就是"这个播放器没有那档"，加载期报 BIN4007（docs/ERRORS.md）
        if (!wm::findSeedSource(prog.seedSource)) {
            std::printf("%s: error BIN4007: this build has no seed source '%s'\n",
                        path.c_str(), prog.seedSource.c_str());
            return 1;
        }

        // 装载期的最后一步（docs/PLAYER.md §4.2）：取一次种子，把候选组洗一遍，
        // 每个用处按自己的序号取定一项。走完这一步缓冲区里没有"待定"了，
        // 渲染器拿到的全是算好的纯数据——它不参与挑选，也看不见这一次有没有随机。
        // 种子值不落盘：想复现就记下这一行。
        {
            std::string usedName;
            const std::uint64_t sessionSeed = wm::takeSessionSeed(prog.seedSource, usedName);
            std::printf("[seed] %llu (%s)\n", static_cast<unsigned long long>(sessionSeed),
                        usedName.c_str());
            std::vector<wm::Diag> pickDiags;
            if (!wm::resolvePicks(prog, sessionSeed, pickDiags)) {
                printDiags(path, pickDiags);
                return 1;
            }
        }
        if (isDump) {
            dumpProgram(prog);
            return 0;
        }
        const double duration = wm::programDuration(prog);
        if (args.size() >= 3 || hasWindowWork(prog)) {
            // 谱面自己说了怎么活（bindWindow / selfGenerate）就照它来；
            // 命令行给的标题只是给"谱面没安排"的对象补一条 0 时刻的模糊绑定
            const std::string fallback = args.size() >= 3 ? args[2] : std::string();
            if (!fallback.empty()) std::printf("fallback title \"%s\"\n", fallback.c_str());
            std::printf("playing for %gms\n", duration);
            std::string err;
            if (!wm::playProgram(prog, fallback, duration, err)) {
                std::printf("playback failed: %s\n", err.c_str());
                return 1;
            }
            return 0;
        }
        // 没有窗口名：走 headless，一步一步打给人看
        wm::playHeadless(prog, 100.0, duration, [](double t, const wm::Frame& frame) {
            std::printf("%6.0fms", t);
            for (const auto& kv : frame) std::printf("  %s=%s", kv.first.c_str(), wm::valText(kv.second).c_str());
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
            for (const auto& kv : frame) std::printf("  %s=%s", kv.first.c_str(), wm::valText(kv.second).c_str());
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