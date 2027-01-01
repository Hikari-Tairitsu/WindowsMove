#include "wmb.h"
#include "expr.h"

#include <cstdint>
#include <cstdio>
#include <cstring>
#include <string>

namespace wm {

namespace {

// 5 = 尾部加一张候选组表，轨道与事件各加一格"对象那一段留给装载期挑"
// 4 = 头部加一格：`#randseed` 的选取方式名（种子值仍然不进文件）
// 3 = 初值带类型（数 / 布尔 / 字符串）；事件表一张表装 track / set / spawn，
//     窗口动作表取消（绑定就是赋值）
constexpr std::uint32_t kVersion = 5;

std::uint32_t kindCode(ValKind k) {
    switch (k) {
    case ValKind::num:  return 0;
    case ValKind::boo:  return 1;
    case ValKind::text: return 2;
    }
    return 0;
}

ValKind kindOf(std::uint32_t code) {
    switch (code) {
    case 1:  return ValKind::boo;
    case 2:  return ValKind::text;
    default: return ValKind::num;
    }
}

struct Writer {
    std::FILE*           f = nullptr;
    std::vector<Diag>&   diags;
    bool                 ok = true;

    void u32(std::uint32_t v) {
        const unsigned char b[4] = { static_cast<unsigned char>(v & 0xFF),
                                     static_cast<unsigned char>((v >> 8) & 0xFF),
                                     static_cast<unsigned char>((v >> 16) & 0xFF),
                                     static_cast<unsigned char>((v >> 24) & 0xFF) };
        if (std::fwrite(b, 1, 4, f) != 4) ok = false;
    }
    void f64(double d) {
        // 按位写：不依赖平台字节序，也不用 memcpy 到整数之外的类型
        std::uint64_t v = 0;
        std::memcpy(&v, &d, sizeof v);
        const unsigned char b[8] = { static_cast<unsigned char>(v & 0xFF),
                                     static_cast<unsigned char>((v >> 8) & 0xFF),
                                     static_cast<unsigned char>((v >> 16) & 0xFF),
                                     static_cast<unsigned char>((v >> 24) & 0xFF),
                                     static_cast<unsigned char>((v >> 32) & 0xFF),
                                     static_cast<unsigned char>((v >> 40) & 0xFF),
                                     static_cast<unsigned char>((v >> 48) & 0xFF),
                                     static_cast<unsigned char>((v >> 56) & 0xFF) };
        if (std::fwrite(b, 1, 8, f) != 8) ok = false;
    }
    void str(const std::string& s) {
        u32(static_cast<std::uint32_t>(s.size()));
        if (!s.empty() && std::fwrite(s.data(), 1, s.size(), f) != s.size()) ok = false;
    }
};

struct Reader {
    std::FILE*          f = nullptr;
    std::vector<Diag>&  diags;
    bool                ok = true;

    bool u32(std::uint32_t& out) {
        unsigned char b[4];
        if (std::fread(b, 1, 4, f) != 4) { ok = false; return false; }
        out = static_cast<std::uint32_t>(b[0]) | (static_cast<std::uint32_t>(b[1]) << 8) |
              (static_cast<std::uint32_t>(b[2]) << 16) | (static_cast<std::uint32_t>(b[3]) << 24);
        return true;
    }
    bool f64(double& out) {
        unsigned char b[8];
        if (std::fread(b, 1, 8, f) != 8) { ok = false; return false; }
        std::uint64_t v = 0;
        for (int i = 7; i >= 0; --i) v = (v << 8) | b[i];
        std::memcpy(&out, &v, sizeof out);
        return true;
    }
    bool str(std::string& out) {
        std::uint32_t n = 0;
        if (!u32(n)) return false;
        if (n > (1u << 20)) { ok = false; return false; }
        out.assign(n, '\0');
        if (n && std::fread(&out[0], 1, n, f) != n) { ok = false; return false; }
        return true;
    }
};

} // namespace

bool writeWmb(const std::string& path, const Program& prog, std::vector<Diag>& diags) {
    std::FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "wb") != 0 || !f) {
        push(diags, Layer::bin, Level::error, 4001, 0, 0, "cannot open '" + path + "' for writing");
        return false;
    }
    Writer w{f, diags};
    std::fwrite("WMB1", 1, 4, f);
    w.u32(kVersion);
    // 头部最后一格：选取方式名。只存名字，不存种子值——值是开播那一刻才有的
    w.str(prog.seedSource);

    // 字符串表：把所有要写出去的名字先攒成一张表，后面只写下标
    std::vector<std::string> strings;
    auto intern = [&strings](const std::string& s) {
        for (size_t i = 0; i < strings.size(); ++i) {
            if (strings[i] == s) return static_cast<std::uint32_t>(i);
        }
        strings.push_back(s);
        return static_cast<std::uint32_t>(strings.size() - 1);
    };

    std::vector<std::uint32_t> objectName, initPath, initText, trackPath, trackExpr;
    std::vector<std::uint32_t> evPath, evText, evObject;
    std::vector<std::vector<std::uint32_t>> objectComps;
    std::vector<std::vector<std::uint32_t>> pickItems;
    for (const ObjectDef& o : prog.objects) {
        objectName.push_back(intern(o.name));
        std::vector<std::uint32_t> comps;
        for (const std::string& c : o.components) comps.push_back(intern(c));
        objectComps.push_back(std::move(comps));
    }
    for (const InitEntry& e : prog.inits) {
        initPath.push_back(intern(e.path));
        initText.push_back(intern(e.value.kind == ValKind::text ? e.value.text : std::string()));
    }
    for (const Track& t : prog.tracks) {
        trackPath.push_back(intern(t.pathText));
        trackExpr.push_back(intern(t.kind == TrackKind::expr ? t.expr.text : std::string()));
    }
    for (const Event& e : prog.events) {
        evPath.push_back(intern(e.path));
        evText.push_back(intern(e.value.kind == ValKind::text ? e.value.text : std::string()));
        evObject.push_back(intern(e.object));
    }
    for (const PickGroup& g : prog.picks) {
        std::vector<std::uint32_t> items;
        for (const std::string& obj : g.objects) items.push_back(intern(obj));
        pickItems.push_back(std::move(items));
    }

    w.u32(static_cast<std::uint32_t>(strings.size()));
    for (const std::string& s : strings) w.str(s);

    w.u32(static_cast<std::uint32_t>(prog.objects.size()));
    for (size_t i = 0; i < prog.objects.size(); ++i) {
        w.u32(objectName[i]);
        w.u32(static_cast<std::uint32_t>(prog.objects[i].id));
        // 组件名单整张存下来：直接照着读，不要"猜哪个组件在"（basicInfo 是必须的，不进表）
        w.u32(static_cast<std::uint32_t>(objectComps[i].size()));
        for (std::uint32_t c : objectComps[i]) w.u32(c);
    }

    w.u32(static_cast<std::uint32_t>(prog.inits.size()));
    for (size_t i = 0; i < prog.inits.size(); ++i) {
        const Val& v = prog.inits[i].value;
        w.u32(initPath[i]);
        w.u32(kindCode(v.kind));
        w.f64(v.kind == ValKind::boo ? (v.boo ? 1.0 : 0.0) : v.num);
        w.u32(initText[i]);
        // 这个值是谱面写的还是兜底默认：只影响 --dump 上那行注解，但既然要知道就存下来
        w.u32(prog.inits[i].fromChart ? 1u : 0u);
    }

    w.u32(static_cast<std::uint32_t>(prog.tracks.size()));
    for (size_t i = 0; i < prog.tracks.size(); ++i) {
        const Track& t = prog.tracks[i];
        w.u32(trackPath[i]);
        w.f64(t.start);
        w.f64(t.end);
        w.u32(static_cast<std::uint32_t>(t.kind));
        w.f64(t.from);
        w.f64(t.to);
        w.u32(trackExpr[i]);
        w.f64(t.kind == TrackKind::expr ? t.expr.offset : 0.0);
        w.u32(static_cast<std::uint32_t>(t.objectId));
        w.u32(static_cast<std::uint32_t>(t.pick + 1));   // -1 也原样回来：+1 存
        w.u32(static_cast<std::uint32_t>(t.pickIndex));
    }

    w.u32(static_cast<std::uint32_t>(prog.events.size()));
    for (size_t i = 0; i < prog.events.size(); ++i) {
        const Event& e = prog.events[i];
        w.f64(e.time);
        w.u32(static_cast<std::uint32_t>(e.kind));
        w.u32(static_cast<std::uint32_t>(e.track + 1));   // -1 也要原样回来：+1 存
        w.u32(evPath[i]);
        w.u32(kindCode(e.value.kind));
        w.f64(e.value.kind == ValKind::boo ? (e.value.boo ? 1.0 : 0.0) : e.value.num);
        w.u32(evText[i]);
        w.u32(evObject[i]);
        w.u32(static_cast<std::uint32_t>(e.pick + 1));
        w.u32(static_cast<std::uint32_t>(e.pickIndex));
    }

    // 候选组表：只在 `compare = random` 的代词上有东西；空表也要写，表个数是格式的一部分
    w.u32(static_cast<std::uint32_t>(prog.picks.size()));
    for (size_t i = 0; i < prog.picks.size(); ++i) {
        w.u32(static_cast<std::uint32_t>(pickItems[i].size()));
        for (std::uint32_t idx : pickItems[i]) w.u32(idx);
    }

    std::fclose(f);
    if (!w.ok) {
        push(diags, Layer::bin, Level::error, 4002, 0, 0, "short write on '" + path + "'");
        return false;
    }
    return true;
}

bool readWmb(const std::string& path, const SymTable& sym, Program& prog, std::vector<Diag>& diags) {
    std::FILE* f = nullptr;
    if (fopen_s(&f, path.c_str(), "rb") != 0 || !f) {
        push(diags, Layer::bin, Level::error, 4003, 0, 0, "cannot open '" + path + "' for reading");
        return false;
    }
    char magic[4] = {0, 0, 0, 0};
    if (std::fread(magic, 1, 4, f) != 4 || std::memcmp(magic, "WMB1", 4) != 0) {
        std::fclose(f);
        push(diags, Layer::bin, Level::error, 4004, 0, 0, "'" + path + "' is not a WMB1 file");
        return false;
    }
    Reader r{f, diags};
    std::uint32_t version = 0;
    r.u32(version);
    if (version != kVersion) {
        std::fclose(f);
        push(diags, Layer::bin, Level::error, 4005, 0, 0,
             "wmb version " + std::to_string(version) + " is not supported (want " +
                 std::to_string(kVersion) + ")");
        return false;
    }

    // 头部最后一格：选取方式名（种子值不在文件里）
    std::string seedSource;
    if (!r.str(seedSource)) {
        std::fclose(f);
        push(diags, Layer::bin, Level::error, 4006, 0, 0, "truncated header");
        return false;
    }

    std::uint32_t count = 0;
    std::vector<std::string> strings;
    if (!r.u32(count)) { std::fclose(f); push(diags, Layer::bin, Level::error, 4006, 0, 0, "truncated string table"); return false; }
    for (std::uint32_t i = 0; i < count && r.ok; ++i) {
        std::string s;
        r.str(s);
        strings.push_back(std::move(s));
    }

    prog = Program{};
    prog.seedSource = std::move(seedSource);
    auto sref = [&strings](std::uint32_t idx) {
        return idx < strings.size() ? strings[idx] : std::string();
    };

    if (r.u32(count)) {
        for (std::uint32_t i = 0; i < count && r.ok; ++i) {
            std::uint32_t name = 0, id = 0, compCount = 0;
            r.u32(name); r.u32(id); r.u32(compCount);
            ObjectDef o;
            o.name = sref(name);
            o.id   = static_cast<int>(id);
            for (std::uint32_t c = 0; c < compCount && r.ok; ++c) {
                std::uint32_t comp = 0;
                r.u32(comp);
                o.components.push_back(sref(comp));
            }
            prog.objects.push_back(std::move(o));
        }
    }

    if (r.u32(count)) {
        for (std::uint32_t i = 0; i < count && r.ok; ++i) {
            std::uint32_t pathIdx = 0, vkind = 0, textIdx = 0, fromChart = 0;
            double num = 0.0;
            r.u32(pathIdx);
            r.u32(vkind);
            r.f64(num);
            r.u32(textIdx);
            r.u32(fromChart);
            InitEntry e;
            e.path = sref(pathIdx);
            e.value.kind = kindOf(vkind);
            switch (e.value.kind) {
            case ValKind::num:  e.value.num = num; break;
            case ValKind::boo:  e.value.boo = (num != 0.0); break;
            case ValKind::text: e.value.text = sref(textIdx); break;
            }
            e.fromChart = (fromChart != 0);
            prog.inits.push_back(std::move(e));
        }
    }

    if (r.u32(count)) {
        for (std::uint32_t i = 0; i < count && r.ok; ++i) {
            std::uint32_t pathIdx = 0, kind = 0, exprIdx = 0, objectId = 0, pick = 0, pickIndex = 0;
            double start = 0.0, end = 0.0, from = 0.0, to = 0.0, offset = 0.0;
            r.u32(pathIdx);
            r.f64(start);
            r.f64(end);
            r.u32(kind);
            r.f64(from);
            r.f64(to);
            r.u32(exprIdx);
            r.f64(offset);
            r.u32(objectId);
            r.u32(pick);
            r.u32(pickIndex);
            Track t;
            t.pathText = sref(pathIdx);
            t.start    = start;
            t.end      = end;
            t.kind     = (kind == 1) ? TrackKind::expr : TrackKind::fromTo;
            t.from     = from;
            t.to       = to;
            t.objectId = static_cast<int>(objectId);
            t.pick     = static_cast<int>(pick) - 1;
            t.pickIndex = static_cast<int>(pickIndex);
            // 路径拆回 对象 + 参数段，播放器要用（待挑的轨道 pathText 只有后半段，拆不出来）
            size_t dot = t.pathText.find('.');
            if (dot != std::string::npos) {
                t.object = t.pathText.substr(0, dot);
                std::string rest = t.pathText.substr(dot + 1);
                size_t pos = 0;
                for (;;) {
                    const size_t next = rest.find('.', pos);
                    t.param.push_back(rest.substr(pos, next == std::string::npos ? std::string::npos
                                                                                : next - pos));
                    if (next == std::string::npos) break;
                    pos = next + 1;
                }
            }
            if (t.kind == TrackKind::expr) {
                Value v;
                v.kind = VKind::expr;
                v.text = sref(exprIdx);
                v.num  = offset;
                t.expr = parseExpr(v, sym, diags);
            }
            prog.tracks.push_back(std::move(t));
        }
    }

    if (r.u32(count)) {
        for (std::uint32_t i = 0; i < count && r.ok; ++i) {
            double time = 0.0, num = 0.0;
            std::uint32_t kind = 0, track = 0, pathIdx = 0, vkind = 0, textIdx = 0, objectIdx = 0;
            std::uint32_t pick = 0, pickIndex = 0;
            r.f64(time);
            r.u32(kind);
            r.u32(track);
            r.u32(pathIdx);
            r.u32(vkind);
            r.f64(num);
            r.u32(textIdx);
            r.u32(objectIdx);
            r.u32(pick);
            r.u32(pickIndex);
            Event e;
            e.time   = time;
            e.kind   = (kind == 1) ? EventKind::set : (kind == 2 ? EventKind::spawn : EventKind::track);
            e.track  = static_cast<int>(track) - 1;
            e.path   = sref(pathIdx);
            e.pick   = static_cast<int>(pick) - 1;
            e.pickIndex = static_cast<int>(pickIndex);
            e.value.kind = kindOf(vkind);
            switch (e.value.kind) {
            case ValKind::num:  e.value.num = num; break;
            case ValKind::boo:  e.value.boo = (num != 0.0); break;
            case ValKind::text: e.value.text = sref(textIdx); break;
            }
            e.object = sref(objectIdx);
            prog.events.push_back(std::move(e));
        }
    }

    // 候选组表
    if (r.u32(count)) {
        for (std::uint32_t i = 0; i < count && r.ok; ++i) {
            std::uint32_t n = 0;
            r.u32(n);
            PickGroup g;
            for (std::uint32_t k = 0; k < n && r.ok; ++k) {
                std::uint32_t idx = 0;
                r.u32(idx);
                g.objects.push_back(sref(idx));
            }
            prog.picks.push_back(std::move(g));
        }
    }

    std::fclose(f);
    if (!r.ok) {
        push(diags, Layer::bin, Level::error, 4006, 0, 0, "'" + path + "' ends in the middle");
        return false;
    }
    return true;
}

} // namespace wm
