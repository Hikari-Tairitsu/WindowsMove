#include "buffer.h"

#include <algorithm>
#include <cstdio>
#include <random>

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

// 装载期挑选（docs/PLAYER.md §4.2）：洗一次、各用处按自己的序号取一项，取完就是死数据。
// 洗牌用标准库（引擎是内核按种子递下来的那一颗），这里不规定算法——
// 只保证"从这颗种子起"。同一个候选组洗一次，各用处共用这一次的次序。
bool resolvePicks(Program& prog, std::uint64_t seed, std::vector<Diag>& diags) {
    if (prog.picks.empty()) return true;

    std::mt19937_64 rng(seed);
    for (PickGroup& g : prog.picks) {
        std::shuffle(g.objects.begin(), g.objects.end(), rng);
    }

    auto choose = [&prog](int group, int index, std::string& out) {
        if (group < 0 || group >= static_cast<int>(prog.picks.size())) return false;
        const std::vector<std::string>& items = prog.picks[group].objects;
        if (index < 0 || index >= static_cast<int>(items.size())) return false;
        out = items[index];
        return true;
    };

    for (Track& tr : prog.tracks) {
        if (tr.pick < 0) continue;
        std::string object;
        if (!choose(tr.pick, tr.pickIndex, object)) {
            push(diags, Layer::bin, Level::error, 4008, tr.line, tr.col,
                 "a candidate group cannot be resolved: the index is out of range");
            return false;
        }
        const ObjectDef* def = nullptr;
        for (const ObjectDef& o : prog.objects) {
            if (o.name == object) { def = &o; break; }
        }
        if (!def) {
            push(diags, Layer::bin, Level::error, 4008, tr.line, tr.col,
                 "a candidate group names '" + object + "', which is not in the object table");
            return false;
        }
        std::string tail;
        for (size_t i = 0; i < tr.param.size(); ++i) {
            if (i) tail.push_back('.');
            tail += tr.param[i];
        }
        tr.object   = object;
        tr.objectId = def->id;
        tr.pathText = tail.empty() ? object : object + "." + tail;
    }

    for (Event& ev : prog.events) {
        if (ev.pick < 0) continue;
        std::string object;
        if (!choose(ev.pick, ev.pickIndex, object)) {
            push(diags, Layer::bin, Level::error, 4008, ev.line, ev.col,
                 "a candidate group cannot be resolved: the index is out of range");
            return false;
        }
        ev.path = ev.path.empty() ? object : object + "." + ev.path;
    }

    // 挑完就没有"待定"了：候选组留在文件里只是给下一次装载用的
    return true;
}

} // namespace wm
