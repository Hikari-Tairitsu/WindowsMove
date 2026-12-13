#include "compiled.h"

#include "diagnostics.h"
#include "framesource.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace wmove {
namespace {

// A .wmb fault has no chart line to point at: the file is the subject. The header
// therefore names the file itself, and the renderer drops line, caret and source.
std::wstring BaseName(const std::wstring& path) {
    const std::size_t slash = path.find_last_of(L"\\/");
    return slash == std::wstring::npos ? path : path.substr(slash + 1);
}

std::wstring BinFail(const wchar_t* code, const std::wstring& path, std::wstring message,
                     std::wstring hint) {
    return diag::Raise(code, 0, 0, std::wstring(), std::move(message), std::move(hint),
                       BaseName(path));
}

// An event that names a table row that is not there would be discovered only when
// playback reached it, which is the worst possible moment. The two kinds that
// point into tables the file carries are checked at load; the rest (stage, clock)
// belong to the player, not the file.
bool TargetInTable(const CompiledChart& c, const CompiledEvent& ev) {
    if (ev.targetKind == kTargetWindow) {
        return c.SlotOf(static_cast<int>(ev.targetIndex)) >= 0;
    }
    if (ev.targetKind == kTargetObject) {
        for (const CompiledObject& o : c.objectTable) {
            if (static_cast<uint32_t>(o.index) == ev.targetIndex) {
                return true;
            }
        }
        return false;
    }
    return true;
}

// A plugin action the file uses has to have an entry in its own handler table;
// the table is what turns the number into a callable at load time. A number with
// no entry is a file fault, not a plugin fault -- the file is what failed to
// record who answers it.
bool Bound(const std::vector<CompiledHandler>& handlers, uint16_t action) {
    for (const CompiledHandler& h : handlers) {
        if (h.action == action) {
            return true;
        }
    }
    return false;
}

// The same question for a method number: the file has to say which plugin's
// method a row is carried out by, or playback would reach a number with nobody
// behind it.
bool MethodBound(const std::vector<CompiledMethod>& methods, uint8_t code) {
    for (const CompiledMethod& m : methods) {
        if (m.code == code) {
            return true;
        }
    }
    return false;
}

// v15 kept "what" and "how" in one number. A v15 file is read through this, so
// the rest of the program only ever sees the split form. 0x0001..0x0004 were
// the four ways of carrying out a set; the rest were actions that only ever
// landed at once.
void SplitLegacyOpcode(uint16_t code, uint16_t& action, uint8_t& opcode) {
    opcode = static_cast<uint8_t>(kOpkOnce);
    switch (code) {
    case 0x0001: action = static_cast<uint16_t>(kActSet); break;
    case 0x0002: action = static_cast<uint16_t>(kActSet);
                 opcode = static_cast<uint8_t>(kOpkTween); break;
    case 0x0003: action = static_cast<uint16_t>(kActSet);
                 opcode = static_cast<uint8_t>(kOpkSample); break;
    case 0x0004: action = static_cast<uint16_t>(kActSet);
                 opcode = static_cast<uint8_t>(kOpkEval); break;
    case 0x0005: action = static_cast<uint16_t>(kActSpawn); break;
    case 0x0006: action = static_cast<uint16_t>(kActRemove); break;
    case 0x0007: action = static_cast<uint16_t>(kActShow); break;
    case 0x0008: action = static_cast<uint16_t>(kActHide); break;
    case 0x0009: action = static_cast<uint16_t>(kActStage); break;
    case 0x000A: action = static_cast<uint16_t>(kActClock); break;
    case 0x000B: action = static_cast<uint16_t>(kActCall); break;
    case 0x000C: action = static_cast<uint16_t>(kActNop); break;
    default:
        // 0x0100 and up: a plugin's number already was the action.
        action = (code >= static_cast<uint16_t>(kActPluginBase))
                     ? code
                     : static_cast<uint16_t>(kActNone);
        break;
    }
}

// ---------------------------------------------------------------------------
// v12: baking an animated generator into a track
//
// A parametric shape is a function of its parameters. When a parameter moves,
// the compiler runs that function at every step and stores the results, because
// the whole point of table mode is that playback never calls a plugin. Playback
// then interpolates between neighbouring keys -- but only while the command
// sequence is unchanged: going from five spikes to six is a step, not a slide.
// ---------------------------------------------------------------------------

uint64_t OutlineTopology(const std::vector<platform::PathOp>& ops) {
    uint64_t h = 1469598103934665603ull;   // FNV-1a
    const auto mix = [&h](uint64_t v) {
        h ^= v;
        h *= 1099511628211ull;
    };
    mix(static_cast<uint64_t>(ops.size()));
    for (const platform::PathOp& op : ops) {
        mix(static_cast<uint64_t>(op.cmd) + 1ull);
    }
    return h;
}

bool SameOutline(const std::vector<platform::PathOp>& a,
                 const std::vector<platform::PathOp>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        if (a[i].cmd != b[i].cmd) {
            return false;
        }
        for (int k = 0; k < 3; ++k) {
            if (std::fabs(a[i].p[k].x - b[i].p[k].x) > 1e-12 ||
                std::fabs(a[i].p[k].y - b[i].p[k].y) > 1e-12) {
                return false;
            }
        }
    }
    return true;
}

// What the animateParameter tracks say about this shape: which object drives it,
// whether an `object.shape` span morphs the whole outline, and between which two
// states. A generator may only be animated through the one object that borrows
// it (the parser rejects a shared shape, so at most one candidate exists).
struct ShapeTrackInfo {
    int owner = -1;
    bool morph = false;
    int stateA = -1;
    int stateB = -1;
    shapemorph::Method method = shapemorph::Method::Auto;
};

ShapeTrackInfo ShapeTrackOwner(const Chart& chart, const ChartShape& shape) {
    ShapeTrackInfo info;
    for (const Clock& c : chart.clocks) {
        for (const ObjectParamSegment& p : c.objParams) {
            if (p.prop != ObjectParamProp::ShapeGen && p.prop != ObjectParamProp::ShapeGroup) {
                continue;
            }
            const ChartObject* obj = chart.FindObject(p.object);
            if (obj == nullptr || obj->shapeIndex != shape.index) {
                continue;
            }
            info.owner = p.object;
            if (p.prop == ObjectParamProp::ShapeGroup) {
                info.morph = true;
                info.stateA = p.stateA;
                info.stateB = p.stateB;
                info.method = p.method;
            }
        }
    }
    return info;
}

// The outline an object would draw at t, plus whether a track is live there and
// the hash of its command sequence. Absent parameters mean "drawn as written",
// which is also a state: an animation starts and ends.
bool OutlineAtTime(const Chart& chart, const ChartShape& shape, int objectIndex, double t,
                   std::vector<platform::PathOp>& out, bool& live, uint64_t& topology) {
    const ObjectGeometry g = SampleObject(chart, t, objectIndex);
    live = !g.genParams.empty() || g.morphOn;
    std::wstring why;
    // Always ask the shape, not just when a parameter is moving: an `object.shape`
    // span sits somewhere between its two outlines at rest, and `shape.path`
    // (the identity side) would be the wrong answer for it.
    if (!ObjectOutlineAt(chart, g, shape, out, why)) {
        return false;
    }
    topology = OutlineTopology(out);
    return true;
}

void SimplifyTrack(std::vector<ShapeKey>& track, double tol);
double KeyDeviation(const ShapeKey& a, const ShapeKey& b, const ShapeKey& mid);
void RefineTrack(const Chart& chart, const ChartShape& shape, int objectIndex,
                 std::vector<ShapeKey>& track);

// Runs the generator once per step and keeps the frames that actually differ, so
// a constant stretch costs one key and a morph costs one key per step. Whenever
// the state changes kind -- a whole-number parameter ticking over, or a track
// starting / ending -- the exact instant is found by bisection and keyed as a
// cut, because program mode jumps there and the table must jump with it.
void BakeShapeTrack(const Chart& chart, const ChartShape& shape, int objectIndex,
                    double stepMs, double durationMs, std::vector<ShapeKey>& track) {
    const double step = (stepMs > 0.05) ? stepMs : 4.0;
    const size_t rows = static_cast<size_t>(std::floor(durationMs / step)) + 1;
    size_t stride = 1;
    const size_t budget = 4096;   // a longer score samples coarser, still fine
    if (rows > budget) {
        stride = (rows + budget - 1) / budget;
    }

    const auto push = [&track](double t, const std::vector<platform::PathOp>& built,
                               uint64_t topology, bool hardCut) {
        if (!track.empty() && SameOutline(track.back().ops, built)) {
            return;
        }
        ShapeKey key;
        key.timeMs = t;
        key.topology = topology;
        key.hardCut = hardCut;
        key.ops = built;
        track.push_back(std::move(key));
    };

    std::vector<platform::PathOp> ops;
    std::vector<platform::PathOp> mid;
    std::vector<platform::PathOp> early;
    bool live = false;
    bool midLive = false;
    bool earlyLive = false;
    bool prevLive = false;
    uint64_t topology = 0;
    uint64_t midTopology = 0;
    uint64_t earlyTopology = 0;
    uint64_t prevTopology = 0;
    double prevT = 0.0;
    bool havePrev = false;
    for (size_t i = 0; i <= rows; i += stride) {
        const double t = std::min(static_cast<double>(i) * step, durationMs);
        if (!OutlineAtTime(chart, shape, objectIndex, t, ops, live, topology)) {
            continue;
        }
        const bool kindChanged = live != prevLive || topology != prevTopology;
        if (havePrev && kindChanged) {
            // Bisect for the first instant that is already in the new state.
            double lo = prevT;
            double hi = t;
            for (int k = 0; k < 40 && (hi - lo) > 1e-6; ++k) {
                const double m = 0.5 * (lo + hi);
                if (!OutlineAtTime(chart, shape, objectIndex, m, mid, midLive, midTopology)) {
                    break;
                }
                if (midLive == prevLive && midTopology == prevTopology) {
                    lo = m;
                } else {
                    hi = m;
                }
            }
            if (OutlineAtTime(chart, shape, objectIndex, hi, mid, midLive, midTopology)) {
                // The table cannot interpolate across a cut, it holds the last
                // key instead. Pin one key just before the jump so that the hold
                // is a fraction of a millisecond, not a whole sampling step --
                // otherwise the outline freezes visibly before every topology
                // change (a hole closing, a loop merging).
                const double before = (hi - 0.5 > prevT) ? hi - 0.5 : prevT;
                if (before < hi &&
                    OutlineAtTime(chart, shape, objectIndex, before, early, earlyLive,
                                  earlyTopology)) {
                    push(before, early, earlyTopology, false);
                }
                push(hi, mid, midTopology, true);
            }
        }
        push(t, ops, topology, false);
        prevT = t;
        prevLive = live;
        prevTopology = topology;
        havePrev = true;
    }
    if (havePrev && track.back().timeMs < durationMs) {
        if (OutlineAtTime(chart, shape, objectIndex, durationMs, ops, live, topology)) {
            push(durationMs, ops, topology, false);
        }
    }
    // A linear blend needs two keys; a swept parameter keeps only the keys its
    // own curvature needs. Either way the player still sees the same curve.
    RefineTrack(chart, shape, objectIndex, track);
    SimplifyTrack(track, 3e-4);
}

// Inserts the frames a coarse step missed. The field method draws its contour on
// a grid, so its output is only piecewise smooth in the blend: a corner can pop
// from one cell diagonal to the other between two steps, and the frame in
// between then sits well off the line the player would draw. Checking every
// midpoint and splitting where it is off costs a few extra keys, and keeps the
// table honest about what program mode would show.
void RefineTrack(const Chart& chart, const ChartShape& shape, int objectIndex,
                 std::vector<ShapeKey>& track) {
    constexpr double kTol = 5e-4;
    constexpr int kDepth = 4;
    std::vector<platform::PathOp> midOps;
    bool midLive = false;
    uint64_t midTopology = 0;
    for (int depth = 0; depth < kDepth; ++depth) {
        bool inserted = false;
        std::vector<ShapeKey> out;
        out.reserve(track.size() * 2);
        out.push_back(track.front());
        for (size_t i = 0; i + 1 < track.size(); ++i) {
            const ShapeKey& a = track[i];
            const ShapeKey& b = track[i + 1];
            if (!b.hardCut && a.ops.size() == b.ops.size() && a.topology == b.topology) {
                const double m = 0.5 * (a.timeMs + b.timeMs);
                if (m > a.timeMs && m < b.timeMs &&
                    OutlineAtTime(chart, shape, objectIndex, m, midOps, midLive, midTopology) &&
                    midTopology == a.topology && midOps.size() == a.ops.size()) {
                    ShapeKey key;
                    key.timeMs = m;
                    key.topology = midTopology;
                    key.hardCut = false;
                    key.ops = midOps;
                    if (KeyDeviation(a, b, key) > kTol) {
                        out.push_back(std::move(key));
                        inserted = true;
                    }
                }
            }
            out.push_back(b);
        }
        track = std::move(out);
        if (!inserted) {
            break;
        }
    }
}

// How far one key sits from the line between two others, in box space. The
// player interpolates between neighbours, so a key that lies on that line adds
// nothing but bytes -- and a `morph` is linear in its blend, so most of its keys
// do lie exactly on it.
double KeyDeviation(const ShapeKey& a, const ShapeKey& b, const ShapeKey& mid) {
    if (a.ops.size() != b.ops.size() || a.ops.size() != mid.ops.size()) {
        return 1e9;
    }
    const double span = b.timeMs - a.timeMs;
    if (span <= 0.0) {
        return 1e9;
    }
    const double f = (mid.timeMs - a.timeMs) / span;
    double worst = 0.0;
    for (size_t i = 0; i < a.ops.size(); ++i) {
        if (a.ops[i].cmd != b.ops[i].cmd || a.ops[i].cmd != mid.ops[i].cmd) {
            return 1e9;
        }
        for (int k = 0; k < 3; ++k) {
            const double x = a.ops[i].p[k].x + (b.ops[i].p[k].x - a.ops[i].p[k].x) * f;
            const double y = a.ops[i].p[k].y + (b.ops[i].p[k].y - a.ops[i].p[k].y) * f;
            const double dx = mid.ops[i].p[k].x - x;
            const double dy = mid.ops[i].p[k].y - y;
            worst = std::max(worst, std::sqrt(dx * dx + dy * dy));
        }
    }
    return worst;
}

// Drops the keys a straight line already covers. A cut and the key right before
// it are kept: together they are the "hold, then jump" pair.
void SimplifyTrack(std::vector<ShapeKey>& track, double tol) {
    if (track.size() < 3) {
        return;
    }
    std::vector<char> keep(track.size(), 0);
    keep.front() = 1;
    keep.back() = 1;

    const auto simplify = [&track, &keep, tol](size_t first, size_t last) {
        if (last <= first + 1) {
            return;
        }
        std::vector<std::pair<size_t, size_t>> stack;
        stack.push_back({first, last});
        while (!stack.empty()) {
            const std::pair<size_t, size_t> span = stack.back();
            stack.pop_back();
            if (span.second <= span.first + 1) {
                continue;
            }
            double worst = 0.0;
            size_t at = 0;
            for (size_t m = span.first + 1; m < span.second; ++m) {
                const double dev = KeyDeviation(track[span.first], track[span.second], track[m]);
                if (dev > worst) {
                    worst = dev;
                    at = m;
                }
            }
            if (at == 0 || worst <= tol) {
                continue;
            }
            keep[at] = 1;
            stack.push_back({span.first, at});
            stack.push_back({at, span.second});
        }
    };

    // Never smooth across a cut: the hold before it is part of the picture.
    size_t begin = 0;
    for (size_t i = 1; i < track.size(); ++i) {
        if (track[i].hardCut) {
            keep[i] = 1;
            keep[i - 1] = 1;
            simplify(begin, i - 1);
            begin = i;
        }
    }
    simplify(begin, track.size() - 1);

    std::vector<ShapeKey> kept;
    kept.reserve(track.size());
    for (size_t i = 0; i < track.size(); ++i) {
        if (keep[i] != 0) {
            kept.push_back(std::move(track[i]));
        }
    }
    track = std::move(kept);
}

constexpr uint32_t kMagic = 0x31424D57;   // "WMB1"
constexpr uint32_t kVersion = 18;

int Round(double v) {
    return static_cast<int>(std::lround(v));
}

void PutU32(std::vector<uint8_t>& out, uint32_t v) {
    out.push_back(static_cast<uint8_t>(v & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 8) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 16) & 0xFF));
    out.push_back(static_cast<uint8_t>((v >> 24) & 0xFF));
}

void PutI32(std::vector<uint8_t>& out, int32_t v) {
    PutU32(out, static_cast<uint32_t>(v));
}

void PutU8(std::vector<uint8_t>& out, uint8_t v) {
    out.push_back(v);
}

void PutF64(std::vector<uint8_t>& out, double v) {
    uint8_t raw[8];
    std::memcpy(raw, &v, 8);
    out.insert(out.end(), raw, raw + 8);
}

void PutU64(std::vector<uint8_t>& out, uint64_t v) {
    for (int i = 0; i < 8; ++i) {
        out.push_back(static_cast<uint8_t>((v >> (i * 8)) & 0xFF));
    }
}

void PutWString(std::vector<uint8_t>& out, const std::wstring& s) {
    PutU32(out, static_cast<uint32_t>(s.size()));
    for (wchar_t c : s) {
        PutU32(out, static_cast<uint32_t>(static_cast<uint16_t>(c)));
    }
}

bool Reader(const std::vector<uint8_t>& in, size_t& pos, uint32_t& v) {
    if (pos + 4 > in.size()) {
        return false;
    }
    v = static_cast<uint32_t>(in[pos]) | (static_cast<uint32_t>(in[pos + 1]) << 8) |
        (static_cast<uint32_t>(in[pos + 2]) << 16) | (static_cast<uint32_t>(in[pos + 3]) << 24);
    pos += 4;
    return true;
}

bool ReaderI32(const std::vector<uint8_t>& in, size_t& pos, int32_t& v) {
    uint32_t raw = 0;
    if (!Reader(in, pos, raw)) {
        return false;
    }
    v = static_cast<int32_t>(raw);
    return true;
}

bool ReaderU8(const std::vector<uint8_t>& in, size_t& pos, uint8_t& v) {
    if (pos + 1 > in.size()) {
        return false;
    }
    v = in[pos];
    ++pos;
    return true;
}

bool ReaderU64(const std::vector<uint8_t>& in, size_t& pos, uint64_t& v) {
    if (pos + 8 > in.size()) {
        return false;
    }
    v = 0;
    for (int i = 0; i < 8; ++i) {
        v |= static_cast<uint64_t>(in[pos + static_cast<size_t>(i)]) << (i * 8);
    }
    pos += 8;
    return true;
}

bool ReaderF64(const std::vector<uint8_t>& in, size_t& pos, double& v) {
    if (pos + 8 > in.size()) {
        return false;
    }
    std::memcpy(&v, &in[pos], 8);
    pos += 8;
    return true;
}

bool ReaderWString(const std::vector<uint8_t>& in, size_t& pos, std::wstring& s) {
    uint32_t n = 0;
    if (!Reader(in, pos, n) || n > 4096) {
        return false;
    }
    s.clear();
    for (uint32_t i = 0; i < n; ++i) {
        uint32_t c = 0;
        if (!Reader(in, pos, c)) {
            return false;
        }
        s.push_back(static_cast<wchar_t>(c));
    }
    return true;
}

} // namespace

int CompiledChart::SlotOf(int windowIndex) const {
    for (size_t i = 0; i < windows.size(); ++i) {
        if (windows[i].index == windowIndex) {
            return static_cast<int>(i);
        }
    }
    return -1;
}

const CompiledWindow* CompiledChart::WindowAt(int windowIndex) const {
    const int slot = SlotOf(windowIndex);
    return slot < 0 ? nullptr : &windows[static_cast<size_t>(slot)];
}

const CompiledShape* CompiledChart::FindShape(int index) const {
    for (const CompiledShape& shape : shapes) {
        if (shape.index == index) {
            return &shape;
        }
    }
    return nullptr;
}

// ---------------------------------------------------------------------------
// v15: the event table the compiler can honestly fill today
//
// A baked file describes every frame twice over if it writes a tween event next
// to the rows that tween produced: same numbers, second copy -- and an event that
// merely restates the table is exactly what the event table is not for. So the
// compiler writes the one thing the sample table cannot say: where a track
// *begins and ends*. Each animated span becomes one `sample` event per window it
// drives, carrying the row range to read. The player does not need it yet (it
// still samples by time), but the skeleton is what a dispatcher later walks, and
// it is real information: the rows alone do not tell you which of them belong to
// which stroke of the chart.
//
// Tween events wait for live mode. There, the rows may be absent and the numbers
// in the event are the only copy -- which is the point at which they stop being
// redundant.
// ---------------------------------------------------------------------------

// Payload encoding (see docs/WMB-EVENTS.md section 7): a run of TLV records.
// Since v17 a kernel event says what it writes in fixed fields (`property`,
// `rowFrom`, `rowTo`), so this pool carries plugin arguments only -- bytes the
// kernel neither writes nor reads, which is why no writer lives here yet.

uint32_t RowOf(double ms, double step, uint32_t lastRow) {
    double index = (ms < 0.0 ? 0.0 : ms) / step;
    index = std::floor(index + 0.5);
    if (index < 0.0) {
        index = 0.0;
    }
    if (index > static_cast<double>(lastRow)) {
        index = static_cast<double>(lastRow);
    }
    return static_cast<uint32_t>(index);
}

void BuildEventTable(const Chart& chart, CompiledChart& out) {
    struct Draft {
        double   timeMs = 0.0;
        double   endMs = 0.0;        // v18: where the event stops; 0 = same as time
        size_t   order = 0;          // emission order, the last tie-break
        size_t   line = 0;           // the line that wrote it
        int      operation = 0;      // =[operation:N], 0 = none
        size_t   blockKey = 0;       // where the whole operation sits
        int      rank = 0;           // derived kind order, off inside an operation
        uint16_t action = 0;
        uint8_t  opcode = 0;
        uint8_t  flags = 0;
        uint8_t  targetKind = 0;
        uint32_t targetIndex = 0;
        uint32_t property = 0;
        uint32_t rowFrom = 0;
        uint32_t rowTo = 0;
        std::vector<uint8_t> args;
    };

    const double step = out.stepMs > 0.05 ? out.stepMs : 4.0;
    const size_t fullRows = static_cast<size_t>(std::floor(out.durationMs / step)) + 1;
    const uint32_t lastRow = static_cast<uint32_t>(fullRows);   // the exact end row

    std::vector<Draft> drafts;
    const auto addSpan = [&](double begin, double end, int window, int prop,
                             size_t line, int operation) {
        // A window that the file does not carry cannot be driven by a row range
        // of it; the span was compiled for a chart that has no such window.
        if (out.SlotOf(window) < 0 || end <= begin) {
            return;
        }
        Draft d;
        d.timeMs = begin;
        d.order = drafts.size();
        d.line = line;
        d.operation = operation;
        d.action = static_cast<uint16_t>(kActSet);
        d.opcode = static_cast<uint8_t>(kOpkSample);
        d.flags = static_cast<uint8_t>(kEventPure);
        d.targetKind = static_cast<uint8_t>(kTargetWindow);
        d.targetIndex = static_cast<uint32_t>(window);
        // What this event is about, said in the record: which half of the window
        // and which rows. A reader that has the event needs no other source.
        d.property = static_cast<uint32_t>(prop);
        d.rowFrom = RowOf(begin, step, lastRow);
        d.rowTo = RowOf(end, step, lastRow);
        drafts.push_back(std::move(d));
    };

    for (const Clock& c : chart.clocks) {
        for (const MoveSegment& m : c.moves) {
            if (m.windows.empty()) {
                addSpan(m.masterStartMs, m.masterEndMs, 0, kSamplePropPosition, m.line, m.operation);
            } else {
                for (int w : m.windows) {
                    addSpan(m.masterStartMs, m.masterEndMs, w, kSamplePropPosition, m.line, m.operation);
                }
            }
        }
        for (const SizeSegment& s : c.sizes) {
            if (s.windows.empty()) {
                addSpan(s.masterStartMs, s.masterEndMs, 0, kSamplePropSize, s.line, s.operation);
            } else {
                for (int w : s.windows) {
                    addSpan(s.masterStartMs, s.masterEndMs, w, kSamplePropSize, s.line, s.operation);
                }
            }
        }
    }

    // Statements a plugin had to answer itself. The compile pass already decided
    // everything a row needs -- when, which verb, which way it runs, and the
    // payload the declared signature produced -- so this is only bookkeeping: map
    // (plugin, verb) to the number handed out for this file, and intern any text
    // the arguments carried. A text argument could not be interned while parsing
    // because the pool belongs to the file being built, so its record still holds
    // a slot index; that is what gets replaced here.
    {
        const auto actionOf = [&out](const std::wstring& plugin, const std::wstring& verb) {
            for (const CompiledHandler& row : out.handlers) {
                if (row.plugin == plugin && row.verb == verb) {
                    return row.action;
                }
            }
            return static_cast<std::uint16_t>(0);
        };
        for (const HandlerEvent& h : chart.handlerEvents) {
            const std::uint16_t action = actionOf(h.plugin, h.verb);
            if (action == 0) {
                // Cannot happen: the table was built from these very statements.
                // Skipping silently would be the one thing this design exists to
                // avoid, so the row is kept with a zero action and the loader will
                // reject the file loudly instead.
                continue;
            }
            Draft d;
            d.timeMs = h.timeMs;
            d.endMs = h.endMs;
            d.order = drafts.size();
            d.line = h.line;
            d.operation = h.operation;
            d.action = action;
            d.opcode = h.opcode;
            // A statement that named a method in `<compile=…>` gets the number the
            // method table just gave that (plugin, method). The number is the
            // file's, so the chart reads the same however the plugins were loaded.
            if (!h.methodName.empty()) {
                for (const CompiledMethod& m : out.methods) {
                    if (m.plugin == h.methodPlugin && m.name == h.methodName) {
                        d.opcode = m.code;
                        break;
                    }
                }
            }
            d.flags = h.flags;
            d.targetKind = h.targetKind;
            d.targetIndex = h.targetIndex;
            d.args = h.payload;
            std::size_t at = 0;
            while (at + 4 <= d.args.size()) {
                const uint8_t tag = d.args[at];
                const std::size_t size = static_cast<std::size_t>(d.args[at + 2]) |
                                         (static_cast<std::size_t>(d.args[at + 3]) << 8);
                if (at + 4 + size > d.args.size()) {
                    break;
                }
                if (tag == 4 && size == 4) {
                    uint32_t slot = 0;
                    std::memcpy(&slot, d.args.data() + at + 4, 4);
                    if (slot < h.texts.size()) {
                        const uint32_t offset = static_cast<uint32_t>(out.stringPool.size());
                        out.stringPool.push_back(h.texts[slot]);
                        std::memcpy(d.args.data() + at + 4, &offset, 4);
                    }
                }
                at += 4 + size;
            }
            drafts.push_back(std::move(d));
        }
    }

    // The order is derived, not declared -- =[operation:N] is the only handle the
    // author gets, and it exists for the case derivation cannot guess: several
    // statements at the same instant that must not be reordered. Everything else
    // falls out of four keys, in this order:
    //
    //   1. the instant;
    //   2. the position of the operation block (its first statement's line), so a
    //      block sits where it was written rather than being pulled to the front;
    //   3. what the event does -- create, set, reveal, hide, destroy --
    //      because "this window exists" has to precede "and now move it".
    //      Note that this key looks at the action, never at the opcode: how an
    //      event is carried out says nothing about what it depends on.
    //   4. the line, then emission order, which is how dependants end up behind
    //      what they depend on.
    //
    // Inside an operation the kind rank is switched off: "these lines are one
    // step, in this order" is the whole point of the parameter, so reordering
    // them by kind would defeat it. A cycle is therefore impossible -- the sort
    // is a total order on four scalars -- which is why BIN2011 is gone.
    const auto kindRank = [](uint16_t action) -> int {
        switch (action) {
        case kActSpawn:  return 0;
        case kActSet:    return 1;
        case kActShow:   return 2;
        case kActHide:   return 4;
        case kActRemove: return 5;
        default:         return 3;   // stage, clock, call, nop, and any plugin verb
        }
    };
    for (Draft& d : drafts) {
        d.blockKey = d.line;
        if (d.operation != 0) {
            d.rank = 0;
            for (const Draft& other : drafts) {
                if (other.operation == d.operation && other.line < d.blockKey) {
                    d.blockKey = other.line;
                }
            }
        } else {
            d.rank = kindRank(d.action);
        }
    }

    std::stable_sort(drafts.begin(), drafts.end(), [](const Draft& a, const Draft& b) {
        if (a.timeMs != b.timeMs) {
            return a.timeMs < b.timeMs;
        }
        if (a.blockKey != b.blockKey) {
            return a.blockKey < b.blockKey;
        }
        if (a.rank != b.rank) {
            return a.rank < b.rank;
        }
        if (a.line != b.line) {
            return a.line < b.line;
        }
        return a.order < b.order;
    });

    uint32_t nextId = 1;
    for (const Draft& d : drafts) {
        CompiledEvent ev;
        ev.id = nextId++;
        ev.action = d.action;
        ev.opcode = d.opcode;
        ev.flags = d.flags;
        ev.targetKind = d.targetKind;
        ev.timeMs = d.timeMs;
        ev.endMs = (d.endMs > d.timeMs) ? d.endMs : d.timeMs;
        ev.targetIndex = d.targetIndex;
        ev.property = d.property;
        ev.rowFrom = d.rowFrom;
        ev.rowTo = d.rowTo;
        ev.payload = static_cast<uint32_t>(out.payloadPool.size());
        ev.payloadLen = static_cast<uint32_t>(d.args.size());
        out.payloadPool.insert(out.payloadPool.end(), d.args.begin(), d.args.end());
        out.events.push_back(ev);
    }
}

CompiledChart CompileChart(const Chart& chart, double stepMs) {
    CompiledChart out;
    out.durationMs = chart.durationMs;
    out.stepMs = (stepMs > 0.05) ? stepMs : 4.0;
    out.subpixelSamples = true;
    out.loop = chart.loop;
    out.units = static_cast<int>(chart.units);
    out.coords = static_cast<int>(chart.coords);
    out.moves = static_cast<int>(chart.MoveCount());
    out.sizes = static_cast<int>(chart.SizeCount());
    out.clocks = static_cast<int>(chart.clocks.size());
    out.params = static_cast<int>(chart.ParamAnimCount());
    out.objects = static_cast<int>(chart.ObjectCount());
    out.targetTitle = chart.targetTitle;

    // The manifest travels into the file, not into a side table: a .wmb states
    // what it was built with, and the player decides what to load from that.
    for (const PluginRequirement& p : chart.plugins) {
        CompiledPlugin cp;
        cp.name = p.name;
        cp.version = p.version;
        out.plugins.push_back(std::move(cp));
    }
    // Chunks belong to the plugin that emitted them; a chunk whose plugin is not
    // in the manifest is dropped here rather than becoming an unreadable blob.
    for (const PluginChunk& chunk : chart.pluginChunks) {
        for (CompiledPlugin& cp : out.plugins) {
            if (cp.name == chunk.plugin) {
                cp.chunks.push_back(chunk);
                break;
            }
        }
    }

    // The handler table comes first, because an event row points into it by
    // number: the numbers have to exist before the rows that name them are built.
    // One row per (plugin, verb), in first-use order, so the same chart compiles
    // to the same bytes twice.
    {
        std::vector<HandlerUse> uses;
        uses.reserve(chart.handlerEvents.size());
        for (const HandlerEvent& h : chart.handlerEvents) {
            uses.push_back(HandlerUse{ h.plugin, h.verb, h.versionCode });
        }
        std::wstring why;
        AssignHandlers(uses, out.handlers, why);
    }

    // v18: the method table, before the rows that point into it, for the same
    // reason as above -- and with the same guarantee. A statement that names a
    // method in `<compile=…>` reaches the table here; everything else keeps the
    // kernel's own opcode.
    {
        std::vector<MethodUse> uses;
        uses.reserve(chart.handlerEvents.size());
        for (const HandlerEvent& h : chart.handlerEvents) {
            if (!h.methodName.empty()) {
                uses.push_back(MethodUse{ h.methodPlugin, h.methodName, h.methodVersion });
            }
        }
        std::wstring why;
        AssignMethods(uses, out.methods, why);
    }

    for (const ChartColor& c : chart.colors) {
        CompiledColor cc;
        cc.index = c.index;
        cc.r = c.r;
        cc.g = c.g;
        cc.b = c.b;
        cc.a = c.a;
        cc.kind = static_cast<int>(c.kind);
        cc.direction = c.direction;
        cc.controlX = c.controlX;
        cc.controlY = c.controlY;
        cc.stops = c.stops;
        out.colors.push_back(cc);
    }
    for (const ChartShape& s : chart.shapes) {
        CompiledShape cs;
        cs.index = s.index;
        cs.kind = static_cast<int>(s.kind);
        cs.radius = s.radius;
        cs.radiusPercent = s.radiusPercent;
        cs.path = s.path;
        out.shapes.push_back(cs);
    }
    // v12: a generator whose parameters move is baked here, so table mode plays an
    // animated parametric shape the same way program mode evaluates it -- without
    // the plugin ever being called during playback.
    for (size_t i = 0; i < chart.shapes.size() && i < out.shapes.size(); ++i) {
        const ChartShape& s = chart.shapes[i];
        const ShapeTrackInfo info = ShapeTrackOwner(chart, s);
        if (info.owner < 0) {
            continue;
        }
        if (s.generator.empty() && !info.morph) {
            continue;   // nothing to bake: no generator, no morph
        }
        // The field method solves a distance field twice per sample, so it is the
        // expensive one; sampling it coarser is safe because the refine pass
        // puts the frames back wherever the coarse grid missed the curve.
        double step = out.stepMs;
        if (info.morph && info.stateA >= 0 && info.stateB >= 0 &&
            static_cast<size_t>(info.stateA) < chart.shapeStates.size() &&
            static_cast<size_t>(info.stateB) < chart.shapeStates.size()) {
            const ChartShape& a = chart.shapeStates[static_cast<size_t>(info.stateA)];
            const ChartShape& b = chart.shapeStates[static_cast<size_t>(info.stateB)];
            if (shapemorph::Resolve(a.path, b.path, info.method) == shapemorph::Method::Field) {
                step = std::max(step, 16.0);
            }
        }
        BakeShapeTrack(chart, s, info.owner, step, out.durationMs, out.shapes[i].track);
    }

    const std::vector<int> needed = chart.NeededWindows();
    for (int idx : needed) {
        CompiledWindow w;
        w.index = idx;
        if (const ChartWindow* decl = chart.WindowAt(idx)) {
            w.layer = decl->layer;
            if (decl->width > 0.0 && decl->height > 0.0) {
                w.hasRect = true;
                w.rect.left = Round(decl->x);
                w.rect.top = Round(decl->y);
                w.rect.right = w.rect.left + Round(decl->width);
                w.rect.bottom = w.rect.top + Round(decl->height);
            }
        }
        if (const WindowBinding* b = chart.FindBinding(idx)) {
            w.bindingTitle = b->title;
            w.bindingExact = b->exact;
            w.bindingSelf = b->self;
        }
        out.windows.push_back(w);
    }

    // One row per step, plus the exact end so the last frame is not rounded off.
    const double step = out.stepMs;
    const size_t rows = static_cast<size_t>(std::floor(out.durationMs / step)) + 1;
    for (const CompiledWindow& w : out.windows) {
        std::vector<CompiledSample> row;
        row.reserve(rows + 1);
        for (size_t k = 0; k < rows; ++k) {
            const ChartSample s = SampleChart(chart, static_cast<double>(k) * step, w.index);
            CompiledSample cs;
            if (s.hasPosition) {
                cs.flags |= kSamplePosition;
                cs.x = s.hasExactCenter ? s.exactCenterX : static_cast<double>(Round(s.center.x));
                cs.y = s.hasExactCenter ? s.exactCenterY : static_cast<double>(Round(s.center.y));
            }
            if (s.hasSize) {
                cs.flags |= kSampleSize;
                cs.w = s.hasExactSize ? s.exactSizeW : static_cast<double>(Round(s.size.cx));
                cs.h = s.hasExactSize ? s.exactSizeH : static_cast<double>(Round(s.size.cy));
            }
            if (s.hasX) {
                cs.flags |= kSampleX;
                cs.x = s.x;
            }
            if (s.hasY) {
                cs.flags |= kSampleY;
                cs.y = s.y;
            }
            row.push_back(cs);
        }
        // Final exact sample at durationMs.
        const ChartSample end = SampleChart(chart, out.durationMs, w.index);
        CompiledSample last;
        if (end.hasPosition) {
            last.flags |= kSamplePosition;
            last.x = end.hasExactCenter ? end.exactCenterX : static_cast<double>(Round(end.center.x));
            last.y = end.hasExactCenter ? end.exactCenterY : static_cast<double>(Round(end.center.y));
        }
        if (end.hasSize) {
            last.flags |= kSampleSize;
            last.w = end.hasExactSize ? end.exactSizeW : static_cast<double>(Round(end.size.cx));
            last.h = end.hasExactSize ? end.exactSizeH : static_cast<double>(Round(end.size.cy));
        }
        if (end.hasX) {
            last.flags |= kSampleX;
            last.x = end.x;
        }
        if (end.hasY) {
            last.flags |= kSampleY;
            last.y = end.y;
        }
        row.push_back(last);
        out.samples.push_back(std::move(row));
    }

    // Objects live on the chart, not inside a window: bake their visibility
    // spans (showObject) and, when animateParameter touches them, one geometry
    // row per step so playback stays a lookup.
    std::vector<const ChartObject*> orderedObjects;
    orderedObjects.reserve(chart.objects.size());
    for (const ChartObject& o : chart.objects) {
        orderedObjects.push_back(&o);
    }
    std::stable_sort(orderedObjects.begin(), orderedObjects.end(),
                     [](const ChartObject* a, const ChartObject* b) {
                         return a->index < b->index;
                     });
    out.objects = static_cast<int>(orderedObjects.size());
    for (const ChartObject* o : orderedObjects) {
        CompiledObject co;
        co.index = o->index;
        co.window = o->window;
        co.xPercent = o->freeSpace ? false : o->xPercent;
        co.yPercent = o->freeSpace ? false : o->yPercent;
        co.wPercent = o->freeSpace ? false : o->wPercent;
        co.hPercent = o->freeSpace ? false : o->hPercent;
        co.space = o->freeSpace ? 1 : 0;
        // position.anchor is where position.(x,y) lands: the stored box origin is
        // the top-left after that shift, matching the live sampler.
        co.x = o->x - o->anchorX * o->width;
        co.y = o->y - o->anchorY * o->height;
        co.width = o->width;
        co.height = o->height;
        co.text = o->text;
        co.color = o->colorIndex;
        co.textColor = o->textColorIndex;
        co.shapeKind = static_cast<int>(o->shapeKind);
        co.shapeRadius = o->shapeRadius;
        co.shapeRadiusPercent = o->shapeRadiusPercent;
        co.shapeRadiusSet = o->hasShapeRadius;
        // An arbitrary outline lives in the shape table; the object keeps only
        // its number, so a shared createShape is stored once.
        if (o->shapeKind == ObjectShapeKind::Path && o->shapeIndex >= 0) {
            co.shapeSlot = o->shapeIndex;
        }
        co.transparent = o->transparent;
        co.degree = o->degree;
        co.scale = o->scale;
        co.shapeWidth = o->shapeWidth;
        co.shapeHeight = o->shapeHeight;
        co.shapeWidthPercent = o->shapeWidthPercent;
        co.shapeHeightPercent = o->shapeHeightPercent;
        co.hasShapeWidth = o->hasShapeWidth;
        co.hasShapeHeight = o->hasShapeHeight;
        co.layer = o->layer;
        co.anchorX = o->anchorX;
        co.anchorY = o->anchorY;
        co.centerX = o->centerX;
        co.centerY = o->centerY;
        co.fillKind = static_cast<int>(o->fillKind);
        co.imagePath = o->imagePath;
        co.borderKind = static_cast<int>(o->borderKind);
        co.borderLine = static_cast<int>(o->borderLine);
        co.borderColor = o->borderColorIndex;
        co.borderThick = o->borderThick;
        co.borderThickPercent = o->borderThickPercent;
        co.fontFamily = o->fontFamily;
        co.fontSize = o->fontSize;
        co.fontSizePercent = o->fontSizePercent;
        co.hasFontSize = o->hasFontSize;
        co.fontWeight = o->fontWeight;
        co.italic = o->italic;
        co.textAlign = static_cast<int>(o->textAlign);
        co.textDirection = static_cast<int>(o->textDirection);
        co.marginTop = o->marginTop;
        co.marginRight = o->marginRight;
        co.marginBottom = o->marginBottom;
        co.marginLeft = o->marginLeft;
        co.marginPercent = o->marginPercent;
        if (o->freeSpace) {
            co.xPercent = false;
            co.yPercent = false;
            co.wPercent = false;
            co.hPercent = false;
            co.shapeWidthPercent = false;
            co.shapeHeightPercent = false;
        }

        bool animated = false;
        for (const Clock& c : chart.clocks) {
            for (const ObjectShowSegment& s : c.shows) {
                if (s.object != o->index) {
                    continue;
                }
                CompiledShow cs;
                cs.startMs = s.masterStartMs;
                cs.endMs = s.masterEndMs;
                cs.windows = s.windows;
                co.shows.push_back(std::move(cs));
                ++out.shows;
            }
            for (const ObjectParamSegment& p : c.objParams) {
                if (p.object == o->index) {
                    animated = true;
                    if (p.prop == ObjectParamProp::ShapeWidth) {
                        co.hasShapeWidth = true;
                    } else if (p.prop == ObjectParamProp::ShapeHeight) {
                        co.hasShapeHeight = true;
                    } else if (p.prop == ObjectParamProp::ShapeRadius) {
                        co.shapeRadiusSet = true;
                    }
                }
            }
        }

        // A pair drives an object's x/y just as an animateParameter row does, and it
        // lives on the chart rather than in a clock, so ask the pairs too -- a
        // "static" declaration that a pair moves still needs one row per step.
        for (const TransformSegment& tr : chart.transforms) {
            for (const BlendTrack& track : tr.tracks) {
                if (track.kind == BlendKind::ObjectParam && track.index == o->index) {
                    animated = true;
                }
            }
        }

        // An object in an explicit coordinate system can be pinned to a moving
        // window or object, so even a "static" declaration needs one row per
        // step. Rows are screen pixels; playback then never needs the score.
        if (o->freeSpace || std::fabs(o->scale - 1.0) > 1e-9 ||
            o->hasShapeWidth || o->hasShapeHeight) {
            animated = true;
        }
        if (animated) {
            auto FillStyle = [&](CompiledObjectSample& s, const ObjectGeometry& g) {
                s.hasStyle = true;
                s.degree = g.degree;
                s.transparent = g.transparent;
                double unitX = 1.0;
                double unitY = 1.0;
                if (o->freeSpace) {
                    unitX = (std::fabs(g.width) > 1e-9) ? g.boxWidth / g.width : 1.0;
                    unitY = (std::fabs(g.height) > 1e-9) ? g.boxHeight / g.height : 1.0;
                }
                s.shapeWidth = g.shapeWidthPercent ? g.shapeWidth * unitX : g.shapeWidth;
                s.shapeHeight = g.shapeHeightPercent ? g.shapeHeight * unitY : g.shapeHeight;
                s.shapeRadius = g.shapeRadius;
            };
            co.samples.reserve(rows + 1);
            for (size_t k = 0; k < rows; ++k) {
                const ObjectGeometry g = SampleObject(chart, static_cast<double>(k) * step,
                                                      o->index);
                CompiledObjectSample s;
                if (o->freeSpace) {
                    s.x = g.boxX;
                    s.y = g.boxY;
                    s.w = g.boxWidth;
                    s.h = g.boxHeight;
                } else {
                    s.x = g.x;
                    s.y = g.y;
                    s.w = g.width;
                    s.h = g.height;
                }
                FillStyle(s, g);
                co.samples.push_back(s);
            }
            const ObjectGeometry end = SampleObject(chart, out.durationMs, o->index);
            CompiledObjectSample last;
            if (o->freeSpace) {
                last.x = end.boxX;
                last.y = end.boxY;
                last.w = end.boxWidth;
                last.h = end.boxHeight;
            } else {
                last.x = end.x;
                last.y = end.y;
                last.w = end.width;
                last.h = end.height;
            }
            FillStyle(last, end);
            co.samples.push_back(last);
        }
        if (o->freeSpace && !co.samples.empty()) {
            co.x = co.samples.front().x;
            co.y = co.samples.front().y;
            co.width = co.samples.front().w;
            co.height = co.samples.front().h;
        }
        out.objectTable.push_back(std::move(co));
    }
    // Last, because it needs the tables above: a `sample` event names a row range
    // of the very track this compile just baked.
    BuildEventTable(chart, out);
    return out;
}

bool AssignHandlers(const std::vector<HandlerUse>& uses,
                    std::vector<CompiledHandler>& table, std::wstring& error) {
    table.clear();
    const auto same = [](const std::wstring& a, const std::wstring& b) {
        if (a.size() != b.size()) {
            return false;
        }
        for (std::size_t i = 0; i < a.size(); ++i) {
            const wchar_t x = (a[i] >= L'A' && a[i] <= L'Z') ? a[i] + 32 : a[i];
            const wchar_t y = (b[i] >= L'A' && b[i] <= L'Z') ? b[i] + 32 : b[i];
            if (x != y) {
                return false;
            }
        }
        return true;
    };
    for (const HandlerUse& use : uses) {
        bool known = false;
        for (const CompiledHandler& row : table) {
            if (same(row.plugin, use.plugin) && same(row.verb, use.verb)) {
                known = true;
                break;
            }
        }
        if (known) {
            continue;
        }
        const std::size_t room = 0xFFFF - static_cast<std::size_t>(kActPluginBase) + 1;
        if (table.size() >= room) {
            error = L"错误 WM6012: 这份谱面用到的插件事件超过 " + std::to_wstring(room) +
                    L" 种，编译给的号段放不下";
            table.clear();
            return false;
        }
        CompiledHandler row;
        row.action = static_cast<std::uint16_t>(kActPluginBase + table.size());
        row.plugin = use.plugin;
        row.verb = use.verb;
        row.version = use.version;
        table.push_back(std::move(row));
    }
    return true;
}

bool AssignMethods(const std::vector<MethodUse>& uses,
                   std::vector<CompiledMethod>& table, std::wstring& error) {
    table.clear();
    const auto same = [](const std::wstring& a, const std::wstring& b) {
        if (a.size() != b.size()) {
            return false;
        }
        for (std::size_t i = 0; i < a.size(); ++i) {
            const wchar_t x = (a[i] >= L'A' && a[i] <= L'Z') ? a[i] + 32 : a[i];
            const wchar_t y = (b[i] >= L'A' && b[i] <= L'Z') ? b[i] + 32 : b[i];
            if (x != y) {
                return false;
            }
        }
        return true;
    };
    for (const MethodUse& use : uses) {
        bool known = false;
        for (const CompiledMethod& row : table) {
            if (same(row.plugin, use.plugin) && same(row.name, use.name)) {
                known = true;
                break;
            }
        }
        if (known) {
            continue;
        }
        const std::size_t room = static_cast<std::size_t>(kOpkPluginLast) -
                                 static_cast<std::size_t>(kOpkPluginBase) + 1;
        if (table.size() >= room) {
            error = L"错误 WM6013: 这份谱面用到的编译方法超过 " + std::to_wstring(room) +
                    L" 种，方法号段放不下";
            table.clear();
            return false;
        }
        CompiledMethod row;
        row.code = static_cast<std::uint8_t>(kOpkPluginBase + table.size());
        row.plugin = use.plugin;
        row.name = use.name;
        row.version = use.version;
        table.push_back(std::move(row));
    }
    return true;
}

bool SaveCompiled(const CompiledChart& chart, const std::wstring& path, std::wstring& error) {
    std::vector<uint8_t> out;
    out.reserve(64 + chart.windows.size() * 64);
    PutU32(out, kMagic);
    PutU32(out, kVersion);
    PutF64(out, chart.durationMs);
    PutF64(out, chart.stepMs);
    PutI32(out, chart.loop ? 1 : 0);
    PutI32(out, chart.units);
    PutI32(out, chart.coords);
    PutI32(out, chart.moves);
    PutI32(out, chart.sizes);
    PutI32(out, chart.clocks);
    PutI32(out, chart.params);
    PutI32(out, chart.objects);
    PutI32(out, chart.shows);
    // v15: playback mode and the random seed's origin. Both sit in the header so
    // a reader knows, before parsing a single table, whether the tables it is
    // about to read are the authority at all.
    PutU8(out, static_cast<uint8_t>(chart.mode));
    PutU32(out, static_cast<uint32_t>(chart.events.size()));
    PutU8(out, static_cast<uint8_t>(chart.seedMode));
    PutU64(out, chart.seedValue);
    PutWString(out, chart.targetTitle);
    PutU32(out, static_cast<uint32_t>(chart.windows.size()));
    for (size_t i = 0; i < chart.windows.size(); ++i) {
        const CompiledWindow& w = chart.windows[i];
        PutI32(out, w.index);
        PutF64(out, w.layer);
        PutI32(out, w.hasRect ? 1 : 0);
        PutI32(out, w.rect.left);
        PutI32(out, w.rect.top);
        PutI32(out, w.rect.right - w.rect.left);
        PutI32(out, w.rect.bottom - w.rect.top);
        PutI32(out, w.bindingExact ? 1 : 0);
        PutI32(out, w.bindingSelf ? 1 : 0);
        PutWString(out, w.bindingTitle);
        const std::vector<CompiledSample>& row = chart.samples[i];
        PutU32(out, static_cast<uint32_t>(row.size()));
        for (const CompiledSample& s : row) {
            PutI32(out, s.flags);
            PutF64(out, s.x);
            PutF64(out, s.y);
            PutF64(out, s.w);
            PutF64(out, s.h);
        }
    }

    // Reusable colour / shape tables (v8). Objects below only store their index
    // or resolved kind, so gradients can later grow the colour row in place.
    PutU32(out, static_cast<uint32_t>(chart.colors.size()));
    for (const CompiledColor& c : chart.colors) {
        PutI32(out, c.index);
        PutI32(out, c.r);
        PutI32(out, c.g);
        PutI32(out, c.b);
        PutI32(out, c.a);
        PutI32(out, c.kind);
        PutF64(out, c.direction);
        PutF64(out, c.controlX);
        PutF64(out, c.controlY);
        PutU32(out, static_cast<uint32_t>(c.stops.size()));
        for (const ColorStop& s : c.stops) {
            PutF64(out, s.ratio);
            PutI32(out, s.r);
            PutI32(out, s.g);
            PutI32(out, s.b);
            PutI32(out, s.a);
        }
    }
    PutU32(out, static_cast<uint32_t>(chart.shapes.size()));
    for (const CompiledShape& s : chart.shapes) {
        PutI32(out, s.index);
        PutI32(out, s.kind);
        PutF64(out, s.radius);
        PutI32(out, s.radiusPercent ? 1 : 0);
        // v11: outline, one record per command, three fixed points each.
        PutU32(out, static_cast<uint32_t>(s.path.size()));
        for (const platform::PathOp& op : s.path) {
            PutI32(out, static_cast<int>(op.cmd));
            for (const platform::PathPoint& p : op.p) {
                PutF64(out, p.x);
                PutF64(out, p.y);
            }
        }
        // v12: the baked frames of an animated generator, time-stamped.
        PutU32(out, static_cast<uint32_t>(s.track.size()));
        for (const ShapeKey& key : s.track) {
            PutF64(out, key.timeMs);
            PutU64(out, key.topology);
            PutI32(out, key.hardCut ? 1 : 0);
            PutU32(out, static_cast<uint32_t>(key.ops.size()));
            for (const platform::PathOp& op : key.ops) {
                PutI32(out, static_cast<int>(op.cmd));
                for (const platform::PathPoint& p : op.p) {
                    PutF64(out, p.x);
                    PutF64(out, p.y);
                }
            }
        }
    }

    // Global object table: base geometry, show spans and animation rows.
    PutU32(out, static_cast<uint32_t>(chart.objectTable.size()));
    for (const CompiledObject& o : chart.objectTable) {
        PutI32(out, o.index);
        PutI32(out, o.window);
        PutI32(out, (o.xPercent ? 1 : 0) | (o.yPercent ? 2 : 0) |
                        (o.wPercent ? 4 : 0) | (o.hPercent ? 8 : 0));
        PutI32(out, o.space);
        PutI32(out, o.color);
        PutI32(out, o.textColor);
        PutI32(out, o.shapeKind);
        PutF64(out, o.shapeRadius);
        PutI32(out, o.shapeRadiusPercent ? 1 : 0);
        PutF64(out, o.transparent);
        PutF64(out, o.degree);
        PutF64(out, o.scale);
        PutF64(out, o.shapeWidth);
        PutF64(out, o.shapeHeight);
        PutI32(out, (o.hasShapeWidth ? 1 : 0) | (o.hasShapeHeight ? 2 : 0) |
                        (o.shapeWidthPercent ? 4 : 0) |
                        (o.shapeHeightPercent ? 8 : 0) |
                        (o.shapeRadiusSet ? 16 : 0));
        PutF64(out, o.x);
        PutF64(out, o.y);
        PutF64(out, o.width);
        PutF64(out, o.height);
        PutWString(out, o.text);
        PutU32(out, static_cast<uint32_t>(o.shows.size()));
        for (const CompiledShow& s : o.shows) {
            PutF64(out, s.startMs);
            PutF64(out, s.endMs);
            PutU32(out, static_cast<uint32_t>(s.windows.size()));
            for (const int w : s.windows) {
                PutI32(out, w);
            }
        }
        PutU32(out, static_cast<uint32_t>(o.samples.size()));
        for (const CompiledObjectSample& s : o.samples) {
            PutF64(out, s.x);
            PutF64(out, s.y);
            PutF64(out, s.w);
            PutF64(out, s.h);
            PutI32(out, s.hasStyle ? 1 : 0);
            PutF64(out, s.degree);
            PutF64(out, s.transparent);
            PutF64(out, s.shapeWidth);
            PutF64(out, s.shapeHeight);
            PutF64(out, s.shapeRadius);
        }
        // v10 grouped style block.
        PutF64(out, o.layer);
        PutF64(out, o.anchorX);
        PutF64(out, o.anchorY);
        PutF64(out, o.centerX);
        PutF64(out, o.centerY);
        PutI32(out, o.fillKind);
        PutWString(out, o.imagePath);
        PutI32(out, o.borderKind);
        PutI32(out, o.borderLine);
        PutI32(out, o.borderColor);
        PutF64(out, o.borderThick);
        PutI32(out, o.borderThickPercent ? 1 : 0);
        PutWString(out, o.fontFamily);
        PutF64(out, o.fontSize);
        PutI32(out, (o.hasFontSize ? 1 : 0) | (o.fontSizePercent ? 2 : 0) |
                        (o.fontWeight != 0 ? 4 : 0) | (o.italic ? 8 : 0));
        PutI32(out, o.textAlign);
        PutI32(out, o.textDirection);
        PutF64(out, o.marginTop);
        PutF64(out, o.marginRight);
        PutF64(out, o.marginBottom);
        PutF64(out, o.marginLeft);
        PutI32(out, o.marginPercent ? 1 : 0);
        // v11: which shape of the table supplied an arbitrary outline (-1 none).
        PutI32(out, o.shapeSlot);
    }

    // v13: the plugin manifest, so a file states what has to be loaded with it.
    // Version text stays verbatim, the same way the parser keeps it: deciding
    // what "1.2+" means is the loader's business, not the writer's.
    PutU32(out, static_cast<uint32_t>(chart.plugins.size()));
    for (const CompiledPlugin& p : chart.plugins) {
        PutWString(out, p.name);
        PutWString(out, p.version);
        PutI32(out, p.abi);
        PutWString(out, p.fingerprint);
        // v14: the plugin's own bytes, length-prefixed and otherwise untouched.
        PutU32(out, static_cast<uint32_t>(p.chunks.size()));
        for (const PluginChunk& chunk : p.chunks) {
            PutWString(out, chunk.name);
            PutU32(out, static_cast<uint32_t>(chunk.bytes.size()));
            out.insert(out.end(), chunk.bytes.begin(), chunk.bytes.end());
        }
    }

    // v15: the instruction layer, in four sections. The event records are fixed
    // width so a reader can walk them without parsing payloads; the pools after
    // them are addressed by offset and never walked, so their contents stay
    // opaque to anything that only schedules.
    //
    // v16 splits the old opcode into action (what) and opcode (how). The record
    // grew by one byte, which is why the version moved: a v15 reader would take
    // the low byte of an action for a verb.
    //
    // v17 puts the content in the record: property (which parameter) and the row
    // pair it owns. Twelve more bytes, and a kernel event can be read without
    // touching the payload pool at all.
    //
    // v18 adds the other end of the row: `endMs`. A way of carrying an event out
    // that runs for a while -- a tween, a plugin method -- needs a stop as much
    // as a start, and until now the file only ever said when to begin.
    PutU32(out, static_cast<uint32_t>(chart.events.size()));
    for (const CompiledEvent& ev : chart.events) {
        PutU32(out, ev.id);
        out.push_back(static_cast<uint8_t>(ev.action & 0xFF));
        out.push_back(static_cast<uint8_t>((ev.action >> 8) & 0xFF));
        PutU8(out, ev.opcode);
        PutU8(out, ev.flags);
        PutU8(out, ev.targetKind);
        PutF64(out, ev.timeMs);
        // A chart built by hand -- a test, or a generator -- may leave `endMs` at
        // zero. Writing that would be writing a span that ends before it starts,
        // and a reader is right to refuse it; "no end" is not a fact a file can
        // carry, so it becomes the only honest answer: this event stops where it
        // begins.
        PutF64(out, ev.endMs > ev.timeMs ? ev.endMs : ev.timeMs);
        PutU32(out, ev.targetIndex);
        PutU32(out, ev.property);
        PutU32(out, ev.rowFrom);
        PutU32(out, ev.rowTo);
        PutU32(out, ev.payload);
        PutU32(out, ev.payloadLen);
        PutU32(out, 0);   // reserved: the live-mode expression slot
    }
    PutU32(out, static_cast<uint32_t>(chart.payloadPool.size()));
    out.insert(out.end(), chart.payloadPool.begin(), chart.payloadPool.end());
    PutU32(out, static_cast<uint32_t>(chart.stringPool.size()));
    for (const std::wstring& s : chart.stringPool) {
        PutWString(out, s);
    }
    PutU32(out, static_cast<uint32_t>(chart.handlers.size()));
    for (size_t i = 0; i < chart.handlers.size(); ++i) {
        const CompiledHandler& h = chart.handlers[i];
        // A binding below the plugin range, or two bindings for one code, would
        // make the file ambiguous about who answers an event -- and an ambiguous
        // file is worse than no file, because the ambiguity would show up only
        // when that event happens to be reached.
        if (h.action < kActPluginBase) {
            error = BinFail(L"BIN2013", path, L"handler 表里的码落在内核段：" + std::to_wstring(h.action), L"这是编译器的问题，不是谱面的问题");
            return false;
        }
        for (size_t k = 0; k < i; ++k) {
            if (chart.handlers[k].action == h.action) {
                error = BinFail(L"BIN2013", path, L"两个 handler 用同一个码：" + std::to_wstring(h.action), L"这是编译器的问题，不是谱面的问题");
                return false;
            }
        }
        PutU32(out, h.action);
        PutWString(out, h.plugin);
        PutWString(out, h.verb);
        PutI32(out, h.version);
    }

    // v18: the method table, the same shape for the same reason. A method number
    // only means something next to the name it was bound to, and that pairing has
    // to travel with the file -- a reader that had to guess from the plugins
    // installed would play two different animations from one file.
    PutU32(out, static_cast<uint32_t>(chart.methods.size()));
    for (size_t i = 0; i < chart.methods.size(); ++i) {
        const CompiledMethod& m = chart.methods[i];
        // 1..4 are the kernel's own ways and are never written here; a row in
        // that range would let a plugin rename `once`, which is the one thing the
        // fixed numbers exist to prevent.
        if (m.code < kOpkPluginBase) {
            error = BinFail(L"BIN2014", path, L"方法表里的号落在内核段：" +
                            std::to_wstring(m.code), L"这是编译器的问题，不是谱面的问题");
            return false;
        }
        for (size_t k = 0; k < i; ++k) {
            if (chart.methods[k].code == m.code) {
                error = BinFail(L"BIN2014", path, L"两个方法用同一个号：" +
                                std::to_wstring(m.code), L"这是编译器的问题，不是谱面的问题");
                return false;
            }
        }
        PutU32(out, m.code);
        PutWString(out, m.plugin);
        PutWString(out, m.name);
        PutI32(out, m.version);
    }

    FILE* fp = nullptr;
    if (_wfopen_s(&fp, path.c_str(), L"wb") != 0 || !fp) {
        error = BinFail(L"BIN1001", path, L"无法写入 " + path, L"检查目标目录是否存在、是否只读");
        return false;
    }
                    const bool ok = out.empty() ||
                    std::fwrite(out.data(), 1, out.size(), fp) == out.size();
    std::fclose(fp);
    if (!ok) {
        error = BinFail(L"BIN1002", path, L"写入中间文件失败：" + path, L"磁盘满了，或者文件被别的程序占着");
        return false;
    }
    return true;
}

bool LoadCompiled(const std::wstring& path, CompiledChart& chart, std::wstring& error) {
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, path.c_str(), L"rb") != 0 || !fp) {
        error = BinFail(L"BIN1003", path, L"无法读取 " + path, L"检查路径和权限");
        return false;
    }
    std::vector<uint8_t> in;
    uint8_t buf[4096];
    size_t got = 0;
    while ((got = std::fread(buf, 1, sizeof(buf), fp)) > 0) {
        in.insert(in.end(), buf, buf + got);
    }
    std::fclose(fp);

    size_t pos = 0;
    uint32_t magic = 0;
    uint32_t version = 0;
    if (!Reader(in, pos, magic) || magic != kMagic) {
        error = BinFail(L"BIN1004", path, L"不是 WindowsMove 编译文件（magic 不对）", L"这个文件不是 .wmb，或者传错了文件");
        return false;
    }
    if (!Reader(in, pos, version) || version > kVersion) {
        error = BinFail(L"BIN1005", path, L"编译文件版本太新（要 " + std::to_wstring(kVersion) + L"）", L"用当前版本重新 --compile");
        return false;
    }

    CompiledChart c;
    c.subpixelSamples = version >= 7;
    if (!ReaderF64(in, pos, c.durationMs) || !ReaderF64(in, pos, c.stepMs)) {
        error = BinFail(L"BIN2001", path, L"编译文件头损坏", L"文件被截断或改坏了，重新 --compile");
        return false;
    }
    int32_t loop = 0;
    int32_t objects = 0;
    int32_t shows = 0;
    if (!ReaderI32(in, pos, loop) || !ReaderI32(in, pos, c.units) ||
        !ReaderI32(in, pos, c.coords) || !ReaderI32(in, pos, c.moves) ||
        !ReaderI32(in, pos, c.sizes) || !ReaderI32(in, pos, c.clocks) ||
        !ReaderI32(in, pos, c.params)) {
        error = BinFail(L"BIN2001", path, L"编译文件头损坏", L"文件被截断或改坏了，重新 --compile");
        return false;
    }
    if (version >= 4) {
        if (!ReaderI32(in, pos, objects) || !ReaderI32(in, pos, shows)) {
            error = BinFail(L"BIN2001", path, L"编译文件头损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
    }
    c.loop = loop != 0;
    c.objects = objects;
    c.shows = shows;
    uint32_t declaredEvents = 0;
    if (version >= 15) {
        // v15 header: the mode first, because it decides whether the tables that
        // follow are the authority or just carry-over. A file that says "live"
        // is refused here rather than half-played, since this build has no
        // evaluator: the field exists so the format need not change again when
        // one arrives.
        uint8_t mode = 0;
        uint8_t seedMode = 0;
        uint64_t seedValue = 0;
        if (!ReaderU8(in, pos, mode) || !Reader(in, pos, declaredEvents) ||
            !ReaderU8(in, pos, seedMode) || !ReaderU64(in, pos, seedValue)) {
            error = BinFail(L"BIN2001", path, L"编译文件头损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        if (mode > 1 || seedMode > 1) {
            error = BinFail(L"BIN2001", path, L"编译文件头的模式字段不认识", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        if (mode == 1) {
            error = BinFail(L"BIN2012", path, L"这是 live 模式的编译文件，这版还不认", L"用这版重新 --compile，或者等支持 live 的版本");
            return false;
        }
        c.mode = mode;
        c.seedMode = seedMode;
        c.seedValue = seedValue;
    }
    if (!ReaderWString(in, pos, c.targetTitle)) {
        error = BinFail(L"BIN2001", path, L"编译文件头损坏", L"文件被截断或改坏了，重新 --compile");
        return false;
    }

    uint32_t count = 0;
    if (!Reader(in, pos, count) || count > 256) {
        error = BinFail(L"BIN2002", path, L"编译文件的窗口数不正常", L"文件被截断或改坏了，重新 --compile");
        return false;
    }
    for (uint32_t i = 0; i < count; ++i) {
        CompiledWindow w;
        int32_t hasRect = 0;
        int32_t exact = 0;
        int32_t self = 0;
        int32_t left = 0;
        int32_t top = 0;
        int32_t width = 0;
        int32_t height = 0;
        if (!ReaderI32(in, pos, w.index) || !ReaderF64(in, pos, w.layer) ||
            !ReaderI32(in, pos, hasRect) || !ReaderI32(in, pos, left) ||
            !ReaderI32(in, pos, top) || !ReaderI32(in, pos, width) ||
            !ReaderI32(in, pos, height) || !ReaderI32(in, pos, exact)) {
            error = BinFail(L"BIN2002", path, L"编译文件的窗口表损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        if (version >= 2 && !ReaderI32(in, pos, self)) {
            error = BinFail(L"BIN2002", path, L"编译文件的窗口表损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        w.hasRect = hasRect != 0;
        w.rect.left = left;
        w.rect.top = top;
        w.rect.right = left + width;
        w.rect.bottom = top + height;
        w.bindingExact = exact != 0;
        w.bindingSelf = self != 0;
        if (!ReaderWString(in, pos, w.bindingTitle)) {
            error = BinFail(L"BIN2002", path, L"编译文件的窗口表损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        uint32_t rows = 0;
        if (!Reader(in, pos, rows) || rows > 4000000) {
            error = BinFail(L"BIN2003", path, L"编译文件的轨迹表损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        std::vector<CompiledSample> row;
        row.resize(rows);
        for (uint32_t k = 0; k < rows; ++k) {
            CompiledSample& s = row[k];
            if (!ReaderI32(in, pos, s.flags)) {
                error = BinFail(L"BIN2003", path, L"编译文件的轨迹表损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            if (version >= 7) {
                if (!ReaderF64(in, pos, s.x) || !ReaderF64(in, pos, s.y) ||
                    !ReaderF64(in, pos, s.w) || !ReaderF64(in, pos, s.h)) {
                    error = BinFail(L"BIN2003", path, L"编译文件的轨迹表损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
            } else {
                int32_t sx = 0;
                int32_t sy = 0;
                int32_t sw = 0;
                int32_t sh = 0;
                if (!ReaderI32(in, pos, sx) || !ReaderI32(in, pos, sy) ||
                    !ReaderI32(in, pos, sw) || !ReaderI32(in, pos, sh)) {
                    error = BinFail(L"BIN2003", path, L"编译文件的轨迹表损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
                s.x = static_cast<double>(sx);
                s.y = static_cast<double>(sy);
                s.w = static_cast<double>(sw);
                s.h = static_cast<double>(sh);
            }
        }
        if (version == 3) {
            // Old layout: objects were owned by a window. Lift them into the
            // chart-wide table; the window becomes their default home.
            uint32_t objs = 0;
            if (!Reader(in, pos, objs) || objs > 4096) {
                error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            for (uint32_t k = 0; k < objs; ++k) {
                CompiledObject o;
                int32_t percent = 0;
                int32_t index = 0;
                if (!ReaderI32(in, pos, index) || !ReaderI32(in, pos, percent) ||
                    !ReaderF64(in, pos, o.x) || !ReaderF64(in, pos, o.y) ||
                    !ReaderF64(in, pos, o.width) || !ReaderF64(in, pos, o.height) ||
                    !ReaderWString(in, pos, o.text)) {
                    error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
                o.index = w.index * 4096 + index;   // keeps per-window order
                o.window = w.index;
                const bool pct = percent != 0;
                o.xPercent = pct;
                o.yPercent = pct;
                o.wPercent = pct;
                o.hPercent = pct;
                c.objectTable.push_back(std::move(o));
                ++c.objects;
            }
        }
        c.windows.push_back(std::move(w));
        c.samples.push_back(std::move(row));
    }

    if (version >= 8) {
        uint32_t colorCount = 0;
        if (!Reader(in, pos, colorCount) || colorCount > 4096) {
            error = BinFail(L"BIN2005", path, L"编译文件的颜色表损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        for (uint32_t i = 0; i < colorCount; ++i) {
            CompiledColor color;
            if (!ReaderI32(in, pos, color.index) || !ReaderI32(in, pos, color.r) ||
                !ReaderI32(in, pos, color.g) || !ReaderI32(in, pos, color.b) ||
                !ReaderI32(in, pos, color.a)) {
                error = BinFail(L"BIN2005", path, L"编译文件的颜色表损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            color.r = std::clamp(color.r, 0, 255);
            color.g = std::clamp(color.g, 0, 255);
            color.b = std::clamp(color.b, 0, 255);
            color.a = std::clamp(color.a, 0, 255);
            if (version >= 10) {
                uint32_t stops = 0;
                if (!ReaderI32(in, pos, color.kind) ||
                    !ReaderF64(in, pos, color.direction) ||
                    !ReaderF64(in, pos, color.controlX) ||
                    !ReaderF64(in, pos, color.controlY) ||
                    !Reader(in, pos, stops) || stops > 256) {
                    error = BinFail(L"BIN2005", path, L"编译文件的颜色表损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
                for (uint32_t k = 0; k < stops; ++k) {
                    ColorStop s;
                    int32_t rr = 0, gg = 0, bb = 0, aa = 0;
                    if (!ReaderF64(in, pos, s.ratio) || !ReaderI32(in, pos, rr) ||
                        !ReaderI32(in, pos, gg) || !ReaderI32(in, pos, bb) ||
                        !ReaderI32(in, pos, aa)) {
                        error = BinFail(L"BIN2005", path, L"编译文件的颜色表损坏", L"文件被截断或改坏了，重新 --compile");
                        return false;
                    }
                    s.r = static_cast<uint8_t>(std::clamp(rr, 0, 255));
                    s.g = static_cast<uint8_t>(std::clamp(gg, 0, 255));
                    s.b = static_cast<uint8_t>(std::clamp(bb, 0, 255));
                    s.a = static_cast<uint8_t>(std::clamp(aa, 0, 255));
                    color.stops.push_back(s);
                }
            }
            c.colors.push_back(color);
        }
        uint32_t shapeCount = 0;
        if (!Reader(in, pos, shapeCount) || shapeCount > 4096) {
            error = BinFail(L"BIN2006", path, L"编译文件的形状表损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        for (uint32_t i = 0; i < shapeCount; ++i) {
            CompiledShape shape;
            int32_t percent = 0;
            if (!ReaderI32(in, pos, shape.index) || !ReaderI32(in, pos, shape.kind) ||
                !ReaderF64(in, pos, shape.radius) || !ReaderI32(in, pos, percent)) {
                error = BinFail(L"BIN2006", path, L"编译文件的形状表损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            shape.radiusPercent = percent != 0;
            if (version >= 11) {
                uint32_t ops = 0;
                if (!Reader(in, pos, ops) || ops > 65536) {
                    error = BinFail(L"BIN2006", path, L"编译文件的形状表损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
                shape.path.reserve(ops);
                for (uint32_t k = 0; k < ops; ++k) {
                    int32_t cmd = 0;
                    platform::PathOp op;
                    if (!ReaderI32(in, pos, cmd)) {
                        error = BinFail(L"BIN2006", path, L"编译文件的形状表损坏", L"文件被截断或改坏了，重新 --compile");
                        return false;
                    }
                    op.cmd = static_cast<platform::PathCmd>(cmd);
                    for (platform::PathPoint& p : op.p) {
                        if (!ReaderF64(in, pos, p.x) || !ReaderF64(in, pos, p.y)) {
                            error = BinFail(L"BIN2006", path, L"编译文件的形状表损坏", L"文件被截断或改坏了，重新 --compile");
                            return false;
                        }
                    }
                    shape.path.push_back(op);
                }
            }
            if (version >= 12) {
                uint32_t keys = 0;
                if (!Reader(in, pos, keys) || keys > 65536) {
                    error = BinFail(L"BIN2007", path, L"编译文件的形状轨道损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
                shape.track.reserve(keys);
                for (uint32_t k = 0; k < keys; ++k) {
                    ShapeKey key;
                    uint32_t ops = 0;
                    int32_t hardCut = 0;
                    if (!ReaderF64(in, pos, key.timeMs) || !ReaderU64(in, pos, key.topology) ||
                        !ReaderI32(in, pos, hardCut) || !Reader(in, pos, ops) || ops > 65536) {
                        error = BinFail(L"BIN2007", path, L"编译文件的形状轨道损坏", L"文件被截断或改坏了，重新 --compile");
                        return false;
                    }
                    key.hardCut = hardCut != 0;
                    key.ops.reserve(ops);
                    for (uint32_t j = 0; j < ops; ++j) {
                        int32_t cmd = 0;
                        platform::PathOp op;
                        if (!ReaderI32(in, pos, cmd)) {
                            error = BinFail(L"BIN2007", path, L"编译文件的形状轨道损坏", L"文件被截断或改坏了，重新 --compile");
                            return false;
                        }
                        op.cmd = static_cast<platform::PathCmd>(cmd);
                        for (platform::PathPoint& p : op.p) {
                            if (!ReaderF64(in, pos, p.x) || !ReaderF64(in, pos, p.y)) {
                                error = BinFail(L"BIN2007", path, L"编译文件的形状轨道损坏", L"文件被截断或改坏了，重新 --compile");
                                return false;
                            }
                        }
                        key.ops.push_back(op);
                    }
                    shape.track.push_back(std::move(key));
                }
            }
            c.shapes.push_back(shape);
        }
    }

    if (version >= 4) {
        uint32_t count2 = 0;
        if (!Reader(in, pos, count2) || count2 > 4096) {
            error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        c.objectTable.clear();
        for (uint32_t i = 0; i < count2; ++i) {
            CompiledObject o;
            int32_t mask = 0;
            int32_t space = 0;
            if (!ReaderI32(in, pos, o.index) || !ReaderI32(in, pos, o.window) ||
                !ReaderI32(in, pos, mask)) {
                error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            if (version >= 5 && !ReaderI32(in, pos, space)) {
                error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            if (version >= 8) {
                int32_t radiusPercent = 0;
                if (!ReaderI32(in, pos, o.color) || !ReaderI32(in, pos, o.textColor) ||
                    !ReaderI32(in, pos, o.shapeKind) ||
                    !ReaderF64(in, pos, o.shapeRadius) ||
                    !ReaderI32(in, pos, radiusPercent) ||
                    !ReaderF64(in, pos, o.transparent) || !ReaderF64(in, pos, o.degree)) {
                    error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
                o.shapeRadiusPercent = radiusPercent != 0;
                if (version >= 9) {
                    int32_t styleMask = 0;
                    if (!ReaderF64(in, pos, o.scale) ||
                        !ReaderF64(in, pos, o.shapeWidth) ||
                        !ReaderF64(in, pos, o.shapeHeight) ||
                        !ReaderI32(in, pos, styleMask)) {
                        error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                        return false;
                    }
                    o.hasShapeWidth = (styleMask & 1) != 0;
                    o.hasShapeHeight = (styleMask & 2) != 0;
                    o.shapeWidthPercent = (styleMask & 4) != 0;
                    o.shapeHeightPercent = (styleMask & 8) != 0;
                    o.shapeRadiusSet = (styleMask & 16) != 0;
                }
            }
            if (!ReaderF64(in, pos, o.x) || !ReaderF64(in, pos, o.y) ||
                !ReaderF64(in, pos, o.width) || !ReaderF64(in, pos, o.height) ||
                !ReaderWString(in, pos, o.text)) {
                error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            if (version >= 6) {
                o.xPercent = (mask & 1) != 0;
                o.yPercent = (mask & 2) != 0;
                o.wPercent = (mask & 4) != 0;
                o.hPercent = (mask & 8) != 0;
            } else {
                const bool pct = mask != 0;
                o.xPercent = pct;
                o.yPercent = pct;
                o.wPercent = pct;
                o.hPercent = pct;
            }
            o.space = space;
            uint32_t showCount = 0;
            if (!Reader(in, pos, showCount) || showCount > 4096) {
                error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            for (uint32_t k = 0; k < showCount; ++k) {
                CompiledShow s;
                uint32_t ws = 0;
                if (!ReaderF64(in, pos, s.startMs) || !ReaderF64(in, pos, s.endMs) ||
                    !Reader(in, pos, ws) || ws > 256) {
                    error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
                for (uint32_t j = 0; j < ws; ++j) {
                    int32_t w = 0;
                    if (!ReaderI32(in, pos, w)) {
                        error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                        return false;
                    }
                    s.windows.push_back(w);
                }
                o.shows.push_back(std::move(s));
            }
            uint32_t sampleRows = 0;
            if (!Reader(in, pos, sampleRows) || sampleRows > 4000000) {
                error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            for (uint32_t k = 0; k < sampleRows; ++k) {
                CompiledObjectSample s;
                if (!ReaderF64(in, pos, s.x) || !ReaderF64(in, pos, s.y) ||
                    !ReaderF64(in, pos, s.w) || !ReaderF64(in, pos, s.h)) {
                    error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
                if (version >= 9) {
                    int32_t hasStyle = 0;
                    if (!ReaderI32(in, pos, hasStyle) ||
                        !ReaderF64(in, pos, s.degree) ||
                        !ReaderF64(in, pos, s.transparent) ||
                        !ReaderF64(in, pos, s.shapeWidth) ||
                        !ReaderF64(in, pos, s.shapeHeight) ||
                        !ReaderF64(in, pos, s.shapeRadius)) {
                        error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                        return false;
                    }
                    s.hasStyle = hasStyle != 0;
                }
                o.samples.push_back(s);
            }
            if (version >= 10) {
                int32_t borderMask = 0;
                int32_t fontMask = 0;
                int32_t marginPercent = 0;
                if (!ReaderF64(in, pos, o.layer) ||
                    !ReaderF64(in, pos, o.anchorX) ||
                    !ReaderF64(in, pos, o.anchorY) ||
                    !ReaderF64(in, pos, o.centerX) ||
                    !ReaderF64(in, pos, o.centerY) ||
                    !ReaderI32(in, pos, o.fillKind) ||
                    !ReaderWString(in, pos, o.imagePath) ||
                    !ReaderI32(in, pos, o.borderKind) ||
                    !ReaderI32(in, pos, o.borderLine) ||
                    !ReaderI32(in, pos, o.borderColor) ||
                    !ReaderF64(in, pos, o.borderThick) ||
                    !ReaderI32(in, pos, borderMask) ||
                    !ReaderWString(in, pos, o.fontFamily) ||
                    !ReaderF64(in, pos, o.fontSize) ||
                    !ReaderI32(in, pos, fontMask) ||
                    !ReaderI32(in, pos, o.textAlign) ||
                    !ReaderI32(in, pos, o.textDirection) ||
                    !ReaderF64(in, pos, o.marginTop) ||
                    !ReaderF64(in, pos, o.marginRight) ||
                    !ReaderF64(in, pos, o.marginBottom) ||
                    !ReaderF64(in, pos, o.marginLeft) ||
                    !ReaderI32(in, pos, marginPercent)) {
                    error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
                o.borderThickPercent = (borderMask & 1) != 0;
                o.hasFontSize = (fontMask & 1) != 0;
                o.fontSizePercent = (fontMask & 2) != 0;
                o.fontWeight = (fontMask & 4) != 0 ? 1 : 0;
                o.italic = (fontMask & 8) != 0;
                o.marginPercent = marginPercent != 0;
            }
            if (version >= 11) {
                if (!ReaderI32(in, pos, o.shapeSlot)) {
                    error = BinFail(L"BIN2004", path, L"编译文件的对象表损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
            }
            c.objectTable.push_back(std::move(o));
        }
        c.objects = static_cast<int>(c.objectTable.size());
    }

    if (version >= 13) {
        uint32_t plugins = 0;
        if (!Reader(in, pos, plugins) || plugins > 256) {
            error = BinFail(L"BIN2008", path, L"编译文件的插件清单损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        for (uint32_t k = 0; k < plugins; ++k) {
            CompiledPlugin p;
            if (!ReaderWString(in, pos, p.name) || !ReaderWString(in, pos, p.version) ||
                !ReaderI32(in, pos, p.abi) || !ReaderWString(in, pos, p.fingerprint)) {
                error = BinFail(L"BIN2008", path, L"编译文件的插件清单损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            if (version >= 14) {
                uint32_t chunks = 0;
                if (!Reader(in, pos, chunks) || chunks > 4096) {
                    error = BinFail(L"BIN2009", path, L"编译文件的插件数据损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
                for (uint32_t j = 0; j < chunks; ++j) {
                    PluginChunk chunk;
                    uint32_t size = 0;
                    if (!ReaderWString(in, pos, chunk.name) || !Reader(in, pos, size) ||
                        size > 1u << 26 || in.size() - pos < size) {
                        error = BinFail(L"BIN2009", path, L"编译文件的插件数据损坏", L"文件被截断或改坏了，重新 --compile");
                        return false;
                    }
                    chunk.plugin = p.name;
                    chunk.bytes.assign(in.begin() + static_cast<std::ptrdiff_t>(pos),
                                       in.begin() + static_cast<std::ptrdiff_t>(pos + size));
                    pos += size;
                    p.chunks.push_back(std::move(chunk));
                }
            }
            c.plugins.push_back(std::move(p));
        }
    }

    if (version >= 15) {
        // The instruction layer. Records are fixed width, so the walk needs no
        // payload parsing; the pools are addressed by offset and never walked.
        //
        // v15 kept one number for both halves of an instruction; v16 reads the
        // action and the opcode separately. A v15 file is translated on the way
        // in -- the old verbs that only ever meant "carry this out differently"
        // become the set action with the matching opcode.
        //
        // v17 moved what an event writes out of the payload into the record. A
        // v16 file is unpacked after the pools are in: its three i32s become
        // property / rowFrom / rowTo, so everything above this line sees one shape.
        const bool split = version >= 16;
        const bool content = version >= 17;
        // v18 adds `endMs` after `timeMs`. An older file never had a span, so its
        // rows get the only honest answer: the event stops where it starts.
        const bool spanned = version >= 18;
        uint32_t events = 0;
        if (!Reader(in, pos, events) || events > 1000000u) {
            error = BinFail(L"BIN2010", path, L"编译文件的事件表损坏（条数不正常）", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        c.events.reserve(events);
        for (uint32_t i = 0; i < events; ++i) {
            CompiledEvent ev;
            uint32_t id = 0;
            uint32_t targetIndex = 0;
            uint32_t payload = 0;
            uint32_t payloadLen = 0;
            uint32_t reserved = 0;
            uint8_t opLo = 0;
            uint8_t opHi = 0;
            uint8_t how = 0;
            uint8_t flags = 0;
            uint8_t kind = 0;
            bool ok = false;
            if (content) {
                ok = Reader(in, pos, id) && ReaderU8(in, pos, opLo) &&
                     ReaderU8(in, pos, opHi) && ReaderU8(in, pos, how) &&
                     ReaderU8(in, pos, flags) && ReaderU8(in, pos, kind) &&
                     ReaderF64(in, pos, ev.timeMs) &&
                     (!spanned || ReaderF64(in, pos, ev.endMs)) &&
                     Reader(in, pos, targetIndex) &&
                     Reader(in, pos, ev.property) && Reader(in, pos, ev.rowFrom) &&
                     Reader(in, pos, ev.rowTo) && Reader(in, pos, payload) &&
                     Reader(in, pos, payloadLen) && Reader(in, pos, reserved);
            } else if (split) {
                ok = Reader(in, pos, id) && ReaderU8(in, pos, opLo) &&
                     ReaderU8(in, pos, opHi) && ReaderU8(in, pos, how) &&
                     ReaderU8(in, pos, flags) && ReaderU8(in, pos, kind) &&
                     ReaderF64(in, pos, ev.timeMs) && Reader(in, pos, targetIndex) &&
                     Reader(in, pos, payload) && Reader(in, pos, payloadLen) &&
                     Reader(in, pos, reserved);
            } else {
                ok = Reader(in, pos, id) && ReaderU8(in, pos, opLo) &&
                     ReaderU8(in, pos, opHi) && ReaderU8(in, pos, flags) &&
                     ReaderU8(in, pos, kind) && ReaderF64(in, pos, ev.timeMs) &&
                     Reader(in, pos, targetIndex) && Reader(in, pos, payload) &&
                     Reader(in, pos, payloadLen) && Reader(in, pos, reserved);
            }
            if (!ok) {
                error = BinFail(L"BIN2010", path, L"编译文件的事件表损坏（记录被截断）", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            ev.id = id;
            const uint16_t code = static_cast<uint16_t>(opLo | (opHi << 8));
            if (split) {
                ev.action = code;
                ev.opcode = how;
            } else {
                SplitLegacyOpcode(code, ev.action, ev.opcode);
            }
            ev.flags = flags;
            ev.targetKind = kind;
            ev.targetIndex = targetIndex;
            ev.payload = payload;
            ev.payloadLen = payloadLen;
            if (!spanned) {
                ev.endMs = ev.timeMs;
            }
            c.events.push_back(ev);
        }
        uint32_t poolSize = 0;
        if (!Reader(in, pos, poolSize) || in.size() - pos < poolSize) {
            error = BinFail(L"BIN2010", path, L"编译文件的事件参数池损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        c.payloadPool.assign(in.begin() + static_cast<std::ptrdiff_t>(pos),
                             in.begin() + static_cast<std::ptrdiff_t>(pos + poolSize));
        pos += poolSize;

        // Up to v16 an event's content lived in its payload: three i32 TLVs saying
        // which parameter, which first row, which last row. Unpack them here, now
        // that the pool is in hand, so everything downstream sees one shape. Rows
        // that are not three i32s say the file is damaged -- but the payload bounds
        // check below has the final word, so a bad offset simply leaves zeros here.
        if (!content) {
            for (CompiledEvent& ev : c.events) {
                if (ev.action != kActSet || ev.payloadLen < 12 ||
                    ev.payload > c.payloadPool.size() ||
                    c.payloadPool.size() - ev.payload < ev.payloadLen) {
                    continue;
                }
                std::uint32_t values[3] = { 0, 0, 0 };
                bool wellFormed = true;
                for (int k = 0; k < 3 && wellFormed; ++k) {
                    const std::uint8_t* q = c.payloadPool.data() + ev.payload + k * 8;
                    wellFormed = q[0] == 2 && q[1] == 0 && q[2] == 4 && q[3] == 0;
                    if (wellFormed) {
                        for (int b = 0; b < 4; ++b) {
                            values[k] |= static_cast<std::uint32_t>(q[4 + b]) << (b * 8);
                        }
                    }
                }
                if (wellFormed) {
                    ev.property = values[0];
                    ev.rowFrom = values[1];
                    ev.rowTo = values[2];
                }
            }
        }
        uint32_t strings = 0;
        if (!Reader(in, pos, strings) || strings > 100000u) {
            error = BinFail(L"BIN2010", path, L"编译文件的事件字符串池损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        c.stringPool.reserve(strings);
        for (uint32_t i = 0; i < strings; ++i) {
            std::wstring s;
            if (!ReaderWString(in, pos, s)) {
                error = BinFail(L"BIN2010", path, L"编译文件的事件字符串池损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            c.stringPool.push_back(std::move(s));
        }
        uint32_t handlers = 0;
        if (!Reader(in, pos, handlers) || handlers > 4096u) {
            error = BinFail(L"BIN2010", path, L"编译文件的 handler 表损坏", L"文件被截断或改坏了，重新 --compile");
            return false;
        }
        c.handlers.reserve(handlers);
        for (uint32_t i = 0; i < handlers; ++i) {
            uint32_t code = 0;
            CompiledHandler h;
            if (!Reader(in, pos, code) || !ReaderWString(in, pos, h.plugin) ||
                !ReaderWString(in, pos, h.verb) || !ReaderI32(in, pos, h.version)) {
                error = BinFail(L"BIN2010", path, L"编译文件的 handler 表损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            if (code < kActPluginBase || code > 0xFFFFu) {
                error = BinFail(L"BIN2010", path, L"handler 表的码不在插件段：" + std::to_wstring(code), L"文件被改坏了，重新 --compile");
                return false;
            }
            h.action = static_cast<uint16_t>(code);
            c.handlers.push_back(std::move(h));
        }
        if (spanned) {
            uint32_t methods = 0;
            if (!Reader(in, pos, methods) || methods > 256u) {
                error = BinFail(L"BIN2010", path, L"编译文件的方法表损坏", L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            c.methods.reserve(methods);
            for (uint32_t i = 0; i < methods; ++i) {
                uint32_t code = 0;
                CompiledMethod m;
                if (!Reader(in, pos, code) || !ReaderWString(in, pos, m.plugin) ||
                    !ReaderWString(in, pos, m.name) || !ReaderI32(in, pos, m.version)) {
                    error = BinFail(L"BIN2010", path, L"编译文件的方法表损坏", L"文件被截断或改坏了，重新 --compile");
                    return false;
                }
                if (code < kOpkPluginBase || code > kOpkPluginLast) {
                    error = BinFail(L"BIN2010", path, L"方法表的号不在方法段：" + std::to_wstring(code),
                                    L"文件被改坏了，重新 --compile");
                    return false;
                }
                m.code = static_cast<std::uint8_t>(code);
                c.methods.push_back(std::move(m));
            }
        }
        if (declaredEvents != c.events.size()) {
            error = BinFail(L"BIN2010", path, L"事件条数与文件头对不上（头说 " +
                                std::to_wstring(declaredEvents) + L"，表里 " +
                                std::to_wstring(c.events.size()) + L"）",
                            L"文件被截断或改坏了，重新 --compile");
            return false;
        }
    }

    // What can only be checked once both the events and the pools are in hand:
    // every offset has to land inside its pool, every plugin opcode has to be
    // bound, and the timeline has to be monotone -- the player trusts that order
    // and never sorts at run time.
    if (!c.events.empty()) {
        double previous = -1.0;
        std::vector<uint32_t> ids;
        ids.reserve(c.events.size());
        for (const CompiledEvent& ev : c.events) {
            const bool badTime = !(ev.timeMs >= 0.0) || ev.timeMs < previous;
            const bool badTarget = ev.id == 0 || ev.targetKind > kTargetEvent;
            const bool badPayload = ev.payload > c.payloadPool.size() ||
                                    c.payloadPool.size() - ev.payload < ev.payloadLen;
            // A span that ends before it starts is a file that has lost a number,
            // and a driver walking it would either never be called or never stop.
            const bool badSpan = !(ev.endMs >= ev.timeMs);
            if (badTime || badTarget || badPayload || badSpan) {
                error = BinFail(L"BIN2010", path, L"编译文件的事件表损坏（第 " +
                                    std::to_wstring(ev.id) + L" 条：时刻、目标或参数越界）",
                                L"文件被截断或改坏了，重新 --compile");
                return false;
            }
            if (ev.action >= kActPluginBase && !Bound(c.handlers, ev.action)) {
                error = BinFail(L"BIN2010", path, L"事件用了没登记的插件码 " +
                                    std::to_wstring(ev.action),
                                L"文件被改坏了，重新 --compile");
                return false;
            }
            if (ev.opcode >= kOpkPluginBase && !MethodBound(c.methods, ev.opcode)) {
                error = BinFail(L"BIN2010", path,
                                L"事件 " + std::to_wstring(ev.id) + L" 用了没登记的方法号 " +
                                    std::to_wstring(ev.opcode),
                                L"文件被改坏了，重新 --compile");
                return false;
            }
            if (!TargetInTable(c, ev)) {
                error = BinFail(L"BIN2010", path, L"事件 " + std::to_wstring(ev.id) +
                                    L" 指向的窗口或对象不在表里（下标 " +
                                    std::to_wstring(ev.targetIndex) + L"）",
                                L"文件被改坏了，重新 --compile");
                return false;
            }
            // A row-driven event has to say which parameter it writes and which
            // rows it owns -- that is the whole reason v17 moved those numbers out
            // of the opaque payload. An event that claims to read rows but names
            // neither is damaged, however well its offsets land.
            if (ev.action == kActSet && ev.opcode == kOpkSample) {
                const bool badRows = ev.property == 0 || ev.rowTo < ev.rowFrom;
                if (badRows) {
                    error = BinFail(L"BIN2010", path, L"事件表里的采样跨度不成立（第 " +
                                        std::to_wstring(ev.id) + L" 条）",
                                    L"文件被改坏了，重新 --compile");
                    return false;
                }
            }
            previous = ev.timeMs;
            ids.push_back(ev.id);
        }
        std::sort(ids.begin(), ids.end());
        if (std::adjacent_find(ids.begin(), ids.end()) != ids.end()) {
            error = BinFail(L"BIN2010", path, L"编译文件里有两个事件用同一个编号", L"文件被改坏了，重新 --compile");
            return false;
        }
    }

    chart = std::move(c);
    return true;
}

ChartSample SampleCompiled(const CompiledChart& chart, double ms, int windowIndex) {
    ChartSample out;
    const int slot = chart.SlotOf(windowIndex);
    if (slot < 0) {
        return out;
    }
    const std::vector<CompiledSample>& row = chart.samples[static_cast<size_t>(slot)];
    if (row.empty()) {
        return out;
    }

    double pos = ms;
    if (pos < 0.0) {
        pos = 0.0;
    }
    const double step = chart.stepMs > 0.05 ? chart.stepMs : 4.0;
    double index = pos / step;
    const double last = static_cast<double>(row.size() - 1);
    if (index > last) {
        index = last;
    }
    size_t k = static_cast<size_t>(index);
    if (k + 1 >= row.size()) {
        k = row.size() - 1;
    }
    const CompiledSample& a = row[k];

    double u = (k + 1 < row.size()) ? (index - static_cast<double>(k)) : 0.0;
    if (u < 0.0) {
        u = 0.0;
    }
    if (u > 1.0) {
        u = 1.0;
    }

    bool blended = false;
    double bx = 0.0;
    double by = 0.0;
    double bw = 0.0;
    double bh = 0.0;
    if (u > 0.0 && k + 1 < row.size()) {
        const CompiledSample& b = row[k + 1];
        if ((a.flags & kSamplePosition) && (b.flags & kSamplePosition) &&
            (a.flags & kSampleSize) == (b.flags & kSampleSize)) {
            bx = a.x + (b.x - a.x) * u;
            by = a.y + (b.y - a.y) * u;
            bw = a.w + (b.w - a.w) * u;
            bh = a.h + (b.h - a.h) * u;
            blended = true;
        }
    }

    if (blended) {
        out.hasPosition = true;
        out.center.x = static_cast<int>(std::lround(bx));
        out.center.y = static_cast<int>(std::lround(by));
        out.hasExactCenter = chart.subpixelSamples;
        out.exactCenterX = bx;
        out.exactCenterY = by;
        if (a.flags & kSampleSize) {
            out.hasSize = true;
            out.size.cx = static_cast<int>(std::lround(bw));
            out.size.cy = static_cast<int>(std::lround(bh));
            out.hasExactSize = chart.subpixelSamples;
            out.exactSizeW = bw;
            out.exactSizeH = bh;
        }
        out.hasX = true;
        out.hasY = true;
        out.x = bx;
        out.y = by;
        return out;
    }

    if (a.flags & kSamplePosition) {
        out.hasPosition = true;
        out.center.x = static_cast<int>(std::lround(a.x));
        out.center.y = static_cast<int>(std::lround(a.y));
        out.hasExactCenter = chart.subpixelSamples;
        out.exactCenterX = a.x;
        out.exactCenterY = a.y;
    }
    if (a.flags & kSampleSize) {
        out.hasSize = true;
        out.size.cx = static_cast<int>(std::lround(a.w));
        out.size.cy = static_cast<int>(std::lround(a.h));
        out.hasExactSize = chart.subpixelSamples;
        out.exactSizeW = a.w;
        out.exactSizeH = a.h;
    }
    if (a.flags & kSampleX) {
        out.hasX = true;
        out.x = a.x;
    }
    if (a.flags & kSampleY) {
        out.hasY = true;
        out.y = a.y;
    }
    return out;
}

// Outline of an animated generator at ms: interpolate between the two adjacent
// keys when they describe the same command sequence, hold the earlier one when
// they do not (a vertex count changes in steps, it cannot be half-way).
bool SampleShapeTrack(const CompiledShape& shape, double ms, std::vector<platform::PathOp>& out) {
    const std::vector<ShapeKey>& track = shape.track;
    if (track.empty()) {
        return false;
    }
    if (ms <= track.front().timeMs) {
        out = track.front().ops;
        return true;
    }
    if (ms >= track.back().timeMs) {
        out = track.back().ops;
        return true;
    }
    size_t lo = 0;
    size_t hi = track.size() - 1;
    while (hi - lo > 1) {
        const size_t mid = (lo + hi) / 2;
        if (track[mid].timeMs <= ms) {
            lo = mid;
        } else {
            hi = mid;
        }
    }
    const ShapeKey& a = track[lo];
    const ShapeKey& b = track[hi];
    const double span = b.timeMs - a.timeMs;
    const double u = (span > 0.0) ? std::clamp((ms - a.timeMs) / span, 0.0, 1.0) : 0.0;
    out = a.ops;
    if (b.hardCut) {
        // A cut: nothing between the two keys, the old shape holds until it.
        return true;
    }
    if (a.topology != b.topology || a.ops.size() != b.ops.size()) {
        return true;
    }
    for (size_t i = 0; i < out.size(); ++i) {
        if (out[i].cmd != b.ops[i].cmd) {
            out = a.ops;
            return true;
        }
        for (int k = 0; k < 3; ++k) {
            out[i].p[k].x = a.ops[i].p[k].x + (b.ops[i].p[k].x - a.ops[i].p[k].x) * u;
            out[i].p[k].y = a.ops[i].p[k].y + (b.ops[i].p[k].y - a.ops[i].p[k].y) * u;
        }
    }
    return true;
}

std::vector<DrawnObject> ObjectsForWindow(const CompiledChart& chart, double ms,
                                          int windowIndex) {
    const double step = chart.stepMs > 0.05 ? chart.stepMs : 4.0;
    const auto findColor = [&](int index) -> const CompiledColor* {
        for (const CompiledColor& c : chart.colors) {
            if (c.index == index) {
                return &c;
            }
        }
        return nullptr;
    };
    const PaintLookup paint = [&](int index, double transparent, ColorPaint& dst) {
        const CompiledColor* c = findColor(index);
        if (c == nullptr) {
            return false;
        }
        const double keep = 1.0 - std::clamp(transparent, 0.0, 1.0);
        dst.kind = static_cast<ColorKind>(c->kind);
        dst.r = static_cast<uint8_t>(std::clamp(c->r, 0, 255));
        dst.g = static_cast<uint8_t>(std::clamp(c->g, 0, 255));
        dst.b = static_cast<uint8_t>(std::clamp(c->b, 0, 255));
        dst.a = static_cast<uint8_t>(std::lround(
            static_cast<double>(std::clamp(c->a, 0, 255)) * keep));
        dst.direction = c->direction;
        dst.controlX = c->controlX;
        dst.controlY = c->controlY;
        dst.stops = c->stops;
        for (ColorStop& s : dst.stops) {
            s.a = static_cast<uint8_t>(std::lround(static_cast<double>(s.a) * keep));
        }
        return true;
    };

    std::vector<DrawnObject> out;
    out.reserve(chart.objectTable.size());
    for (const CompiledObject& o : chart.objectTable) {
        bool visible = false;
        if (o.shows.empty()) {
            // No show span: the object belongs to the screen and every stage
            // window is a viewport onto it. Legacy files keep their home index.
            visible = (o.window < 0) || (o.window == windowIndex);
        } else {
            for (const CompiledShow& s : o.shows) {
                if (ms < s.startMs || ms >= s.endMs) {
                    continue;
                }
                if (s.windows.empty()) {
                    visible = (o.window < 0) || (o.window == windowIndex);
                } else if (std::find(s.windows.begin(), s.windows.end(), windowIndex) !=
                           s.windows.end()) {
                    visible = true;
                }
            }
        }
        if (!visible) {
            continue;
        }

        ObjectFrame f;
        f.x = o.x;
        f.y = o.y;
        f.width = o.width;
        f.height = o.height;
        f.xPercent = o.xPercent;
        f.yPercent = o.yPercent;
        f.wPercent = o.wPercent;
        f.hPercent = o.hPercent;
        f.space = o.space;
        f.shapeRadius = o.shapeRadius;
        f.shapeRadiusPercent = o.shapeRadiusPercent;
        f.shapeRadiusSet = o.shapeRadiusSet;
        f.hasShapeWidth = o.hasShapeWidth;
        f.hasShapeHeight = o.hasShapeHeight;
        f.shapeWidth = o.shapeWidth;
        f.shapeHeight = o.shapeHeight;
        f.shapeWidthPercent = o.shapeWidthPercent;
        f.shapeHeightPercent = o.shapeHeightPercent;
        f.degree = o.degree;
        f.centerX = o.centerX;
        f.centerY = o.centerY;
        f.transparent = o.transparent;

        if (!o.samples.empty()) {
            double index = (ms > 0.0 ? ms : 0.0) / step;
            const double last = static_cast<double>(o.samples.size() - 1);
            if (index > last) {
                index = last;
            }
            size_t k = static_cast<size_t>(index);
            if (k + 1 >= o.samples.size()) {
                k = o.samples.size() - 1;
            }
            const CompiledObjectSample& a = o.samples[k];
            double u = (k + 1 < o.samples.size()) ? (index - static_cast<double>(k)) : 0.0;
            u = std::clamp(u, 0.0, 1.0);
            if (u > 0.0 && k + 1 < o.samples.size()) {
                const CompiledObjectSample& b = o.samples[k + 1];
                f.x = a.x + (b.x - a.x) * u;
                f.y = a.y + (b.y - a.y) * u;
                f.width = a.w + (b.w - a.w) * u;
                f.height = a.h + (b.h - a.h) * u;
            } else {
                f.x = a.x;
                f.y = a.y;
                f.width = a.w;
                f.height = a.h;
            }
            if (a.hasStyle) {
                f.degree = a.degree;
                f.transparent = a.transparent;
                f.shapeWidth = a.shapeWidth;
                f.shapeHeight = a.shapeHeight;
                f.shapeRadius = a.shapeRadius;
                if (u > 0.0 && k + 1 < o.samples.size()) {
                    const CompiledObjectSample& b = o.samples[k + 1];
                    if (b.hasStyle) {
                        f.degree = a.degree + (b.degree - a.degree) * u;
                        f.transparent = a.transparent + (b.transparent - a.transparent) * u;
                        f.shapeWidth = a.shapeWidth + (b.shapeWidth - a.shapeWidth) * u;
                        f.shapeHeight = a.shapeHeight + (b.shapeHeight - a.shapeHeight) * u;
                        f.shapeRadius = a.shapeRadius + (b.shapeRadius - a.shapeRadius) * u;
                    }
                }
            }
        }

        std::vector<platform::PathOp> morph;
        if (o.shapeSlot >= 0) {
            // The outline is shared by every object that borrowed this shape, so
            // it is copied here once per frame rather than re-parsed.
            if (const CompiledShape* shape = chart.FindShape(o.shapeSlot)) {
                if (shape->track.empty() || !SampleShapeTrack(*shape, ms, morph)) {
                    f.path = &shape->path;
                } else {
                    f.path = &morph;
                }
            }
        }

        ObjectStyle st;
        st.index = o.index;
        st.layer = o.layer;
        st.text = o.text;
        st.shapeKind = o.shapeKind;
        st.imagePath = o.imagePath;
        st.fillKind = o.fillKind;
        st.color = o.color;
        st.textColor = o.textColor;
        st.borderKind = o.borderKind;
        st.borderLine = o.borderLine;
        st.borderColor = o.borderColor;
        st.borderThick = o.borderThick;
        st.borderThickPercent = o.borderThickPercent;
        st.fontFamily = o.fontFamily;
        st.fontSize = o.fontSize;
        st.fontSizePercent = o.fontSizePercent;
        st.hasFontSize = o.hasFontSize;
        st.fontWeight = o.fontWeight;
        st.italic = o.italic;
        st.textAlign = o.textAlign;
        st.textDirection = o.textDirection;
        st.marginTop = o.marginTop;
        st.marginRight = o.marginRight;
        st.marginBottom = o.marginBottom;
        st.marginLeft = o.marginLeft;
        st.marginPercent = o.marginPercent;

        out.push_back(AssembleDrawnObject(st, f, paint));
    }
    SortDrawn(out);
    return out;
}

double CompiledLayerOf(const CompiledChart& chart, int windowIndex) {
    const CompiledWindow* w = chart.WindowAt(windowIndex);
    return w ? w->layer : 0.0;
}

} // namespace wmove
