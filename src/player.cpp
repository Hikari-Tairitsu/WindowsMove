#include "player.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <fstream>
#include <iterator>
#include <map>
#include <utility>

#include "platform/system.h"

namespace wmove {
namespace {

constexpr double kMinSpeed = 0.1;
constexpr double kMaxSpeed = 10.0;

// Chart colours -> canvas paints. The conversion is pure data: no device
// concept crosses this boundary.
platform::Paint ToPaint(const ColorPaint& c) {
    platform::Paint p;
    p.color = platform::MakeRgba(c.r, c.g, c.b, c.a);
    switch (c.kind) {
    case ColorKind::Linear: p.kind = platform::PaintKind::Linear; break;
    case ColorKind::Radial: p.kind = platform::PaintKind::Radial; break;
    case ColorKind::Surround: p.kind = platform::PaintKind::Surround; break;
    default: p.kind = platform::PaintKind::Solid; break;
    }
    p.directionDeg = c.direction;
    p.centerX = c.controlX;
    p.centerY = c.controlY;
    p.stops.reserve(c.stops.size());
    for (const ColorStop& s : c.stops) {
        p.stops.push_back(platform::GradStop{s.ratio, platform::MakeRgba(s.r, s.g, s.b, s.a)});
    }
    return p;
}

platform::LineStyle ToLineStyle(int borderLine) {
    switch (static_cast<BorderLine>(borderLine)) {
    case BorderLine::Dashed: return platform::LineStyle::Dashed;
    case BorderLine::Dotted: return platform::LineStyle::Dotted;
    case BorderLine::DashDot: return platform::LineStyle::DashDot;
    case BorderLine::DashDotDot: return platform::LineStyle::DashDotDot;
    default: return platform::LineStyle::Solid;
    }
}

platform::ShapeKind ToShapeKind(int shapeKind) {
    switch (static_cast<ObjectShapeKind>(shapeKind)) {
    case ObjectShapeKind::Rectangle: return platform::ShapeKind::Rectangle;
    case ObjectShapeKind::Round: return platform::ShapeKind::Ellipse;
    case ObjectShapeKind::Rounded: return platform::ShapeKind::Rounded;
    case ObjectShapeKind::Path: return platform::ShapeKind::Path;
    default: return platform::ShapeKind::None;
    }
}

// Optional per-frame trace for debugging: point WINDOWS_MOVE_TRACE at a file
// and every applied frame is appended as "ms,index", followed by the rect of
// each bound window: "ms,index,x,y,w,h,hasSize". Off by default.
void TraceFrame(double positionMs, int index, int x, int y, int w, int h, bool hasSize) {
    static std::ofstream fp = []() -> std::ofstream {
        const std::wstring path = platform::EnvironmentVariable(L"WINDOWS_MOVE_TRACE");
        if (path.empty()) {
            return std::ofstream();
        }
        return std::ofstream(path, std::ios::out);
    }();
    if (!fp.is_open()) {
        return;
    }
    fp << positionMs << ',' << index << ',' << x << ',' << y << ',' << w << ',' << h << ','
       << (hasSize ? 1 : 0) << '\n';
    fp.flush();
}

} // namespace

// The stage's painter: it holds the objects that belong to one chart window at
// the current instant and lays them out for the canvas. All the drawing verbs
// are neutral; the backend decides what a rounded rectangle or a radial ramp
// actually looks like.
struct WindowPlayer::StageHost final : platform::StagePainter {
    WindowPlayer*              owner = nullptr;
    int                        index = 0;
    std::vector<DrawnObject>   objects;

    bool HasContent() const override { return !objects.empty(); }

    bool RepaintsOnMove() const override {
        return std::any_of(objects.begin(), objects.end(),
                           [](const DrawnObject& o) { return o.space == 1; });
    }

    void PaintContent(platform::Canvas& canvas, platform::Point origin) override {
        const int w = canvas.Width();
        const int hgt = canvas.Height();

        for (const DrawnObject& o : objects) {
            const auto axis = [&](double v, int span, bool percent) {
                return percent ? v * span : v;
            };
            double left = 0.0;
            double top = 0.0;
            double bw = 0.0;
            double bh = 0.0;
            if (o.space == 1) {
                // Screen coordinates: the window is only a viewport, so shift
                // them by its client origin.
                left = o.x - origin.x;
                top = o.y - origin.y;
                bw = o.width;
                bh = o.height;
            } else {
                left = axis(o.x, w, o.xPercent);
                top = axis(o.y, hgt, o.yPercent);
                bw = axis(o.width, w, o.wPercent);
                bh = axis(o.height, hgt, o.hPercent);
            }
            if (bw <= 1.0 || bh <= 1.0) {
                continue;
            }

            double sw = o.hasShapeWidth ? axis(o.shapeWidth, w, o.shapeWidthPercent) : bw;
            double sh = o.hasShapeHeight ? axis(o.shapeHeight, hgt, o.shapeHeightPercent) : bh;
            sw = std::clamp(sw, 0.0, 20000.0);
            sh = std::clamp(sh, 0.0, 20000.0);
            const double shapeLeft = left + (bw - sw) * 0.5;
            const double shapeTop = top + (bh - sh) * 0.5;

            platform::Shape shape;
            shape.kind = ToShapeKind(o.shapeKind);
            shape.box = platform::Box{shapeLeft, shapeTop, sw, sh};
            shape.radius = o.shapeRadius;
            shape.radiusPercent = o.shapeRadiusPercent;
            shape.radiusSet = o.shapeRadiusSet;

            // Arbitrary outline: the stored commands are fractions of the shape
            // box, so scaling is a multiply and every size/scale animation works
            // without touching the outline itself.
            if (shape.kind == platform::ShapeKind::Path && !o.shapePath.empty()) {
                shape.path.reserve(o.shapePath.size());
                for (const platform::PathOp& src : o.shapePath) {
                    platform::PathOp op = src;
                    for (platform::PathPoint& p : op.p) {
                        p.x = shapeLeft + p.x * sw;
                        p.y = shapeTop + p.y * sh;
                    }
                    shape.path.push_back(op);
                }
            }

            // `Round` with an explicit radius is a circle of that radius at the
            // centre, not the whole box: resolve it here so the canvas only has
            // to know ellipses.
            if (static_cast<ObjectShapeKind>(o.shapeKind) == ObjectShapeKind::Round &&
                o.shapeRadiusSet && o.shapeRadius > 0.0001) {
                const double r = o.shapeRadiusPercent
                                     ? o.shapeRadius * std::min(sw, sh)
                                     : o.shapeRadius;
                shape.box = platform::Box{shapeLeft + sw * 0.5 - r,
                                          shapeTop + sh * 0.5 - r, r * 2.0, r * 2.0};
            }

            canvas.Save();
            if (std::fabs(o.degree) > 0.0001) {
                canvas.Rotate(o.degree, left + bw * o.centerX, top + bh * o.centerY);
            }

            // Fill: none / colour / image. The shape may exist without a fill
            // (outline only), which is why fillKind is checked on its own.
            const bool hasShape = shape.kind != platform::ShapeKind::None;
            if (hasShape && o.fillKind == static_cast<int>(FillKind::Image) &&
                !o.imagePath.empty()) {
                canvas.DrawImage(o.imagePath, shape);
            } else if (hasShape && o.fillKind == static_cast<int>(FillKind::Color)) {
                canvas.Fill(shape, ToPaint(o.fillPaint));
            }

            // Border: follows the exact same outline.
            if (hasShape && o.borderKind == static_cast<int>(BorderKind::Line)) {
                const double thick = o.borderThickPercent ? o.borderThick * std::min(sw, sh)
                                                          : o.borderThick;
                platform::StrokeStyle stroke;
                stroke.paint = ToPaint(o.borderPaint);
                stroke.widthPx = std::clamp(thick, 0.5, 200.0);
                stroke.line = ToLineStyle(o.borderLine);
                canvas.Stroke(shape, stroke);
            }

            if (!o.text.empty()) {
                double mt = o.marginPercent ? o.marginTop * bh : o.marginTop;
                double mr = o.marginPercent ? o.marginRight * bw : o.marginRight;
                double mb = o.marginPercent ? o.marginBottom * bh : o.marginBottom;
                double ml = o.marginPercent ? o.marginLeft * bw : o.marginLeft;

                platform::TextStyle style;
                style.family = o.fontFamily.empty() ? L"Segoe UI" : o.fontFamily;
                style.sizePx = o.hasFontSize
                                   ? (o.fontSizePercent ? bh * o.fontSize : o.fontSize)
                                   : 0.0;
                style.autoFit = !o.hasFontSize;
                style.bold = o.fontWeight != 0;
                style.italic = o.italic;
                if (o.textAlign == static_cast<int>(TextAlign::Left)) {
                    style.align = platform::TextAlign::Left;
                } else if (o.textAlign == static_cast<int>(TextAlign::Right)) {
                    style.align = platform::TextAlign::Right;
                } else {
                    style.align = platform::TextAlign::Center;
                }
                style.vertical = o.textDirection == static_cast<int>(TextDirection::Vertical);
                style.marginLeft = ml;
                style.marginTop = mt;
                style.marginRight = mr;
                style.marginBottom = mb;
                style.box = platform::Box{left, top, bw, bh};
                canvas.DrawText(o.text, style, ToPaint(o.textPaint));
            }

            canvas.Restore();
        }
    }
};

WindowPlayer::WindowPlayer() = default;
WindowPlayer::~WindowPlayer() = default;

std::vector<int> StackOrder(const Chart& chart, const std::vector<int>& indices) {
    return ChartSource(&chart).Stack(indices);
}

void WindowPlayer::ApplyZOrder(bool force) {
    if (!source_) {
        return;
    }

    std::vector<int> normal;
    std::vector<int> topmost;
    for (const WindowState& st : wins_) {
        if (!platform::Alive(st.hwnd)) {
            continue;
        }
        (platform::IsTopmost(st.hwnd) ? topmost : normal).push_back(st.index);
    }
    normal = source_->Stack(normal);
    topmost = source_->Stack(topmost);

    std::vector<int> want = normal;
    want.insert(want.end(), topmost.begin(), topmost.end());
    if (!force && want == zApplied_) {
        return;
    }

    auto windowOf = [this](int idx) -> platform::WindowId {
        for (const WindowState& st : wins_) {
            if (st.index == idx) {
                return st.hwnd;
            }
        }
        return platform::kNoWindow;
    };
    // Build the chain from the top down: the highest window goes to the top of
    // its band, and every next one is inserted *behind* the one just placed
    // (the platform call takes the window it should sit below).
    auto chain = [&](const std::vector<int>& list, platform::WindowId first) {
        platform::WindowId prev = platform::kNoWindow;
        for (auto it = list.rbegin(); it != list.rend(); ++it) {
            const platform::WindowId id = windowOf(*it);
            if (id == platform::kNoWindow) {
                continue;
            }
            platform::PlaceBelow(id, prev ? prev : first);
            prev = id;
        }
    };
    chain(normal, keepAbove_);
    chain(topmost, platform::kNoWindow);
    zApplied_ = want;
}

bool WindowPlayer::Start(const Chart* chart, const std::vector<WindowTarget>& targets,
                         double speedScale, platform::WindowId keepAbove) {
    Stop();

    if (!chart || chart->Empty()) {
        return false;
    }

    // Program mode: the text was parsed once by the caller and every frame now
    // evaluates curves, easing and object parameters. Nothing is baked, so a
    // plugin or an animateParameter track is live. There is no event table in
    // this mode -- the score is evaluated directly -- so the cursor binds to
    // nothing.
    source_ = std::make_unique<ChartSource>(chart);
    cursor_.Bind(nullptr);
    paused_ = false;
    pausedMs_ = 0.0;
    duration_ = std::max(chart->durationMs, 0.001);
    loop_ = chart->loop;
    if (!Begin(targets, speedScale, keepAbove)) {
        source_.reset();
        return false;
    }
    return true;
}

bool WindowPlayer::Start(const CompiledChart& chart, const std::vector<WindowTarget>& targets,
                         double speedScale, platform::WindowId keepAbove) {
    Stop();

    if (chart.Empty()) {
        return false;
    }

    // Table mode: lookup plus interpolation, no parsing and no curve evaluation.
    compiledStore_ = chart;
    source_ = std::make_unique<TableSource>(&compiledStore_);
    // Table mode is where the event table lives: the cursor walks it, and the
    // sample rows it steps over are read through source_.
    cursor_.Bind(&compiledStore_);
    paused_ = false;
    pausedMs_ = 0.0;
    duration_ = std::max(compiledStore_.durationMs, 0.001);
    loop_ = compiledStore_.loop;
    if (!Begin(targets, speedScale, keepAbove)) {
        source_.reset();
        return false;
    }
    return true;
}

ChartSample WindowPlayer::SampleAt(double positionMs, int windowIndex) const {
    return source_->Sample(positionMs, windowIndex);
}

std::vector<DrawnObject> WindowPlayer::ObjectsAt(double positionMs, int windowIndex) const {
    return source_->ObjectsAt(positionMs, windowIndex);
}

bool WindowPlayer::HasObjects() const {
    return source_ && source_->HasObjects();
}

namespace {

bool SamePaint(const ColorPaint& p, const ColorPaint& q) {
    if (p.kind != q.kind || p.r != q.r || p.g != q.g || p.b != q.b || p.a != q.a ||
        p.stops.size() != q.stops.size()) {
        return false;
    }
    const auto close = [](double x, double y) { return std::fabs(x - y) <= 1e-6; };
    if (p.kind != ColorKind::Pure &&
        (!close(p.direction, q.direction) || !close(p.controlX, q.controlX) ||
         !close(p.controlY, q.controlY))) {
        return false;
    }
    for (size_t i = 0; i < p.stops.size(); ++i) {
        const ColorStop& s = p.stops[i];
        const ColorStop& t = q.stops[i];
        if (s.r != t.r || s.g != t.g || s.b != t.b || s.a != t.a ||
            !close(s.ratio, t.ratio)) {
            return false;
        }
    }
    return true;
}

bool SamePath(const std::vector<platform::PathOp>& a,
              const std::vector<platform::PathOp>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    for (size_t i = 0; i < a.size(); ++i) {
        const platform::PathOp& p = a[i];
        const platform::PathOp& q = b[i];
        if (p.cmd != q.cmd) {
            return false;
        }
        for (int k = 0; k < 3; ++k) {
            if (p.p[k].x != q.p[k].x || p.p[k].y != q.p[k].y) {
                return false;
            }
        }
    }
    return true;
}

bool SameObjects(const std::vector<DrawnObject>& a, const std::vector<DrawnObject>& b) {
    if (a.size() != b.size()) {
        return false;
    }
    const auto close = [](double x, double y) { return std::fabs(x - y) <= 1e-6; };
    for (size_t i = 0; i < a.size(); ++i) {
        const DrawnObject& p = a[i];
        const DrawnObject& q = b[i];
        if (p.index != q.index || p.xPercent != q.xPercent || p.yPercent != q.yPercent ||
            p.wPercent != q.wPercent || p.hPercent != q.hPercent || p.space != q.space ||
            p.text != q.text || p.shapeKind != q.shapeKind ||
            !SamePath(p.shapePath, q.shapePath) ||
            p.shapeRadiusPercent != q.shapeRadiusPercent ||
            p.shapeRadiusSet != q.shapeRadiusSet ||
            p.hasShapeWidth != q.hasShapeWidth || p.hasShapeHeight != q.hasShapeHeight ||
            p.shapeWidthPercent != q.shapeWidthPercent ||
            p.shapeHeightPercent != q.shapeHeightPercent ||
            p.fillKind != q.fillKind || p.imagePath != q.imagePath ||
            p.borderKind != q.borderKind || p.borderLine != q.borderLine ||
            p.borderThickPercent != q.borderThickPercent ||
            !SamePaint(p.fillPaint, q.fillPaint) ||
            !SamePaint(p.textPaint, q.textPaint) ||
            !SamePaint(p.borderPaint, q.borderPaint) ||
            !close(p.borderThick, q.borderThick) ||
            !close(p.shapeRadius, q.shapeRadius) ||
            !close(p.shapeWidth, q.shapeWidth) || !close(p.shapeHeight, q.shapeHeight) ||
            !close(p.degree, q.degree) ||
            !close(p.x, q.x) || !close(p.y, q.y) ||
            !close(p.width, q.width) || !close(p.height, q.height)) {
            return false;
        }
    }
    return true;
}

} // namespace

void WindowPlayer::ApplyObjects(double positionMs) {
    if (!HasObjects()) {
        return;
    }
    for (WindowState& st : wins_) {
        if (!st.host || !st.stage) {
            continue;
        }
        std::vector<DrawnObject> next = ObjectsAt(positionMs, st.index);
        if (SameObjects(st.host->objects, next)) {
            continue;
        }
        st.host->objects = std::move(next);
        st.stage->Repaint();
    }
}

double WindowPlayer::LayerOf(int windowIndex) const {
    return source_ ? source_->LayerOf(windowIndex) : 0.0;
}

bool WindowPlayer::InitialRect(int windowIndex, platform::Rect& out) const {
    return source_ && source_->InitialRect(windowIndex, out);
}

bool WindowPlayer::Begin(const std::vector<WindowTarget>& targets, double speedScale,
                         platform::WindowId keepAbove) {
    speed_ = std::clamp(speedScale > 0.0 ? speedScale : 1.0, kMinSpeed, kMaxSpeed);
    keepAbove_ = keepAbove;

    wins_.clear();
    zApplied_.clear();

    // Objects that belong to one window at the first frame.
    auto objectsFor = [&](int index) { return ObjectsAt(0.0, index); };

    for (const WindowTarget& t : targets) {
        WindowState st{};
        st.index = t.index;

        if (t.selfHosted) {
            // Player-made window: the chart's createWindow rect is the first frame,
            // so spawn it already at that spot.
            platform::Rect want{};
            if (!InitialRect(t.index, want)) {
                const platform::Rect vs = platform::VirtualScreenRect();
                const int w = 200;
                const int h = 120;
                want.left = (vs.left + vs.right) / 2 - w / 2;
                want.top = (vs.top + vs.bottom) / 2 - h / 2;
                want.right = want.left + w;
                want.bottom = want.top + h;
            }
            auto host = std::make_unique<StageHost>();
            host->owner = this;
            host->index = t.index;
            host->objects = objectsFor(t.index);

            wchar_t title[64] = {0};
            swprintf_s(title, L"WindowsMove #%d", t.index);
            std::unique_ptr<platform::Stage> stage = platform::Stage::Create(
                t.index, want, title, host.get());
            if (!stage) {
                continue;
            }
            stage->Show();
            st.hwnd = stage->Id();
            st.host = std::move(host);
            st.stage = std::move(stage);
        } else if (!platform::Alive(t.hwnd)) {
            continue;   // empty window: the chart may talk about it, nothing answers
        } else {
            st.hwnd = t.hwnd;
        }

        platform::RestoreIfMaximized(st.hwnd);

        const platform::Rect wr = platform::Frame(st.hwnd);
        if (wr.Empty()) {
            continue;
        }
        st.curW = wr.Width();
        st.curH = wr.Height();

        // The chart declares each window's initial state; snap to it before the
        // first frame so a chart starts from a known geometry.
        platform::Rect want{};
        if (InitialRect(t.index, want)) {
            const int w = want.Width();
            const int h = want.Height();
            if (w > 0 && h > 0 &&
                (want.left != wr.left || want.top != wr.top || w != st.curW || h != st.curH)) {
                platform::SetFrame(st.hwnd, want.left, want.top, w, h, false);
                st.curW = w;
                st.curH = h;
            }
        }
        wins_.push_back(std::move(st));
    }

    if (wins_.empty()) {
        return false;
    }

    startSeconds_ = platform::NowSeconds();
    ApplyZOrder(true);
    Apply(0.0);
    return true;
}

void WindowPlayer::Stop() {
    source_.reset();
    cursor_.Bind(nullptr);
    cursorOutcome_ = CursorOutcome{};
    writes_.clear();
    runError_.clear();
    wins_.clear();
    duration_ = 0.0;
    loop_ = false;
    paused_ = false;
    pausedMs_ = 0.0;
    zApplied_.clear();
}

void WindowPlayer::Pause() {
    if (!Active() || paused_) {
        return;
    }
    pausedMs_ = PositionMs();
    paused_ = true;
}

void WindowPlayer::Seek(double ms) {
    if (!Active()) {
        return;
    }
    const double target = std::clamp(ms, 0.0, duration_);
    // A seek is a rebuild, not a fast-forward: the cursor replays what has to be
    // replayed and suppresses what must not happen twice.
    if (!cursor_.Seek(target, cursorOutcome_)) {
        const std::wstring why = cursorOutcome_.text;
        Stop();
        runError_ = why;
        return;
    }
    // The rebuild starts from nothing -- a value written before the seek belongs
    // to a moment the playhead has left -- and then whatever the replay wrote
    // lands on top, exactly as it would have on the way in.
    writes_.clear();
    if (!FoldWrites()) {
        const std::wstring why = runError_;
        Stop();
        runError_ = why;
        return;
    }
    pausedMs_ = target;
    if (!paused_) {
        startSeconds_ = platform::NowSeconds() - (target + AudioOffsetMs()) / speed_ / 1000.0;
    }
    // Draw straight from the rebuilt state. Walking the table again here would
    // drive every span still in progress a second time for the same `nowMs`.
    Draw(target);
}

void WindowPlayer::Resume() {
    if (!Active() || !paused_) {
        return;
    }
    paused_ = false;
    // Re-base the clock on the frozen instant so nothing jumps backwards.
    startSeconds_ = platform::NowSeconds() - (pausedMs_ + AudioOffsetMs()) / speed_ / 1000.0;
    Apply(pausedMs_);
}

void WindowPlayer::SetSpeedScale(double scale) {
    if (scale <= 0.0) {
        return;
    }
    const double next = std::clamp(scale, kMinSpeed, kMaxSpeed);
    if (source_ && next != speed_) {
        // Re-base the clock so the timeline does not jump.
        const double pos = RealPositionMs();
        startSeconds_ = platform::NowSeconds() - (pos + AudioOffsetMs()) / next / 1000.0;
    }
    speed_ = next;
}

double WindowPlayer::AudioOffsetMs() const {
    return source_ ? source_->AudioOffsetMs() : 0.0;
}

double WindowPlayer::RealPositionMs() const {
    if (!source_) {
        return 0.0;
    }
    if (paused_) {
        return pausedMs_;
    }
    const double elapsed = (platform::NowSeconds() - startSeconds_) * 1000.0;
    double pos = elapsed * speed_ - AudioOffsetMs();
    if (pos < 0.0) {
        pos = 0.0;
    }
    if (loop_ && duration_ > 0.0 && pos > duration_) {
        pos = std::fmod(pos - duration_, duration_);
    }
    return pos;
}

double WindowPlayer::PositionMs() const {
    return std::min(RealPositionMs(), duration_);
}

void WindowPlayer::Tick() {
    if (!source_) {
        return;
    }
    if (paused_) {
        return;
    }

    const double elapsed = (platform::NowSeconds() - startSeconds_) * 1000.0;
    double pos = elapsed * speed_ - AudioOffsetMs();

    if (pos < 0.0) {
        Apply(0.0);
        return;
    }

    if (pos >= duration_) {
        if (loop_) {
            startSeconds_ = platform::NowSeconds();
            Apply(0.0);
            return;
        }
        Apply(duration_);
        Stop();
        return;
    }

    Apply(pos);
}

bool WindowPlayer::FoldWrites() {
    for (const NumberEmit& w : cursorOutcome_.emitted) {
        // A handler writes into whatever its event is addressed to. Today only a
        // window is reachable: a statement scoped to a window is, an object has
        // no scope in the language yet. Saying that out loud beats a value that
        // vanishes.
        if (w.targetKind != static_cast<std::uint8_t>(kTargetWindow)) {
            runError_ = L"RUN3006 handler 写的 “" + w.property +
                        L"” 无处可落：这条事件没有对准任何窗口";
            return false;
        }
        if (!WindowPropertyKnown(w.property)) {
            runError_ = L"RUN3006 handler 写了窗口没有的 “" + w.property +
                        L"”；能写的是 x / y / width / height（像素）";
            return false;
        }
        bool replaced = false;
        for (NumberEmit& kept : writes_) {
            if (kept.targetIndex != w.targetIndex) {
                continue;
            }
            if (kept.property.size() != w.property.size()) {
                continue;
            }
            bool same = true;
            for (std::size_t i = 0; i < kept.property.size(); ++i) {
                wchar_t a = kept.property[i];
                wchar_t b = w.property[i];
                if (a >= L'A' && a <= L'Z') a = static_cast<wchar_t>(a + 32);
                if (b >= L'A' && b <= L'Z') b = static_cast<wchar_t>(b + 32);
                if (a != b) {
                    same = false;
                    break;
                }
            }
            if (same) {
                kept.value = w.value;
                replaced = true;
                break;
            }
        }
        if (!replaced) {
            NumberEmit kept = w;
            for (wchar_t& ch : kept.property) {
                if (ch >= L'A' && ch <= L'Z') {
                    ch = static_cast<wchar_t>(ch + 32);
                }
            }
            writes_.push_back(std::move(kept));
        }
    }
    cursorOutcome_.emitted.clear();
    return true;
}

void WindowPlayer::Apply(double positionMs) {
    // The event table decides who wakes up at this instant before anything is
    // drawn: a handler may write a value this very frame is supposed to show.
    if (!cursor_.Advance(positionMs, cursorOutcome_)) {
        const std::wstring why = cursorOutcome_.text;
        Stop();
        runError_ = why;
        return;
    }
    // A step that turned into a rebuild starts from nothing: whatever the
    // previous playhead had written belongs to a stretch of the score that the
    // rebuild either replayed (and wrote again below) or deliberately skipped.
    if (cursorOutcome_.rebuilt) {
        writes_.clear();
    }
    // ...and what it wrote has to be placed before the windows are recomputed,
    // or the frame would show the previous value.
    if (!FoldWrites()) {
        const std::wstring why = runError_;
        Stop();
        runError_ = why;
        return;
    }
    Draw(positionMs);
}

void WindowPlayer::Draw(double positionMs) {
    ApplyZOrder(false);
    // Refresh the object lists first: moving/resizing a window repaints its
    // screen-space objects synchronously, and that paint should use the
    // objects of this frame, not the previous one.
    ApplyObjects(positionMs);
    for (WindowState& st : wins_) {
        if (!platform::Alive(st.hwnd)) {
            continue;
        }
        ApplyTo(st, positionMs);
    }

    // Every bound window is gone: stop asking the host for more frames.
    const bool any = std::any_of(wins_.begin(), wins_.end(),
                                 [](const WindowState& st) {
                                     return platform::Alive(st.hwnd);
                                 });
    if (!any) {
        Stop();
    }
}

void WindowPlayer::ApplyTo(WindowState& st, double positionMs) {
    ChartSample s = SampleAt(positionMs, st.index);
    // What handlers wrote rides on top of the table, the same way a sample row
    // would: the score says where the window ought to be, a handler may overrule
    // a number of it. Values are pixels, because that is the unit a sample row
    // carries once the compiler has resolved it.
    if (!writes_.empty()) {
        ApplyWindowWrites(writes_, st.index, s);
    }
    if (!s.hasPosition && !s.hasSize && !s.hasX && !s.hasY) {
        return;
    }

    const bool hasSize = s.hasSize;
    int w = hasSize ? static_cast<int>(std::lround(s.size.cx)) : st.curW;
    int h = hasSize ? static_cast<int>(std::lround(s.size.cy)) : st.curH;
    if (w <= 0 || h <= 0) {
        const platform::Rect wr = platform::Frame(st.hwnd);
        if (!wr.Empty()) {
            w = wr.Width();
            h = wr.Height();
        }
    }

    int x = 0;
    int y = 0;
    if (s.hasPosition || s.hasX || s.hasY) {
        // animateParameter may drive a single axis, so start from the current
        // centre and override only what the chart actually specified.
        double cx = 0.0;
        double cy = 0.0;
        const platform::Rect wr = platform::Frame(st.hwnd);
        if (!wr.Empty()) {
            cx = (wr.left + wr.right) / 2.0;
            cy = (wr.top + wr.bottom) / 2.0;
        }
        if (s.hasPosition) {
            cx = s.center.x;
            cy = s.center.y;
        }
        if (s.hasX) {
            cx = s.x;
        }
        if (s.hasY) {
            cy = s.y;
        }
        x = static_cast<int>(std::lround(cx - w / 2.0));
        y = static_cast<int>(std::lround(cy - h / 2.0));

        // The compiler keeps sub-pixel centre/size. When both are available,
        // round the four edges directly instead of rounding width and deriving
        // the left edge from it. A held right edge then stays on the same pixel
        // even while the left edge slides.
        if (hasSize && s.hasPosition && s.hasExactCenter && s.hasExactSize) {
            const int left = static_cast<int>(
                std::lround(s.exactCenterX - s.exactSizeW / 2.0));
            const int right = static_cast<int>(
                std::lround(s.exactCenterX + s.exactSizeW / 2.0));
            const int top = static_cast<int>(
                std::lround(s.exactCenterY - s.exactSizeH / 2.0));
            const int bottom = static_cast<int>(
                std::lround(s.exactCenterY + s.exactSizeH / 2.0));
            x = left;
            y = top;
            w = right - left;
            h = bottom - top;
        }
    } else {
        // Size-only moment: keep the current top-left corner.
        const platform::Rect wr = platform::Frame(st.hwnd);
        if (!wr.Empty()) {
            x = wr.left;
            y = wr.top;
        }
    }

    TraceFrame(positionMs, st.index, x, y, hasSize ? w : st.curW, hasSize ? h : st.curH,
               hasSize);

    // Skip redundant moves: during holds and before the first keyframe the
    // rect does not change, and every resize costs a cross-thread wait.
    if (st.hasApplied && x == st.lastX && y == st.lastY && hasSize == st.lastSized &&
        (!hasSize || (w == st.lastW && h == st.lastH))) {
        return;
    }

    if (hasSize) {
        platform::SetFrame(st.hwnd, x, y, w, h, false);
    } else {
        platform::SetPosition(st.hwnd, x, y, false);
    }

    // Screen-space objects do not travel with the window: their position in
    // the client area changes whenever the window moves or resizes, so the
    // cached picture must be repainted. Without this the window carried its
    // old content along and the object only appeared on the next resize.
    if (st.host && st.stage && st.host->RepaintsOnMove()) {
        st.stage->RepaintNow();
    }

    st.hasApplied = true;
    st.lastX = x;
    st.lastY = y;
    st.lastW = w;
    st.lastH = h;
    st.lastSized = hasSize;

    if (hasSize) {
        st.curW = w;
        st.curH = h;
    }
}

} // namespace wmove