#include "pipeline.h"

#include <cstdio>
#include <utility>

#include "compile.h"
#include "link.h"
#include "parse.h"

namespace wm {

bool readFileUtf8(const std::string& path, std::string& out, std::string& err) {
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

Loaded loadSource(const std::string& src, const std::string& name, const SymTable& kernel) {
    (void)name;   // 报错位置靠行列表，文件名由调用方在打印时给
    Loaded out;
    out.readOk  = true;
    out.toks    = lex(src, out.diags);
    out.stmts   = parse(out.toks, out.diags);
    scanDirectives(out.stmts, out.world, out.diags);     // 链接层：约定区登记
    scanLandmarks(out.stmts, out.world, out.diags);      // 预处理层：数 begin
    buildObjects(out.stmts, out.world, kernel, out.diags);
    auditResources(out.world, out.diags);               // 资源表与内容两向校对
    checkNames(out.stmts, out.world, kernel, out.diags);
    if (out.world.beginCount == 0) {
        push(out.diags, Layer::wm, Level::error, 2001, 1, 1,
             "the chart has no 'begin': it never leaves the init section");
    }
    if (errorCount(out.diags) == 0) {
        // 预处理器出口：静态区（对象表 + 初值表）先交给缓冲区，编译段只往里添事件
        buildInitialValues(out.world, out.prog);
        compileChart(out.stmts, out.world, kernel, out.prog, out.diags);
    }
    return out;
}

Loaded loadChart(const std::string& path, const SymTable& kernel) {
    std::string src;
    std::string err;
    if (!readFileUtf8(path, src, err)) {
        Loaded out;
        push(out.diags, Layer::wm, Level::error, 1001, 0, 0, err + ": " + path);
        return out;
    }
    return loadSource(src, path, kernel);
}

} // namespace wm