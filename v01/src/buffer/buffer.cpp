#include "buffer.h"

#include <algorithm>
#include <cstdio>

namespace wm {

namespace {

void setIn(Frame& frame, const std::string& path, const Val& value) {
    for (auto& kv : frame) {
        if (kv.first == path) {
            kv.second = value;
            return;
        }
    }
    frame.emplace_back(path, value);
}

} // namespace

Val numVal(double v) {
    Val x;
    x.kind = ValKind::num;
    x.num  = v;
    return x;
}

Val boolVal(bool v) {
    Val x;
    x.kind = ValKind::boo;
    x.boo  = v;
    return x;
}

Val textVal(std::string s) {
    Val x;
    x.kind = ValKind::text;
    x.text = std::move(s);
    return x;
}

bool sameVal(const Val& a, const Val& b) {
    if (a.kind != b.kind) return false;
    switch (a.kind) {
    case ValKind::num:  return a.num == b.num;
    case ValKind::boo:  return a.boo == b.boo;
    case ValKind::text: return a.text == b.text;
    }
    return false;
}

std::string valText(const Val& v) {
    switch (v.kind) {
    case ValKind::num: {
        char buf[64];
        std::snprintf(buf, sizeof buf, "%g", v.num);
        return buf;
    }
    case ValKind::boo:
        return v.boo ? "true" : "false";
    case ValKind::text:
        return "\"" + v.text + "\"";
    }
    return "?";
}

double trackValue(const Track& tr, double t) {
    const double span = tr.end - tr.start;
    double u = (span <= 0.0) ? 1.0 : (t - tr.start) / span;
    u = u < 0.0 ? 0.0 : (u > 1.0 ? 1.0 : u);

    if (tr.kind == TrackKind::fromTo) return tr.from + (tr.to - tr.from) * u;
    return evalExpr(tr.expr, t, u);
}

Frame sampleAt(const Program& prog, double t) {
    Frame out;
    out.reserve(prog.inits.size() + prog.tracks.size());
    for (const InitEntry& e : prog.inits) out.emplace_back(e.path, e.value);

    for (const Event& ev : prog.events) {
        if (ev.time > t) break;                 // 事件表按时刻排好，后面的都不用看
        if (ev.kind == EventKind::track) {
            if (ev.track < 0 || static_cast<size_t>(ev.track) >= prog.tracks.size()) continue;
            const Track& tr = prog.tracks[static_cast<size_t>(ev.track)];
            setIn(out, tr.pathText, numVal(trackValue(tr, t)));
        } else if (ev.kind == EventKind::set) {
            setIn(out, ev.path, ev.value);
        }
    }
    return out;
}

double numAt(const Frame& frame, const std::string& path, double def) {
    for (const auto& kv : frame) {
        if (kv.first != path) continue;
        return kv.second.kind == ValKind::num ? kv.second.num : def;
    }
    return def;
}

const Val* valAt(const Frame& frame, const std::string& path) {
    for (const auto& kv : frame) {
        if (kv.first == path) return &kv.second;
    }
    return nullptr;
}

double programDuration(const Program& prog) {
    double end = 0.0;
    for (const Track& t : prog.tracks) end = std::max(end, t.end);
    for (const Event& e : prog.events) end = std::max(end, e.time);
    return end;
}

} // namespace wm
