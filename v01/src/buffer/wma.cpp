#include "wma.h"

#include <cmath>
#include <cstdio>
#include <cstring>
#include <map>

namespace wm {

namespace {

// ---------- 小工具：写字节 / 读字节 ----------

struct W {
    std::string bytes;

    void raw(const void* p, size_t n) { bytes.append(static_cast<const char*>(p), n); }
    void u8v(unsigned v) {
        unsigned char b = static_cast<unsigned char>(v & 0xFFu);
        raw(&b, 1);
    }
    void u32v(unsigned v) {
        unsigned char b[4] = {static_cast<unsigned char>(v & 0xFFu),
                              static_cast<unsigned char>((v >> 8) & 0xFFu),
                              static_cast<unsigned char>((v >> 16) & 0xFFu),
                              static_cast<unsigned char>((v >> 24) & 0xFFu)};
        raw(b, 4);
    }
    void u64v(unsigned long long v) {
        for (int i = 0; i < 8; ++i) u8v(static_cast<unsigned>((v >> (8 * i)) & 0xFFull));
    }
    void f64v(double d) {
        unsigned long long bits = 0;
        std::memcpy(&bits, &d, sizeof bits);
        u64v(bits);
    }
    void str(const std::string& s) {
        u32v(static_cast<unsigned>(s.size()));
        raw(s.data(), s.size());
    }
};

struct R {
    const unsigned char* p = nullptr;
    size_t               n = 0;
    size_t               at = 0;
    bool                 bad = false;

    bool need(size_t k) {
        if (bad || at + k > n) { bad = true; return false; }
        return true;
    }
    unsigned u8v() {
        if (!need(1)) return 0;
        return p[at++];
    }
    unsigned u32v() {
        if (!need(4)) return 0;
        unsigned v = static_cast<unsigned>(p[at]) | (static_cast<unsigned>(p[at + 1]) << 8) |
                     (static_cast<unsigned>(p[at + 2]) << 16) |
                     (static_cast<unsigned>(p[at + 3]) << 24);
        at += 4;
        return v;
    }
    unsigned long long u64v() {
        unsigned long long v = 0;
        for (int i = 0; i < 8; ++i) v |= static_cast<unsigned long long>(u8v()) << (8 * i);
        return v;
    }
    double f64v() {
        unsigned long long bits = u64v();
        double d = 0.0;
        std::memcpy(&d, &bits, sizeof d);
        return d;
    }
    std::string str() {
        const unsigned len = u32v();
        if (!need(len)) return std::string();
        std::string s(reinterpret_cast<const char*>(p + at), len);
        at += len;
        return s;
    }
};

constexpr char kMagic[4] = {'W', 'M', 'A', '1'};
constexpr unsigned kVersion = 1;

unsigned kindCode(ValKind k) {
    switch (k) {
    case ValKind::num:  return 0;
    case ValKind::boo:  return 1;
    case ValKind::text: return 2;
    }
    return 0;
}

ValKind kindOf(unsigned code) {
    if (code == 1) return ValKind::boo;
    if (code == 2) return ValKind::text;
    return ValKind::num;
}

} // namespace

Sampled bake(const Program& prog, double stepMs) {
    Sampled sm;
    sm.step     = stepMs > 0.0 ? stepMs : 10.0;
    sm.duration = programDuration(prog);

    for (const ObjectDef& o : prog.objects) {
        SampledObject so;
        so.name      = o.name;
        so.hasWindow = World::hasComponent(o, "window");
        sm.objects.push_back(std::move(so));
    }

    // 谱面自己写过 window.* 的就标 arranged（只认"谱面写的"，不认兜底默认）
    auto markArranged = [&sm](const std::string& path) {
        for (SampledObject& so : sm.objects) {
            if (path.compare(0, so.name.size() + 1, so.name + ".") != 0) continue;
            if (path.find(".window.") == std::string::npos) continue;
            so.arranged = true;
        }
    };
    for (const InitEntry& e : prog.inits) {
        if (e.fromChart) markArranged(e.path);
    }
    for (const Event& ev : prog.events) {
        if (ev.kind == EventKind::set) markArranged(ev.path);
        if (ev.kind == EventKind::spawn) {
            bool seen = false;
            for (const OwnWindow& ow : sm.ownWindows) {
                if (ow.object == ev.object) { seen = true; break; }
            }
            if (!seen) sm.ownWindows.push_back(OwnWindow{ev.object, ev.time});
        }
    }

    // 有哪些通道、各是什么类型（同一路径出现两种类型就退成文本，宁可不插值）
    std::map<std::string, ValKind> kinds;
    auto noteKind = [&kinds](const std::string& path, ValKind k) {
        auto it = kinds.find(path);
        if (it == kinds.end()) kinds.emplace(path, k);
        else if (it->second != k) it->second = ValKind::text;
    };
    for (const InitEntry& e : prog.inits) noteKind(e.path, e.value.kind);
    for (const Track& t : prog.tracks) noteKind(t.pathText, ValKind::num);
    for (const Event& ev : prog.events) {
        if (ev.kind == EventKind::set) noteKind(ev.path, ev.value.kind);
    }

    // 网格：t = i * step，最后一格收住 duration
    int cells = 1;
    if (sm.duration > 0.0) cells = static_cast<int>(std::ceil(sm.duration / sm.step));
    if (cells < 1) cells = 1;
    sm.step = sm.duration > 0.0 ? sm.duration / cells : sm.step;

    sm.channels.reserve(kinds.size());
    for (const auto& kv : kinds) {
        SampleChannel ch;
        ch.path = kv.first;
        ch.kind = kv.second;
        if (ch.kind == ValKind::num) {
            ch.grid.assign(static_cast<size_t>(cells) + 1, 0.0);
        } else {
            // 初值先摆上：谱面写过的取谱面，没写的就是零值
            Val init;
            for (const InitEntry& e : prog.inits) {
                if (e.path == ch.path) init = e.value;
            }
            if (ch.kind == ValKind::boo) init = boolVal(init.kind == ValKind::boo && init.boo);
            if (ch.kind == ValKind::text) init = textVal(init.kind == ValKind::text ? init.text : std::string());
            ch.marks.emplace_back(0.0, init);
        }
        sm.channels.push_back(std::move(ch));
    }

    // 数字通道：逐格采样（每次只采一帧，摊给所有数字通道）
    for (int i = 0; i <= cells; ++i) {
        const double t = sm.step * i;
        const Frame  f = sampleAt(prog, t);
        for (SampleChannel& ch : sm.channels) {
            if (ch.kind != ValKind::num) continue;
            ch.grid[static_cast<size_t>(i)] = numAt(f, ch.path, 0.0);
        }
    }

    // 阶梯通道：把改它的 set 事件按时间记下来，值没变就不记
    for (const Event& ev : prog.events) {
        if (ev.kind != EventKind::set) continue;
        for (SampleChannel& ch : sm.channels) {
            if (ch.kind == ValKind::num || ch.path != ev.path) continue;
            if (sameVal(ch.marks.back().second, ev.value)) continue;
            ch.marks.emplace_back(ev.time, ev.value);
        }
    }

    return sm;
}

Frame sampleAt(const Sampled& sm, double t) {
    Frame out;
    out.reserve(sm.channels.size());
    for (const SampleChannel& ch : sm.channels) {
        if (ch.kind == ValKind::num) {
            const size_t last = ch.grid.size() - 1;
            double x = sm.step > 0.0 ? t / sm.step : 0.0;
            if (x < 0.0) x = 0.0;
            size_t i = static_cast<size_t>(x);
            if (i >= last) {
                out.emplace_back(ch.path, numVal(ch.grid[last]));
                continue;
            }
            const double frac = x - static_cast<double>(i);
            const double v = ch.grid[i] + (ch.grid[i + 1] - ch.grid[i]) * frac;
            out.emplace_back(ch.path, numVal(v));
            continue;
        }
        const Val* cur = &ch.marks.front().second;
        for (const auto& pr : ch.marks) {
            if (pr.first > t) break;
            cur = &pr.second;
        }
        out.emplace_back(ch.path, *cur);
    }
    return out;
}

bool writeWma(const Sampled& sm, const std::string& path, std::string& err) {
    W w;
    w.raw(kMagic, 4);
    w.u32v(kVersion);
    w.f64v(sm.duration);
    w.f64v(sm.step);

    w.u32v(static_cast<unsigned>(sm.objects.size()));
    for (const SampledObject& o : sm.objects) {
        w.str(o.name);
        w.u8v(o.hasWindow ? 1u : 0u);
        w.u8v(o.arranged ? 1u : 0u);
    }

    w.u32v(static_cast<unsigned>(sm.ownWindows.size()));
    for (const OwnWindow& ow : sm.ownWindows) {
        w.str(ow.object);
        w.f64v(ow.start);
    }

    w.u32v(static_cast<unsigned>(sm.channels.size()));
    for (const SampleChannel& ch : sm.channels) {
        w.str(ch.path);
        w.u32v(kindCode(ch.kind));
        if (ch.kind == ValKind::num) {
            w.u32v(static_cast<unsigned>(ch.grid.size()));
            for (double v : ch.grid) w.f64v(v);
        } else {
            w.u32v(static_cast<unsigned>(ch.marks.size()));
            for (const auto& pr : ch.marks) {
                w.f64v(pr.first);
                w.f64v(pr.second.kind == ValKind::num ? pr.second.num
                                                      : (pr.second.boo ? 1.0 : 0.0));
                w.str(pr.second.kind == ValKind::text ? pr.second.text : std::string());
            }
        }
    }

    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0 || f == nullptr) {
        err = "cannot open file for writing";
        return false;
    }
    const size_t wrote = fwrite(w.bytes.data(), 1, w.bytes.size(), f);
    fclose(f);
    if (wrote != w.bytes.size()) {
        err = "short write";
        return false;
    }
    return true;
}

bool readWmaFromMemory(const void* data, size_t size, Sampled& sm, std::string& err) {
    R r;
    r.p = static_cast<const unsigned char*>(data);
    r.n = size;
    if (!r.need(4) || std::memcmp(r.p, kMagic, 4) != 0) {
        err = "not a WMA1 file";
        return false;
    }
    r.at = 4;
    const unsigned ver = r.u32v();
    if (ver != kVersion) {
        err = "unsupported wma version";
        return false;
    }
    sm = Sampled{};
    sm.duration = r.f64v();
    sm.step     = r.f64v();

    const unsigned nobj = r.u32v();
    for (unsigned i = 0; i < nobj; ++i) {
        SampledObject o;
        o.name      = r.str();
        o.hasWindow = r.u8v() != 0;
        o.arranged  = r.u8v() != 0;
        sm.objects.push_back(std::move(o));
    }

    const unsigned nown = r.u32v();
    for (unsigned i = 0; i < nown; ++i) {
        OwnWindow ow;
        ow.object = r.str();
        ow.start  = r.f64v();
        sm.ownWindows.push_back(std::move(ow));
    }

    const unsigned nch = r.u32v();
    for (unsigned i = 0; i < nch; ++i) {
        SampleChannel ch;
        ch.path = r.str();
        ch.kind = kindOf(r.u32v());
        const unsigned n = r.u32v();
        if (ch.kind == ValKind::num) {
            ch.grid.reserve(n);
            for (unsigned k = 0; k < n; ++k) ch.grid.push_back(r.f64v());
        } else {
            ch.marks.reserve(n);
            for (unsigned k = 0; k < n; ++k) {
                const double time = r.f64v();
                const double num  = r.f64v();
                const std::string text = r.str();
                Val v;
                if (ch.kind == ValKind::text) v = textVal(text);
                else v = boolVal(num != 0.0);
                ch.marks.emplace_back(time, v);
            }
        }
        sm.channels.push_back(std::move(ch));
    }

    if (r.bad) {
        err = "truncated or corrupt wma";
        return false;
    }
    return true;
}

bool readWma(const std::string& path, Sampled& sm, std::string& err) {
    FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || f == nullptr) {
        err = "cannot open file";
        return false;
    }
    std::string bytes;
    char buf[8192];
    size_t n = 0;
    while ((n = fread(buf, 1, sizeof buf, f)) > 0) bytes.append(buf, n);
    fclose(f);
    return readWmaFromMemory(bytes.data(), bytes.size(), sm, err);
}

} // namespace wm
