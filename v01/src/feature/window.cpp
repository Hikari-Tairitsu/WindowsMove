#include "window.h"

#include <cmath>

#if defined(_WIN32)
#  ifndef WIN32_LEAN_AND_MEAN
#    define WIN32_LEAN_AND_MEAN
#  endif
#  ifndef NOMINMAX
#    define NOMINMAX
#  endif
#  include <windows.h>
#endif

namespace wm {

namespace {

bool readBool(const Frame& frame, const std::string& path, bool def) {
    if (const Val* v = valAt(frame, path)) {
        if (v->kind == ValKind::boo) return v->boo;
        if (v->kind == ValKind::num) return v->num != 0.0;
    }
    return def;
}

} // namespace

WindowWant windowWantOf(const Frame& frame, const std::string& object) {
    const std::string base = object + ".window.";
    WindowWant w;
    w.bind = readBool(frame, base + "ifBind", false);
    if (const Val* t = valAt(frame, base + "targetTitle")) {
        if (t->kind == ValKind::text) w.title = t->text;
    }
    w.fuzzy = readBool(frame, base + "ifFuzzy", false);
    w.show  = readBool(frame, base + "ifShow", true);
    return w;
}

WindowBox windowBoxOf(const Frame& frame, const std::string& object) {
    const std::string prefix = object + ".";
    const double px = numAt(frame, prefix + "transformer.position.x", 0.0);
    const double py = numAt(frame, prefix + "transformer.position.y", 0.0);
    const double ox = numAt(frame, prefix + "window.displayOffset.x", 0.0);
    const double oy = numAt(frame, prefix + "window.displayOffset.y", 0.0);
    const double w  = numAt(frame, prefix + "window.size.width", 640.0);
    const double h  = numAt(frame, prefix + "window.size.height", 480.0);

    int screenW = 1920;
    int screenH = 1080;
#if defined(_WIN32)
    screenW = GetSystemMetrics(SM_CXSCREEN);
    screenH = GetSystemMetrics(SM_CYSCREEN);
    if (screenW <= 0) screenW = 1920;
    if (screenH <= 0) screenH = 1080;
#endif

    WindowBox b;
    b.left   = static_cast<int>(std::lround(px * screenW + ox));
    b.top    = static_cast<int>(std::lround(py * screenH + oy));
    b.width  = static_cast<int>(std::lround(w));
    b.height = static_cast<int>(std::lround(h));
    return b;
}

bool windowPathOf(const std::string& path, std::string& object) {
    const size_t dot = path.find('.');
    if (dot == std::string::npos) return false;
    static const std::string kMark = ".window.";
    const size_t mark = path.find(kMark, dot);
    // 只认紧跟在对象名后面的那个 window（obj.window.…）
    if (mark != dot) return false;
    object = path.substr(0, dot);
    return true;
}

} // namespace wm
