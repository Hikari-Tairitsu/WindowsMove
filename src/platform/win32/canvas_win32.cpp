// GDI+ backend for platform/canvas.h.
//
// Everything device-specific about painting lives here: shape paths, gradient
// brushes, the surrounded-colour wheel, image decoding and cache, font lookup,
// text measuring. The player only hands over boxes and paints.

#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <windows.h>
#include <gdiplus.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <map>
#include <memory>
#include <string>
#include <vector>

#include "platform/canvas.h"
#include "platform/win32/canvas_win32.h"

namespace wmove {
namespace platform {
namespace {

namespace gdip = Gdiplus;

bool EnsureGdiplus() {
    static const bool ready = [] {
        gdip::GdiplusStartupInput input;
        ULONG_PTR token = 0;
        return gdip::GdiplusStartup(&token, &input, nullptr) == gdip::Ok;
    }();
    return ready;
}

gdip::Color ToGdi(const Rgba& c) {
    return gdip::Color(c.a, c.r, c.g, c.b);
}

gdip::RectF ToRect(const Box& b) {
    return gdip::RectF(static_cast<gdip::REAL>(b.x), static_cast<gdip::REAL>(b.y),
                       static_cast<gdip::REAL>(b.w), static_cast<gdip::REAL>(b.h));
}

// One path for fill and border, so a border always sits on the painted outline.
void BuildShapePath(const Shape& shape, gdip::GraphicsPath& path) {
    const gdip::RectF box = ToRect(shape.box);
    const float shorter = std::min(box.Width, box.Height);
    switch (shape.kind) {
    case ShapeKind::Path: {
        // Ops arrive in pixels; a subpath starts at Move and is closed by Close.
        gdip::PointF current(0.0f, 0.0f);
        bool open = false;
        for (const PathOp& op : shape.path) {
            const gdip::PointF p0(static_cast<gdip::REAL>(op.p[0].x),
                                  static_cast<gdip::REAL>(op.p[0].y));
            const gdip::PointF p1(static_cast<gdip::REAL>(op.p[1].x),
                                  static_cast<gdip::REAL>(op.p[1].y));
            const gdip::PointF p2(static_cast<gdip::REAL>(op.p[2].x),
                                  static_cast<gdip::REAL>(op.p[2].y));
            switch (op.cmd) {
            case PathCmd::Move:
                if (open) {
                    path.CloseFigure();
                }
                path.StartFigure();
                current = p0;
                open = true;
                break;
            case PathCmd::Line:
                if (!open) {
                    path.StartFigure();
                    open = true;
                }
                path.AddLine(current, p0);
                current = p0;
                break;
            case PathCmd::Quad:
                if (!open) {
                    path.StartFigure();
                    open = true;
                }
                path.AddBezier(current, p0, p1, p1);
                current = p1;
                break;
            case PathCmd::Cubic:
                if (!open) {
                    path.StartFigure();
                    open = true;
                }
                path.AddBezier(current, p0, p1, p2);
                current = p2;
                break;
            case PathCmd::Close:
                if (open) {
                    path.CloseFigure();
                    open = false;
                }
                break;
            }
        }
        if (open) {
            path.CloseFigure();
        }
        break;
    }
    case ShapeKind::Rectangle:
        path.AddRectangle(box);
        break;
    case ShapeKind::Ellipse:
        path.AddEllipse(box);
        break;
    case ShapeKind::Rounded: {
        double radius = shape.radius;
        float r = shape.radiusPercent ? static_cast<float>(radius) * shorter
                                      : static_cast<float>(radius);
        r = std::clamp<float>(r, 0.0f, shorter * 0.5f);
        if (!shape.radiusSet || r <= 0.5f) {
            path.AddRectangle(box);
            break;
        }
        const float d = r * 2.0f;
        path.AddArc(box.X, box.Y, d, d, 180.0f, 90.0f);
        path.AddArc(box.X + box.Width - d, box.Y, d, d, 270.0f, 90.0f);
        path.AddArc(box.X + box.Width - d, box.Y + box.Height - d, d, d, 0.0f, 90.0f);
        path.AddArc(box.X, box.Y + box.Height - d, d, d, 90.0f, 90.0f);
        if (path.GetLastStatus() == gdip::Ok) {
            path.CloseFigure();
        }
        break;
    }
    case ShapeKind::None:
    default:
        break;
    }
}

std::unique_ptr<gdip::Brush> MakePaintBrush(const Paint& p, const gdip::RectF& box) {
    if (p.stops.size() < 2 ||
        (p.kind != PaintKind::Linear && p.kind != PaintKind::Radial)) {
        return std::make_unique<gdip::SolidBrush>(ToGdi(p.color));
    }
    std::vector<gdip::Color> colors;
    std::vector<gdip::REAL> positions;
    colors.reserve(p.stops.size());
    positions.reserve(p.stops.size());
    for (const GradStop& s : p.stops) {
        colors.emplace_back(s.color.a, s.color.r, s.color.g, s.color.b);
        positions.push_back(static_cast<gdip::REAL>(s.ratio));
    }
    if (p.kind == PaintKind::Linear) {
        // 用矩形 + 角度的构造：渐变刚好铺满 shape box，斜向也不会出现平铺接缝。
        // isAngleScalable = TRUE，角度按实际宽高比算，45° 才是真的 45°。
        auto* brush = new gdip::LinearGradientBrush(
            box, colors.front(), colors.back(),
            static_cast<gdip::REAL>(p.directionDeg), TRUE);
        brush->SetInterpolationColors(colors.data(), positions.data(),
                                      static_cast<int>(colors.size()));
        brush->SetWrapMode(gdip::WrapModeClamp);
        return std::unique_ptr<gdip::Brush>(brush);
    }
    // Radial: an ellipse path with the interpolation along the rays. GDI+ puts
    // ratio 1 at the centre and 0 at the edge, while the chart's first stop
    // belongs at the control point, so colours and positions are both flipped.
    std::vector<gdip::Color> radialColors(colors.rbegin(), colors.rend());
    std::vector<gdip::REAL> radialPositions;
    radialPositions.reserve(positions.size());
    for (const gdip::REAL r : positions) {
        radialPositions.push_back(1.0f - r);
    }
    std::reverse(radialPositions.begin(), radialPositions.end());
    gdip::GraphicsPath path;
    path.AddEllipse(box);
    auto* brush = new gdip::PathGradientBrush(&path);
    brush->SetCenterPoint(gdip::PointF(
        box.X + box.Width * static_cast<float>(p.centerX),
        box.Y + box.Height * static_cast<float>(p.centerY)));
    brush->SetCenterColor(colors.front());
    brush->SetInterpolationColors(radialColors.data(), radialPositions.data(),
                                  static_cast<int>(radialColors.size()));
    return std::unique_ptr<gdip::Brush>(brush);
}

Rgba StopAt(const Paint& p, double t) {
    if (p.stops.empty()) {
        return p.color;
    }
    if (t <= p.stops.front().ratio) {
        return p.stops.front().color;
    }
    if (t >= p.stops.back().ratio) {
        return p.stops.back().color;
    }
    for (size_t i = 1; i < p.stops.size(); ++i) {
        const GradStop& b = p.stops[i];
        if (t > b.ratio) {
            continue;
        }
        const GradStop& a = p.stops[i - 1];
        const double span = b.ratio - a.ratio;
        const double u = span > 1e-9 ? (t - a.ratio) / span : 0.0;
        const auto lerp = [u](uint8_t x, uint8_t y) {
            return static_cast<uint8_t>(std::lround(x + (y - x) * u));
        };
        Rgba out;
        out.r = lerp(a.color.r, b.color.r);
        out.g = lerp(a.color.g, b.color.g);
        out.b = lerp(a.color.b, b.color.b);
        out.a = lerp(a.color.a, b.color.a);
        return out;
    }
    return p.stops.back().color;
}

void FillSurround(gdip::Graphics& graphics, const Box& box, const Paint& p,
                  const gdip::GraphicsPath& clipPath) {
    const int segments = 180;
    const gdip::GraphicsState state = graphics.Save();
    graphics.SetClip(&clipPath, gdip::CombineModeIntersect);
    for (int i = 0; i < segments; ++i) {
        const double t0 = static_cast<double>(i) / segments;
        const Rgba c = StopAt(p, t0);
        gdip::SolidBrush brush(ToGdi(c));
        gdip::GraphicsPath wedge;
        wedge.AddPie(static_cast<gdip::REAL>(box.x), static_cast<gdip::REAL>(box.y),
                     static_cast<gdip::REAL>(box.w), static_cast<gdip::REAL>(box.h),
                     static_cast<float>(t0 * 360.0),
                     static_cast<float>(360.0 / segments + 1.0));
        graphics.FillPath(&brush, &wedge);
    }
    graphics.Restore(state);
}

std::shared_ptr<gdip::Image> LoadImageCached(const std::wstring& path) {
    static std::map<std::wstring, std::shared_ptr<gdip::Image>> cache;
    static std::map<std::wstring, bool> warned;
    auto it = cache.find(path);
    if (it != cache.end()) {
        return it->second;
    }
    gdip::Image* raw = gdip::Image::FromFile(path.c_str());
    std::shared_ptr<gdip::Image> image;
    if (raw == nullptr || raw->GetLastStatus() != gdip::Ok) {
        delete raw;
        if (warned.find(path) == warned.end()) {
            warned[path] = true;
            std::fwprintf(stderr, L"[WARN] 图片不存在: %ls\n", path.c_str());
        }
        cache[path] = nullptr;
        return nullptr;
    }
    image.reset(raw);
    cache[path] = image;
    return image;
}

class GdiCanvas final : public Canvas {
public:
    GdiCanvas(HDC dc, int width, int height)
        : graphics_(dc), width_(width), height_(height) {
        graphics_.SetSmoothingMode(gdip::SmoothingModeAntiAlias);
        graphics_.SetTextRenderingHint(gdip::TextRenderingHintAntiAlias);
        graphics_.SetPixelOffsetMode(gdip::PixelOffsetModeHalf);
        graphics_.SetClip(gdip::Rect(0, 0, width, height));
    }

    int Width() const override { return width_; }
    int Height() const override { return height_; }

    void Save() override { states_.push_back(graphics_.Save()); }

    void Restore() override {
        if (states_.empty()) {
            return;
        }
        graphics_.Restore(states_.back());
        states_.pop_back();
    }

    void Rotate(double degrees, double pivotX, double pivotY) override {
        if (std::fabs(degrees) <= 0.0001) {
            return;
        }
        const float cx = static_cast<float>(pivotX);
        const float cy = static_cast<float>(pivotY);
        graphics_.TranslateTransform(cx, cy);
        graphics_.RotateTransform(static_cast<float>(degrees));
        graphics_.TranslateTransform(-cx, -cy);
    }

    void Fill(const Shape& shape, const Paint& paint) override {
        if (shape.kind == ShapeKind::None || shape.box.w <= 0.0 || shape.box.h <= 0.0) {
            return;
        }
        gdip::GraphicsPath path;
        BuildShapePath(shape, path);
        const gdip::RectF box = ToRect(shape.box);
        if (paint.kind == PaintKind::Surround && !paint.stops.empty()) {
            FillSurround(graphics_, shape.box, paint, path);
            return;
        }
        std::unique_ptr<gdip::Brush> brush = MakePaintBrush(paint, box);
        graphics_.FillPath(brush.get(), &path);
    }

    void Stroke(const Shape& shape, const StrokeStyle& stroke) override {
        if (shape.kind == ShapeKind::None || shape.box.w <= 0.0 || shape.box.h <= 0.0) {
            return;
        }
        gdip::GraphicsPath path;
        BuildShapePath(shape, path);
        gdip::Pen pen(ToGdi(stroke.paint.color),
                      static_cast<gdip::REAL>(std::clamp(stroke.widthPx, 0.5, 200.0)));
        switch (stroke.line) {
        case LineStyle::Dashed: pen.SetDashStyle(gdip::DashStyleDash); break;
        case LineStyle::Dotted: pen.SetDashStyle(gdip::DashStyleDot); break;
        case LineStyle::DashDot: pen.SetDashStyle(gdip::DashStyleDashDot); break;
        case LineStyle::DashDotDot: pen.SetDashStyle(gdip::DashStyleDashDotDot); break;
        default: pen.SetDashStyle(gdip::DashStyleSolid); break;
        }
        pen.SetLineJoin(gdip::LineJoinRound);
        graphics_.DrawPath(&pen, &path);
    }

    void DrawImage(const std::wstring& path, const Shape& clip) override {
        if (path.empty() || clip.box.w <= 0.0 || clip.box.h <= 0.0) {
            return;
        }
        std::shared_ptr<gdip::Image> image = LoadImageCached(path);
        if (!image) {
            return;
        }
        gdip::GraphicsPath shapePath;
        BuildShapePath(clip, shapePath);
        const gdip::GraphicsState state = graphics_.Save();
        graphics_.SetClip(&shapePath, gdip::CombineModeIntersect);
        graphics_.DrawImage(image.get(), ToRect(clip.box));
        graphics_.Restore(state);
    }

    void DrawText(const std::wstring& text, const TextStyle& style,
                  const Paint& paint) override {
        if (text.empty()) {
            return;
        }
        const gdip::RectF box = ToRect(style.box);
        if (box.Width < 1.0f || box.Height < 1.0f) {
            return;
        }

        std::wstring familyName = style.family.empty() ? L"Segoe UI" : style.family;
        auto family = std::make_unique<gdip::FontFamily>(familyName.c_str());
        if (family->GetLastStatus() != gdip::Ok) {
            family = std::make_unique<gdip::FontFamily>(L"Segoe UI");
        }

        float size = style.sizePx > 0.0 ? static_cast<float>(style.sizePx)
                                        : box.Height * 0.72f;
        size = std::clamp(size, 6.0f, 800.0f);

        const gdip::FontStyle fontStyle = static_cast<gdip::FontStyle>(
            (style.bold ? gdip::FontStyleBold : gdip::FontStyleRegular) |
            (style.italic ? gdip::FontStyleItalic : 0));

        gdip::StringFormat format;
        if (style.align == TextAlign::Left) {
            format.SetAlignment(gdip::StringAlignmentNear);
        } else if (style.align == TextAlign::Right) {
            format.SetAlignment(gdip::StringAlignmentFar);
        } else {
            format.SetAlignment(gdip::StringAlignmentCenter);
        }
        format.SetLineAlignment(gdip::StringAlignmentCenter);
        uint32_t flags = gdip::StringFormatFlagsNoWrap | gdip::StringFormatFlagsNoClip;
        if (style.vertical) {
            flags |= gdip::StringFormatFlagsDirectionVertical;
        }
        format.SetFormatFlags(flags);
        format.SetTrimming(gdip::StringTrimmingEllipsisCharacter);

        const gdip::RectF textBox(
            static_cast<gdip::REAL>(box.X + style.marginLeft),
            static_cast<gdip::REAL>(box.Y + style.marginTop),
            static_cast<gdip::REAL>(std::max(1.0, box.Width - style.marginLeft -
                                                      style.marginRight)),
            static_cast<gdip::REAL>(std::max(1.0, box.Height - style.marginTop -
                                                      style.marginBottom)));

        if (style.autoFit && style.sizePx <= 0.0) {
            gdip::Font probe(family.get(), size, gdip::FontStyleRegular, gdip::UnitPixel);
            gdip::StringFormat measureFormat;
            measureFormat.SetFormatFlags(gdip::StringFormatFlagsNoWrap);
            gdip::RectF measured;
            graphics_.MeasureString(text.c_str(), -1, &probe, gdip::PointF(0.0f, 0.0f),
                                    &measureFormat, &measured);
            if (measured.Width > textBox.Width && measured.Width > 0.0f && size > 6.0f) {
                size = std::max(6.0f, size * 0.96f * textBox.Width / measured.Width);
            }
        }

        gdip::Font font(family.get(), size, fontStyle, gdip::UnitPixel);
        if (paint.kind == PaintKind::Linear && paint.stops.size() >= 2) {
            auto brush = MakePaintBrush(paint, textBox);
            graphics_.DrawString(text.c_str(), -1, &font, textBox, &format, brush.get());
        } else {
            gdip::SolidBrush brush(ToGdi(paint.color));
            graphics_.DrawString(text.c_str(), -1, &font, textBox, &format, &brush);
        }
    }

private:
    gdip::Graphics graphics_;
    int           width_ = 0;
    int           height_ = 0;
    std::vector<gdip::GraphicsState> states_;
};

} // namespace

std::unique_ptr<Canvas> WrapDc(void* nativeDc, int width, int height) {
    if (nativeDc == nullptr || width <= 0 || height <= 0 || !EnsureGdiplus()) {
        return nullptr;
    }
    return std::make_unique<GdiCanvas>(static_cast<HDC>(nativeDc), width, height);
}

} // namespace platform
} // namespace wmove