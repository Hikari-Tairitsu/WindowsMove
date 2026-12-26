// v0.1 的第一批：词法 + 符号表 + --check。
// 现在能做的只有三件事：把字切开、把内核基础集装上、把错报在正确的位置与层。
// 语法树、对象图、wmb、播放都在后面的批次（docs/COMPILER.md §10.3）。

#include <windows.h>

#include <cstdio>
#include <string>
#include <vector>

#include "diag.h"
#include "lex.h"
#include "sym.h"

namespace {

const char* kVersion = "0.1.0-batch1";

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

    // 允许 UTF-8 BOM，但不留它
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

void dumpTokens(const std::vector<wm::Token>& toks) {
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
}

void dumpSymbols(const wm::SymTable& tbl) {
    for (const wm::Sym& s : tbl.items()) {
        if (s.kind == wm::SymKind::verb) {
            std::printf("%-10s %-12s %s\n", wm::symKindText(s.kind), wm::verbClassText(s.vclass), s.name.c_str());
        } else {
            std::printf("%-10s %-12s %s\n", wm::symKindText(s.kind), "-", s.name.c_str());
        }
    }
}

// 第一批能做的结构检查只有括号配对：块、参数、修饰词都不能悬着
void checkBrackets(const std::vector<wm::Token>& toks, std::vector<wm::Diag>& diags) {
    struct Open { wm::Tok kind; int line; int col; };
    std::vector<Open> stack;

    auto nameOf = [](wm::Tok k) -> const char* {
        switch (k) {
        case wm::Tok::lbrace: return "{";
        case wm::Tok::lparen: return "(";
        case wm::Tok::lbrack: return "[";
        case wm::Tok::langle: return "<";
        default: return "?";
        }
    };

    for (const wm::Token& t : toks) {
        switch (t.kind) {
        case wm::Tok::lbrace:
        case wm::Tok::lparen:
        case wm::Tok::lbrack:
        case wm::Tok::langle:
            stack.push_back(Open{t.kind, t.line, t.col});
            break;
        case wm::Tok::rbrace:
        case wm::Tok::rparen:
        case wm::Tok::rbrack:
        case wm::Tok::rangle: {
            wm::Tok want = wm::Tok::end;
            switch (t.kind) {
            case wm::Tok::rbrace: want = wm::Tok::lbrace; break;
            case wm::Tok::rparen: want = wm::Tok::lparen; break;
            case wm::Tok::rbrack: want = wm::Tok::lbrack; break;
            default:              want = wm::Tok::langle; break;
            }
            if (stack.empty()) {
                wm::push(diags, wm::Layer::wm, wm::Level::error, 1020, t.line, t.col,
                         std::string("closing '") + wm::tokText(t.kind) + "' without an opener");
            } else if (stack.back().kind != want) {
                const Open o = stack.back();
                stack.pop_back();
                wm::push(diags, wm::Layer::wm, wm::Level::error, 1021, t.line, t.col,
                         std::string("closing '") + wm::tokText(t.kind) + "' does not match '" +
                             nameOf(o.kind) + "' opened at " + std::to_string(o.line) + ":" +
                             std::to_string(o.col));
            } else {
                stack.pop_back();
            }
            break;
        }
        default:
            break;
        }
    }

    for (const Open& o : stack) {
        wm::push(diags, wm::Layer::wm, wm::Level::error, 1022, o.line, o.col,
                 std::string("'") + nameOf(o.kind) + "' is never closed");
    }
}

void usage() {
    std::printf("wm01 %s - WindowsMove v0.1, batch 1 (lexer + symbol table)\n\n", kVersion);
    std::printf("  wm01 --check <file.wmc>    lex the chart and report what is wrong\n");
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
        std::printf("\n%zu entries\n", kernel.items().size());
        return diags.empty() ? 0 : 1;
    }

    if (cmd != "--check" && cmd != "--tokens") {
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

    if (cmd == "--tokens") {
        dumpTokens(toks);
    } else {
        checkBrackets(toks, diags);
    }

    if (!diags.empty()) printDiags(path, diags);

    const int errs = wm::errorCount(diags);
    if (cmd == "--check") {
        if (errs == 0) {
            std::printf("[OK] %s  %zu tokens, %zu kernel symbols\n", path.c_str(), toks.size(),
                        kernel.items().size());
        } else {
            std::printf("[FAIL] %s  %d error(s)\n", path.c_str(), errs);
        }
    }
    return errs == 0 ? 0 : 1;
}