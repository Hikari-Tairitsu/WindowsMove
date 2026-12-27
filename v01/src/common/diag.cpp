#include "diag.h"

#include <cstdio>

namespace wm {

const char* layerText(Layer l) {
    switch (l) {
    case Layer::link: return "LNK";
    case Layer::pre:  return "PRE";
    case Layer::bin:  return "BIN";
    case Layer::run:  return "RUN";
    case Layer::wm:   break;
    }
    return "WM";
}

const char* levelText(Level v) {
    switch (v) {
    case Level::note: return "note";
    case Level::warn: return "warning";
    case Level::error: break;
    }
    return "error";
}

std::string codeText(const Diag& d) {
    char buf[16];
    std::snprintf(buf, sizeof buf, "%s%04d", layerText(d.layer), d.code);
    return std::string(buf);
}

void push(std::vector<Diag>& list, Layer l, Level v, int code, int line, int col, std::string msg) {
    Diag d;
    d.layer = l;
    d.level = v;
    d.code  = code;
    d.line  = line;
    d.col   = col;
    d.msg   = std::move(msg);
    list.push_back(std::move(d));
}

int errorCount(const std::vector<Diag>& list) {
    int n = 0;
    for (const Diag& d : list) {
        if (d.level == Level::error) ++n;
    }
    return n;
}

} // namespace wm