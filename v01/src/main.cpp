// v0.1 第二批：结构树 + 初始化段收集 + 对象表 + 名字检查。
// 三遍：指令与界标 → 建对象挂组件发编号 → 所有语句的名字与路径。

#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "ast.h"
#include "comp.h"
#include "diag.h"
#include "lex.h"
#include "parse.h"
#include "sema.h"
#include "sym.h"

namespace {

const char* kVersion = "0.1.0-batch2";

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
        std::printf("$%s$", v.text.c_str());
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

void usage() {
    std::printf("wm01 %s - WindowsMove v0.1, batch 2 (structure + objects)\n\n", kVersion);
    std::printf("  wm01 --check <file.wmc>    lex, parse, build objects, check names\n");
    std::printf("  wm01 --ast <file.wmc>      dump the statement tree\n");
    std::printf("  wm01 --objects <file.wmc>  dump the object table\n");
    std::printf("  wm01 --tokens <file.wmc>   dump the token stream\n");
    std::printf("  wm01 --symbols             dump the kernel symbol table\n");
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

    std::vector<wm::Diag> diags;
    wm::SymTable kernel = wm::kernelSymbols(diags);

    if (cmd == "--symbols") {
        if (!diags.empty()) printDiags("<kernel>", diags);
        dumpSymbols(kernel);
        return diags.empty() ? 0 : 1;
    }

    const bool isCheck   = (cmd == "--check");
    const bool isAst     = (cmd == "--ast");
    const bool isObjects = (cmd == "--objects");
    const bool isTokens  = (cmd == "--tokens");
    if (!isCheck && !isAst && !isObjects && !isTokens) {
        std::printf("unknown command: %s\n\n", cmd.c_str());
        usage();
        return 2;
    }
    if (args.size() < 2) {
        std::printf("%s needs a file\n", cmd.c_str());
        return 2;
    }

    const std::string path = args[1];
    std::string src;
    std::string err;
    if (!readFile(path, src, err)) {
        std::printf("%s: error: %s\n", path.c_str(), err.c_str());
        return 2;
    }

    std::vector<wm::Token> toks = wm::lex(src, diags);
    if (isTokens) {
        for (const wm::Token& t : toks) {
            std::printf("%4d:%-3d %-9s", t.line, t.col, wm::tokText(t.kind));
            if (t.kind == wm::Tok::number) {
                std::printf(" %g (%s)\n", t.value, t.unit.empty() ? "ms" : t.unit.c_str());
            } else if (t.kind == wm::Tok::eol || t.kind == wm::Tok::end) {
                std::printf("\n");
            } else {
                std::printf(" %s\n", t.text.c_str());
            }
        }
        if (!diags.empty()) printDiags(path, diags);
        return wm::errorCount(diags) == 0 ? 0 : 1;
    }

    std::vector<wm::Stmt> stmts = wm::parse(toks, diags);

    wm::World world;
    wm::scanDirectives(stmts, world, diags);
    wm::buildObjects(stmts, world, kernel, diags);
    wm::checkNames(stmts, world, kernel, diags);
    if (world.beginCount == 0) {
        wm::push(diags, wm::Layer::wm, wm::Level::error, 2001, 1, 1,
                 "the chart has no 'begin': it never leaves the init section");
    }

    if (isAst) {
        dumpStmts(stmts, 0);
        if (!diags.empty()) printDiags(path, diags);
        return wm::errorCount(diags) == 0 ? 0 : 1;
    }
    if (isObjects) {
        dumpObjects(world);
        if (!diags.empty()) printDiags(path, diags);
        return wm::errorCount(diags) == 0 ? 0 : 1;
    }

    if (!diags.empty()) printDiags(path, diags);

    const int errs  = wm::errorCount(diags);
    int warns = 0;
    for (const wm::Diag& d : diags) {
        if (d.level == wm::Level::warn) ++warns;
    }
    if (isCheck) {
        if (errs == 0) {
            std::printf("[OK] %s  %zu tokens, %zu statements, %zu objects, %d warning(s)\n",
                        path.c_str(), toks.size(), stmts.size(), world.objects.size(), warns);
        } else {
            std::printf("[FAIL] %s  %d error(s), %d warning(s)\n", path.c_str(), errs, warns);
        }
    }
    return errs == 0 ? 0 : 1;
}