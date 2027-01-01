#include "link.h"

#include "seeds.h"
#include "value.h"

namespace wm {
namespace {

const std::string* asName(const Value& v) {
    return v.kind == VKind::ident ? &v.text : nullptr;
}

void warn(std::vector<Diag>& diags, int code, int line, int col, std::string msg) {
    push(diags, Layer::link, Level::warn, code, line, col, std::move(msg));
}

void error(std::vector<Diag>& diags, int code, int line, int col, std::string msg) {
    push(diags, Layer::link, Level::error, code, line, col, std::move(msg));
}

} // namespace

void scanDirectives(const std::vector<Stmt>& stmts, World& world, std::vector<Diag>& diags) {
    // 指令区：指令必须都写在任何语句之前。第一条非指令语句就是它的右边界，
    // 之后再出现 `#…` 就是位置错（LNK2005）——不静默收下。
    bool pastHeader = false;
    for (const Stmt& s : stmts) {
        if (!s.hasHead) { pastHeader = true; continue; }

        if (s.head.rfind('#', 0) == 0) {
            if (pastHeader) {
                error(diags, 2005, s.line, s.col, "'" + s.head +
                    "' belongs to the directive area: it must stand before any statement");
            }
            if (s.head == "#lang") {
                // v0.1 只有语言版本 1；写别的（或没写）就是认不出
                const Value* v = s.args.empty() ? nullptr : &s.args[0].value;
                if (!v || v->kind != VKind::number || v->num != 1.0) {
                    error(diags, 2006, s.line, s.col,
                          "'#lang 1': this build reads language version 1 only");
                }
                continue;
            }
            if (s.head == "#module") {
                if (!s.args.empty()) {
                    if (const std::string* n = asName(s.args[0].value)) world.unit = *n;
                }
                continue;
            }
            if (s.head == "#randseed") {
                // 谱面只说"种子怎么来"，不给数值（docs/LINKER.md §5.11）
                const std::string* n = s.args.empty() ? nullptr : asName(s.args[0].value);
                if (!n) {
                    error(diags, 2007, s.line, s.col,
                          "'#randseed' takes a seed-source name: '#randseed entropy'");
                    continue;
                }
                if (!findSeedSource(*n)) {
                    error(diags, 2010, s.args[0].value.line, s.args[0].value.col,
                          "no such seed source '" + *n + "'");
                    continue;
                }
                world.seedSource = *n;     // 写两行就是后一行覆盖前一行
                continue;
            }
            if (s.head == "#include") {
                warn(diags, 3001, s.line, s.col, "#include is accepted but not expanded yet in v0.1");
                continue;
            }
            if (s.head == "#plugin") {
                warn(diags, 3002, s.line, s.col,
                     "#plugin is registered but plugins are not loaded in v0.1");
                continue;
            }
            if (s.head == "#define") {
                warn(diags, 3003, s.line, s.col,
                     "#define prefabs are declared but not derived yet in v0.1");
                world.prefabsDeclared = true;
                continue;
            }
            // 认不出的指令：说"没有这个指令"，不吞掉
            error(diags, 2004, s.line, s.col, "no such directive '" + s.head + "'");
            continue;
        }

        pastHeader = true;
    }
}

} // namespace wm
