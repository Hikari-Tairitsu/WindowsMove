#ifndef _WIN32_WINNT
#define _WIN32_WINNT 0x0A00
#endif

#include "player.h"

#include "move_window.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <iterator>
#include <map>
#include <memory>
#include <utility>

#include <gdiplus.h>

namespace wmove {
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

constexpr double kMinSpeed = 0.1;
constexpr double kMaxSpeed = 10.0;
constexpr wchar_t kStageClass[] = L"WindowsMoveStage";

// What a stage window paints: its chart index, the objects currently on it, and
// a cached background bitmap (the gradient is per-pixel work, far too heavy to
// rebuild at 60 Hz just because an object moved).
// Owned by the window itself (created in WM_CREATE, freed in WM_NCDESTROY).
struct StageContent {
    int index = 0;
    HWND hwnd = nullptr;   // its own window, for screen -> client mapping
    std::vector<DrawnObject> objects;
    HBITMAP bg = nullptr;
    int bgW = 0;
    int bgH = 0;
};

// The self-hosted windows are stages: no title bar, no chrome. Flat grey
// rectangles with a number looked too dead in a four-window chart, so each
// stage now gets a vertical gradient, a per-index accent colour, corner
// brackets and an oversized index number with a soft shadow underneath.
COLORREF Mix(COLORREF a, COLORREF b, double t) {
    t = std::clamp(t, 0.0, 1.0);
    const auto ch = [&](int x, int y) {
        return static_cast<int>(std::lround(x + (y - x) * t));
    };
    return RGB(ch(GetRValue(a), GetRValue(b)), ch(GetGValue(a), GetGValue(b)),
               ch(GetBValue(a), GetBValue(b)));
}

// One accent per chart index so #0 #1 #2 stay recognisable at a glance.
COLORREF AccentFor(int index) {
    static const COLORREF palette[] = {
        RGB(0, 214, 255),   // cyan
        RGB(255, 92, 158),  // pink
        RGB(255, 176, 64),  // amber
        RGB(96, 220, 148),  // mint
        RGB(158, 132, 255), // violet
        RGB(255, 110, 96),  // coral
        RGB(96, 168, 255),  // azure
        RGB(214, 224, 110), // lime
    };
    const int n = static_cast<int>(std::size(palette));
    const int i = ((index % n) + n) % n;
    return palette[i];
}

void FillVGradient(HDC dc, const RECT& rc, COLORREF top, COLORREF bottom) {
    const int h = rc.bottom - rc.top;
    for (int y = 0; y < h; ++y) {
        COLORREF c = Mix(top, bottom, h > 1 ? static_cast<double>(y) / (h - 1) : 0.0);
        HBRUSH brush = CreateSolidBrush(c);
        RECT line{rc.left, rc.top + y, rc.right, rc.top + y + 1};
        FillRect(dc, &line, brush);
        DeleteObject(brush);
    }
}

gdip::Color ToGdi(const ColorPaint& p) {
    return gdip::Color(p.a, p.r, p.g, p.b);
}

// Shape geometry used by both fill and border. Keeping one path for the two
// guarantees a border sits exactly on the painted outline.
void BuildShapePath(ObjectShapeKind kind, const gdip::RectF& box, double radius,
                    bool radiusPercent, bool radiusSet, gdip::GraphicsPath& path) {
    const float shorter = std::min(box.Width, box.Height);
    switch (kind) {
    case ObjectShapeKind::Rectangle:
        path.AddRectangle(box);
        break;
    case ObjectShapeKind::Round: {
        if (radiusSet && radius > 0.0001) {
            float r = radiusPercent ? static_cast<float>(radius) * shorter
                                    : static_cast<float>(radius);
            r = std::clamp<float>(r, 0.0f, shorter * 0.5f);
            path.AddEllipse(gdip::RectF(box.X + box.Width * 0.5f - r,
                                        box.Y + box.Height * 0.5f - r,
                                        r * 2.0f, r * 2.0f));
        } else {
            path.AddEllipse(box);
        }
        break;
    }
    case ObjectShapeKind::Rounded: {
        float r = radiusPercent ? static_cast<float>(radius) * shorter
                                : static_cast<float>(radius);
        r = std::clamp<float>(r, 0.0f, shorter * 0.5f);
        if (r <= 0.5f) {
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
    default:
        break;
    }
}

std::unique_ptr<gdip::Brush> MakePaintBrush(const ColorPaint& p,
                                            const gdip::RectF& box) {
    if (p.stops.size() < 2 ||
        (p.kind != ColorKind::Linear && p.kind != ColorKind::Radial)) {
        return std::make_unique<gdip::SolidBrush>(ToGdi(p));
    }
    std::vector<gdip::Color> colors;
    std::vector<gdip::REAL> positions;
    colors.reserve(p.stops.size());
    positions.reserve(p.stops.size());
    for (const ColorStop& s : p.stops) {
        colors.emplace_back(s.a, s.r, s.g, s.b);
        positions.push_back(static_cast<gdip::REAL>(s.ratio));
    }
    if (p.kind == ColorKind::Linear) {
        // 用矩形 + 角度的构造：渐变刚好铺满 shapeBox，斜向也不会出现平铺接缝。
        // isAngleScalable = TRUE，这样角度按实际宽高比算，45° 才是真的 45°。
        gdip::LinearGradientBrush* brush = new gdip::LinearGradientBrush(
            box, colors.front(), colors.back(),
            static_cast<gdip::REAL>(p.direction), TRUE);
        brush->SetInterpolationColors(colors.data(), positions.data(),
                                      static_cast<int>(colors.size()));
        // 默认是 Tile：超出矩形会镜像重复，最后再夹一次，双保险。
        brush->SetWrapMode(gdip::WrapModeClamp);
        return std::unique_ptr<gdip::Brush>(brush);
    }
    // Radial: an ellipse path with the interpolation along the rays.
    // GDI+ 的 PathGradientBrush 把比例 1 放在中心、0 放在边界，
    // 而 colorGroup 的第一个节点应该落在 controlPoint 上，
    // 所以把颜色和位置一起倒过来（位置保持递增）。
    std::vector<gdip::Color> radialColors(colors.rbegin(), colors.rend());
    std::vector<gdip::REAL> radialPositions;
    radialPositions.reserve(positions.size());
    for (const gdip::REAL r : positions) {
        radialPositions.push_back(1.0f - r);
    }
    std::reverse(radialPositions.begin(), radialPositions.end());
    gdip::GraphicsPath path;
    path.AddEllipse(box);
    gdip::PathGradientBrush* brush = new gdip::PathGradientBrush(&path);
    brush->SetCenterPoint(gdip::PointF(
        box.X + box.Width * static_cast<float>(p.controlX),
        box.Y + box.Height * static_cast<float>(p.controlY)));
    brush->SetCenterColor(colors.front());
    brush->SetInterpolationColors(radialColors.data(), radialPositions.data(),
                                  static_cast<int>(radialColors.size()));
    return std::unique_ptr<gdip::Brush>(brush);
}

ColorStop StopAt(const ColorPaint& p, double t) {
    if (p.stops.empty()) {
        ColorStop s;
        s.r = p.r;
        s.g = p.g;
        s.b = p.b;
        s.a = p.a;
        return s;
    }
    if (t <= p.stops.front().ratio) {
        return p.stops.front();
    }
    if (t >= p.stops.back().ratio) {
        return p.stops.back();
    }
    for (size_t i = 1; i < p.stops.size(); ++i) {
        const ColorStop& b = p.stops[i];
        if (t > b.ratio) {
            continue;
        }
        const ColorStop& a = p.stops[i - 1];
        const double span = b.ratio - a.ratio;
        const double u = span > 1e-9 ? (t - a.ratio) / span : 0.0;
        ColorStop s;
        s.r = static_cast<uint8_t>(std::lround(a.r + (b.r - a.r) * u));
        s.g = static_cast<uint8_t>(std::lround(a.g + (b.g - a.g) * u));
        s.b = static_cast<uint8_t>(std::lround(a.b + (b.b - a.b) * u));
        s.a = static_cast<uint8_t>(std::lround(a.a + (b.a - a.a) * u));
        return s;
    }
    return p.stops.back();
}

void FillSurround(gdip::Graphics& graphics, const gdip::RectF& box,
                  const ColorPaint& p, const gdip::GraphicsPath& clipPath) {
    const int segments = 180;
    gdip::GraphicsState state = graphics.Save();
    graphics.SetClip(&clipPath, gdip::CombineModeIntersect);
    for (int i = 0; i < segments; ++i) {
        const double t0 = static_cast<double>(i) / segments;
        const ColorStop s = StopAt(p, t0);
        gdip::SolidBrush brush(gdip::Color(s.a, s.r, s.g, s.b));
        gdip::GraphicsPath wedge;
        wedge.AddPie(box.X, box.Y, box.Width, box.Height,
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

void DrawStageObjects(HDC dc, const StageContent& content, const RECT& rc) {
    if (!EnsureGdiplus()) {
        return;
    }
    const int w = rc.right - rc.left;
    const int hgt = rc.bottom - rc.top;
    // Objects in an explicit coordinate system are already in screen pixels;
    // the window is just a viewport, so shift them by its client origin.
    POINT origin{0, 0};
    if (content.hwnd != nullptr) {
        ClientToScreen(content.hwnd, &origin);
    }

    gdip::Graphics graphics(dc);
    graphics.SetSmoothingMode(gdip::SmoothingModeAntiAlias);
    graphics.SetTextRenderingHint(gdip::TextRenderingHintAntiAlias);
    graphics.SetPixelOffsetMode(gdip::PixelOffsetModeHalf);
    graphics.SetClip(gdip::Rect(0, 0, w, hgt));

    for (const DrawnObject& o : content.objects) {
        const auto axis = [&](double v, int span, bool percent) {
            return static_cast<double>(percent ? v * span : v);
        };
        double left = 0.0;
        double top = 0.0;
        double bw = 0.0;
        double bh = 0.0;
        if (o.space == 1) {
            left = static_cast<double>(rc.left) + o.x - origin.x;
            top = static_cast<double>(rc.top) + o.y - origin.y;
            bw = o.width;
            bh = o.height;
        } else {
            left = static_cast<double>(rc.left) + axis(o.x, w, o.xPercent);
            top = static_cast<double>(rc.top) + axis(o.y, hgt, o.yPercent);
            bw = axis(o.width, w, o.wPercent);
            bh = axis(o.height, hgt, o.hPercent);
        }
        if (bw <= 1.0 || bh <= 1.0) {
            continue;
        }
        const bool grouped = o.fillKind >= 0;
        if (!grouped && o.colorA <= 0.0001) {
            continue;
        }

        const int alpha = static_cast<int>(
            std::lround(std::clamp(o.colorA, 0.0, 1.0) * 255.0));
        const gdip::SolidBrush legacyBrush(gdip::Color(
            static_cast<BYTE>(alpha), static_cast<BYTE>(o.colorR),
            static_cast<BYTE>(o.colorG), static_cast<BYTE>(o.colorB)));
        const int textAlpha =
            static_cast<int>(std::lround(std::clamp(o.textA, 0.0, 1.0) * 255.0));
        const gdip::SolidBrush legacyTextBrush(gdip::Color(
            static_cast<BYTE>(textAlpha), static_cast<BYTE>(o.textR),
            static_cast<BYTE>(o.textG), static_cast<BYTE>(o.textB)));
        const gdip::RectF box(static_cast<float>(left), static_cast<float>(top),
                              static_cast<float>(bw), static_cast<float>(bh));
        double sw = o.hasShapeWidth ? axis(o.shapeWidth, w, o.shapeWidthPercent) : bw;
        double sh = o.hasShapeHeight ? axis(o.shapeHeight, hgt, o.shapeHeightPercent) : bh;
        sw = std::clamp(sw, 0.0, 20000.0);
        sh = std::clamp(sh, 0.0, 20000.0);
        const gdip::RectF shapeBox(
            static_cast<float>(left + (bw - sw) * 0.5),
            static_cast<float>(top + (bh - sh) * 0.5),
            static_cast<float>(sw), static_cast<float>(sh));

        gdip::GraphicsPath shapePath;
        BuildShapePath(static_cast<ObjectShapeKind>(o.shapeKind), shapeBox,
                       o.shapeRadius, o.shapeRadiusPercent, o.shapeRadiusSet,
                       shapePath);

        const gdip::GraphicsState state = graphics.Save();
        if (std::fabs(o.degree) > 0.0001) {
            const float cx = static_cast<float>(left + bw * o.centerX);
            const float cy = static_cast<float>(top + bh * o.centerY);
            graphics.TranslateTransform(cx, cy);
            graphics.RotateTransform(static_cast<float>(o.degree));
            graphics.TranslateTransform(-cx, -cy);
        }

        // Fill: the grouped model distinguishes none / colour / image, while
        // the legacy model derives it from shapeKind + colorA.
        bool needFill = (o.shapeKind != static_cast<int>(ObjectShapeKind::None));
        if (grouped && o.fillKind == static_cast<int>(FillKind::None)) {
            needFill = false;
        }
        if (needFill) {
            if (grouped && o.fillKind == static_cast<int>(FillKind::Image) &&
                !o.imagePath.empty()) {
                std::shared_ptr<gdip::Image> image = LoadImageCached(o.imagePath);
                if (image) {
                    gdip::GraphicsState imageState = graphics.Save();
                    graphics.SetClip(&shapePath, gdip::CombineModeIntersect);
                    graphics.DrawImage(image.get(), shapeBox);
                    graphics.Restore(imageState);
                }
            } else if (grouped && o.fillKind == static_cast<int>(FillKind::Color)) {
                if (o.fillPaint.kind == ColorKind::Surround && !o.fillPaint.stops.empty()) {
                    FillSurround(graphics, shapeBox, o.fillPaint, shapePath);
                } else {
                    std::unique_ptr<gdip::Brush> brush =
                        MakePaintBrush(o.fillPaint, shapeBox);
                    graphics.FillPath(brush.get(), &shapePath);
                }
            } else if (!grouped) {
                graphics.FillPath(&legacyBrush, &shapePath);
            }
        }

        // Border: follows the exact same outline.
        if (o.borderKind == static_cast<int>(BorderKind::Line) && o.shapeKind != 0) {
            double thick = o.borderThickPercent ? o.borderThick * std::min(sw, sh)
                                                : o.borderThick;
            thick = std::clamp(thick, 0.5, 200.0);
            gdip::Pen pen(ToGdi(o.borderPaint), static_cast<gdip::REAL>(thick));
            switch (static_cast<BorderLine>(o.borderLine)) {
            case BorderLine::Dashed: pen.SetDashStyle(gdip::DashStyleDash); break;
            case BorderLine::Dotted: pen.SetDashStyle(gdip::DashStyleDot); break;
            case BorderLine::DashDot: pen.SetDashStyle(gdip::DashStyleDashDot); break;
            case BorderLine::DashDotDot: pen.SetDashStyle(gdip::DashStyleDashDotDot); break;
            default: pen.SetDashStyle(gdip::DashStyleSolid); break;
            }
            pen.SetLineJoin(gdip::LineJoinRound);
            graphics.DrawPath(&pen, &shapePath);
        }

        if (!o.text.empty()) {
            std::wstring familyName = o.fontFamily.empty() ? L"Segoe UI" : o.fontFamily;
            std::unique_ptr<gdip::FontFamily> family(
                new gdip::FontFamily(familyName.c_str()));
            if (family->GetLastStatus() != gdip::Ok) {
                family.reset(new gdip::FontFamily(L"Segoe UI"));
            }
            float size = o.hasFontSize
                             ? static_cast<float>(o.fontSizePercent ? bh * o.fontSize
                                                                    : o.fontSize)
                             : static_cast<float>(bh * 0.72);
            size = std::clamp(size, 6.0f, 800.0f);
            const gdip::FontStyle style = static_cast<gdip::FontStyle>(
                (o.fontWeight != 0 ? gdip::FontStyleBold : gdip::FontStyleRegular) |
                (o.italic ? gdip::FontStyleItalic : 0));
            gdip::StringFormat format;
            if (o.textAlign == static_cast<int>(TextAlign::Left)) {
                format.SetAlignment(gdip::StringAlignmentNear);
            } else if (o.textAlign == static_cast<int>(TextAlign::Right)) {
                format.SetAlignment(gdip::StringAlignmentFar);
            } else {
                format.SetAlignment(gdip::StringAlignmentCenter);
            }
            format.SetLineAlignment(gdip::StringAlignmentCenter);
            uint32_t flags = gdip::StringFormatFlagsNoWrap |
                             gdip::StringFormatFlagsNoClip;
            if (o.textDirection == static_cast<int>(TextDirection::Vertical)) {
                flags |= gdip::StringFormatFlagsDirectionVertical;
            }
            format.SetFormatFlags(flags);
            format.SetTrimming(gdip::StringTrimmingEllipsisCharacter);

            double mt = o.marginPercent ? o.marginTop * bh : o.marginTop;
            double mr = o.marginPercent ? o.marginRight * bw : o.marginRight;
            double mb = o.marginPercent ? o.marginBottom * bh : o.marginBottom;
            double ml = o.marginPercent ? o.marginLeft * bw : o.marginLeft;
            gdip::RectF textBox(
                static_cast<float>(left + ml), static_cast<float>(top + mt),
                static_cast<float>(std::max(1.0, bw - ml - mr)),
                static_cast<float>(std::max(1.0, bh - mt - mb)));

            if (!o.hasFontSize) {
                gdip::Font probe(family.get(), size, gdip::FontStyleRegular, gdip::UnitPixel);
                gdip::StringFormat measureFormat;
                measureFormat.SetFormatFlags(gdip::StringFormatFlagsNoWrap);
                gdip::RectF measured;
                graphics.MeasureString(o.text.c_str(), -1, &probe,
                                       gdip::PointF(0.0f, 0.0f), &measureFormat, &measured);
                if (measured.Width > textBox.Width && measured.Width > 0.0f && size > 6.0f) {
                    size = std::max(6.0f, size * 0.96f * textBox.Width / measured.Width);
                }
            }
            gdip::Font font(family.get(), size, style, gdip::UnitPixel);
            if (grouped && !o.textPaint.stops.empty()) {
                std::unique_ptr<gdip::Brush> brush = MakePaintBrush(o.textPaint, textBox);
                graphics.DrawString(o.text.c_str(), -1, &font, textBox, &format, brush.get());
            } else if (grouped) {
                gdip::SolidBrush brush(ToGdi(o.textPaint));
                graphics.DrawString(o.text.c_str(), -1, &font, textBox, &format, &brush);
            } else if (textAlpha > 0) {
                graphics.DrawString(o.text.c_str(), -1, &font, textBox, &format,
                                    &legacyTextBrush);
            }
        }

        graphics.Restore(state);
    }
    graphics.Flush();
}

void RenderStageBackground(HDC dc, int w, int hgt, COLORREF accent) {
    RECT rc{0, 0, w, hgt};
    FillVGradient(dc, rc, Mix(RGB(16, 17, 24), accent, 0.10),
                  Mix(RGB(34, 36, 50), accent, 0.04));

    // Top edge glow + 1 px accent border, kept subtle.
    for (int y = 0; y < 3; ++y) {
        HBRUSH b = CreateSolidBrush(Mix(RGB(16, 17, 24), accent, 0.42 - 0.12 * y));
        RECT line{0, y, w, y + 1};
        FillRect(dc, &line, b);
        DeleteObject(b);
    }
    HBRUSH border = CreateSolidBrush(Mix(RGB(60, 62, 80), accent, 0.35));
    FrameRect(dc, &rc, border);
    DeleteObject(border);

    // Corner brackets, inset a little, length scales with the stage.
    const int inset = 6;
    const int len = std::clamp((w < hgt ? w : hgt) / 9, 10, 44);
    HBRUSH bk = CreateSolidBrush(Mix(RGB(16, 17, 24), accent, 0.72));
    struct Seg { int x, y, cx, cy; };
    const Seg segs[] = {
        {inset, inset, len, 2}, {inset, inset, 2, len},
        {w - inset - len, inset, len, 2}, {w - inset - 2, inset, 2, len},
        {inset, hgt - inset - 2, len, 2}, {inset, hgt - inset - len, 2, len},
        {w - inset - len, hgt - inset - 2, len, 2}, {w - inset - 2, hgt - inset - len, 2, len},
    };
    for (const Seg& s : segs) {
        RECT r{s.x, s.y, s.x + s.cx, s.y + s.cy};
        FillRect(dc, &r, bk);
    }
    DeleteObject(bk);
}

void PaintStage(HWND hwnd, HDC target) {
    RECT rc{};
    GetClientRect(hwnd, &rc);
    const int w = rc.right - rc.left;
    const int hgt = rc.bottom - rc.top;
    if (w <= 0 || hgt <= 0) {
        return;
    }

    StageContent* content = reinterpret_cast<StageContent*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
    const int index = content ? content->index : 0;
    const COLORREF accent = AccentFor(index);
    const int inset = 6;   // the placeholder rule keeps clear of the brackets

    // Off-screen buffer: stages are moved every frame, so painting straight to
    // the window would flicker.
    HDC dc = CreateCompatibleDC(target);
    HBITMAP bmp = CreateCompatibleBitmap(target, w, hgt);
    HGDIOBJ oldBmp = SelectObject(dc, bmp);

    // The gradient and furniture only change with the client size; keep them in
    // a bitmap so an animated object only costs one blit plus its own text.
    const bool needBg = !content || !content->bg || content->bgW != w || content->bgH != hgt;
    if (needBg) {
        RenderStageBackground(dc, w, hgt, accent);
        if (content) {
            HDC cacheDc = CreateCompatibleDC(target);
            HBITMAP cache = CreateCompatibleBitmap(target, w, hgt);
            HGDIOBJ oldCache = SelectObject(cacheDc, cache);
            BitBlt(cacheDc, 0, 0, w, hgt, dc, 0, 0, SRCCOPY);
            SelectObject(cacheDc, oldCache);
            DeleteDC(cacheDc);
            if (content->bg) {
                DeleteObject(content->bg);
            }
            content->bg = cache;
            content->bgW = w;
            content->bgH = hgt;
        }
    } else {
        HDC cacheDc = CreateCompatibleDC(target);
        HGDIOBJ oldCache = SelectObject(cacheDc, content->bg);
        BitBlt(dc, 0, 0, w, hgt, cacheDc, 0, 0, SRCCOPY);
        SelectObject(cacheDc, oldCache);
        DeleteDC(cacheDc);
    }

    if (content && !content->objects.empty()) {
        // The chart supplied its own content: the placeholder number goes away.
        DrawStageObjects(dc, *content, rc);
    } else {
        // Oversized index number; it is the only real content, so it gets the space.
        const int size = std::clamp((w < hgt ? w : hgt) * 2 / 5, 22, 160);
    HFONT font = CreateFontW(-MulDiv(size, GetDeviceCaps(dc, LOGPIXELSY), 72), 0, 0, 0,
                             FW_SEMIBOLD, FALSE, FALSE, FALSE, DEFAULT_CHARSET,
                             OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
                             DEFAULT_PITCH, L"Segoe UI");
    HGDIOBJ oldFont = SelectObject(dc, font);
    SetBkMode(dc, TRANSPARENT);
    wchar_t text[32] = {0};
    swprintf_s(text, L"%d", index);

    RECT textRc = rc;
    SetTextColor(dc, Mix(RGB(16, 17, 24), accent, 0.30));
    OffsetRect(&textRc, std::max(2, size / 40), std::max(2, size / 40));
    DrawTextW(dc, text, -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    textRc = rc;
    SetTextColor(dc, RGB(238, 240, 250));
    DrawTextW(dc, text, -1, &textRc, DT_CENTER | DT_VCENTER | DT_SINGLELINE);

    // Short accent rule under the number, width follows the glyph run.
    // Put it below the glyph box: DT_VCENTER centres the font's line height,
    // not the ink, so anchoring on size/2 used to strike through the digit.
    TEXTMETRICW tm{};
    GetTextMetricsW(dc, &tm);
    SIZE glyph{};
    GetTextExtentPoint32W(dc, text, static_cast<int>(wcslen(text)), &glyph);
    const int ruleW = std::clamp(static_cast<int>(glyph.cx) + size / 2, 24, w - 32);
    int ruleY = rc.top + hgt / 2 + tm.tmHeight / 2 + std::max(4, size / 14);
    ruleY = std::min(ruleY, static_cast<int>(rc.bottom) - inset - 8);
    HBRUSH rule = CreateSolidBrush(Mix(RGB(16, 17, 24), accent, 0.85));
    RECT rr{(w - ruleW) / 2, ruleY, (w + ruleW) / 2, ruleY + 2};
    FillRect(dc, &rr, rule);
    DeleteObject(rule);

    SelectObject(dc, oldFont);
    DeleteObject(font);
    }

    BitBlt(target, 0, 0, w, hgt, dc, 0, 0, SRCCOPY);
    SelectObject(dc, oldBmp);
    DeleteObject(bmp);
    DeleteDC(dc);
}

LRESULT CALLBACK StageProc(HWND hwnd, UINT msg, WPARAM wp, LPARAM lp) {
    switch (msg) {
    case WM_CREATE: {
        auto* cs = static_cast<CREATESTRUCTW*>(reinterpret_cast<void*>(lp));
        StageContent* content = cs ? static_cast<StageContent*>(cs->lpCreateParams) : nullptr;
        if (content) {
            content->hwnd = hwnd;
        }
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, reinterpret_cast<LONG_PTR>(content));
        return 0;
    }
    case WM_NCDESTROY: {
        StageContent* content =
            reinterpret_cast<StageContent*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        SetWindowLongPtrW(hwnd, GWLP_USERDATA, 0);
        if (content) {
            if (content->bg) {
                DeleteObject(content->bg);
            }
            delete content;
        }
        return DefWindowProcW(hwnd, msg, wp, lp);
    }
    case WM_ERASEBKGND:
        return 1;
    case WM_PAINT: {
        PAINTSTRUCT ps{};
        HDC dc = BeginPaint(hwnd, &ps);
        PaintStage(hwnd, dc);
        EndPaint(hwnd, &ps);
        return 0;
    }
    case WM_NCHITTEST:
        return HTTRANSPARENT;   // clicks fall through to whatever is underneath
    default:
        break;
    }
    return DefWindowProcW(hwnd, msg, wp, lp);
}

void EnsureStageClass() {
    static bool done = false;
    if (done) {
        return;
    }
    WNDCLASSEXW wc{};
    wc.cbSize = sizeof(wc);
    wc.style = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc = StageProc;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));   // IDC_ARROW
    wc.hbrBackground = nullptr;
    wc.lpszClassName = kStageClass;
    RegisterClassExW(&wc);
    done = true;
}

// QPC ticks -> milliseconds for the whole process.
LONGLONG PerfFreq() {
    static LONGLONG freq = [] {
        LARGE_INTEGER li{};
        QueryPerformanceFrequency(&li);
        return li.QuadPart > 0 ? li.QuadPart : 1;
    }();
    return freq;
}

LONGLONG PerfNow() {
    LARGE_INTEGER li{};
    QueryPerformanceCounter(&li);
    return li.QuadPart;
}

double TicksToMs(LONGLONG ticks) {
    return static_cast<double>(ticks) * 1000.0 / static_cast<double>(PerfFreq());
}

LONGLONG MsToTicks(double ms) {
    return static_cast<LONGLONG>(ms * static_cast<double>(PerfFreq()) / 1000.0);
}

// Optional per-frame trace for debugging: point WINDOWS_MOVE_TRACE at a file
// and every applied frame is appended as "ms,index", followed by the rect of
// each bound window: "ms,index,x,y,w,h,hasSize". Off by default.
void TraceFrame(double positionMs, int index, int x, int y, int w, int h, bool hasSize) {
    static FILE* fp = []() -> FILE* {
        wchar_t path[MAX_PATH]{};
        if (GetEnvironmentVariableW(L"WINDOWS_MOVE_TRACE", path, MAX_PATH) == 0) {
            return nullptr;
        }
        FILE* file = nullptr;
        return _wfopen_s(&file, path, L"w") == 0 ? file : nullptr;
    }();
    if (!fp) {
        return;
    }
    std::fprintf(fp, "%.2f,%d,%d,%d,%d,%d,%d\n", positionMs, index, x, y, w, h, hasSize ? 1 : 0);
    std::fflush(fp);
}

} // namespace

std::vector<int> StackOrder(const Chart& chart, const std::vector<int>& indices) {
    std::vector<std::pair<std::pair<double, int>, int>> keyed;
    keyed.reserve(indices.size());
    for (int idx : indices) {
        double layer = 0.0;
        if (const ChartWindow* w = chart.FindWindow(idx)) {
            layer = w->layer;
        }
        // Sort keys: layer ascending (bottom first), then -index so that a
        // bigger index ends up lower and a smaller index higher.
        keyed.emplace_back(std::pair<double, int>(layer, -idx), idx);
    }
    std::sort(keyed.begin(), keyed.end(),
              [](const auto& a, const auto& b) { return a.first < b.first; });
    std::vector<int> out;
    out.reserve(keyed.size());
    for (const auto& k : keyed) {
        out.push_back(k.second);
    }
    return out;
}

void WindowPlayer::ApplyZOrder(bool force) {
    if (!chart_ && !compiled_) {
        return;
    }

    std::vector<int> normal;
    std::vector<int> topmost;
    for (const WindowState& st : wins_) {
        if (!st.hwnd || !IsWindow(st.hwnd)) {
            continue;
        }
        const LONG_PTR ex = GetWindowLongPtrW(st.hwnd, GWL_EXSTYLE);
        ((ex & WS_EX_TOPMOST) != 0 ? topmost : normal).push_back(st.index);
    }
    if (chart_) {
        normal = StackOrder(*chart_, normal);
        topmost = StackOrder(*chart_, topmost);
    } else {
        auto orderByLayer = [this](const std::vector<int>& in) {
            std::vector<int> out = in;
            std::sort(out.begin(), out.end(), [this](int a, int b) {
                const double la = LayerOf(a);
                const double lb = LayerOf(b);
                if (la != lb) {
                    return la < lb;
                }
                return a > b;
            });
            return out;
        };
        normal = orderByLayer(normal);
        topmost = orderByLayer(topmost);
    }

    std::vector<int> want = normal;
    want.insert(want.end(), topmost.begin(), topmost.end());
    if (!force && want == zApplied_) {
        return;
    }

    auto hwndOf = [this](int idx) -> HWND {
        for (const WindowState& st : wins_) {
            if (st.index == idx) {
                return st.hwnd;
            }
        }
        return nullptr;
    };
    // Build the chain from the top down: the highest window goes to the top of
    // its band, and every next one is inserted *behind* the one just placed
    // (SetWindowPos takes hwndInsertAfter = the window it should sit below).
    auto chain = [&](const std::vector<int>& list, HWND first) {
        HWND prev = nullptr;
        for (auto it = list.rbegin(); it != list.rend(); ++it) {
            HWND h = hwndOf(*it);
            if (!h) {
                continue;
            }
            SetWindowPos(h, prev ? prev : first, 0, 0, 0, 0,
                         SWP_NOMOVE | SWP_NOSIZE | SWP_NOACTIVATE | SWP_NOOWNERZORDER |
                             SWP_NOSENDCHANGING);
            prev = h;
        }
    };
    chain(normal, keepAbove_ ? keepAbove_ : HWND_TOP);
    chain(topmost, HWND_TOPMOST);
    zApplied_ = want;
}

bool WindowPlayer::Start(const Chart* chart, const std::vector<WindowTarget>& targets,
                         double speedScale, HWND keepAbove) {
    Stop();

    if (!chart || chart->Empty()) {
        return false;
    }

    chart_ = chart;
    compiled_ = nullptr;
    paused_ = false;
    pausedMs_ = 0.0;
    duration_ = std::max(chart->durationMs, 0.001);
    loop_ = chart->loop;
    if (!Begin(targets, speedScale, keepAbove)) {
        chart_ = nullptr;
        return false;
    }
    return true;
}

bool WindowPlayer::Start(const CompiledChart& chart, const std::vector<WindowTarget>& targets,
                         double speedScale, HWND keepAbove) {
    Stop();

    if (chart.Empty()) {
        return false;
    }

    compiledStore_ = chart;
    compiled_ = &compiledStore_;
    chart_ = nullptr;
    paused_ = false;
    pausedMs_ = 0.0;
    duration_ = std::max(compiledStore_.durationMs, 0.001);
    loop_ = compiledStore_.loop;
    if (!Begin(targets, speedScale, keepAbove)) {
        compiled_ = nullptr;
        return false;
    }
    return true;
}

ChartSample WindowPlayer::SampleAt(double positionMs, int windowIndex) const {
    if (compiled_) {
        return SampleCompiled(*compiled_, positionMs, windowIndex);
    }
    return SampleChart(*chart_, positionMs, windowIndex);
}

std::vector<DrawnObject> WindowPlayer::ObjectsAt(double positionMs, int windowIndex) const {
    if (compiled_) {
        return ObjectsForWindow(*compiled_, positionMs, windowIndex);
    }
    if (chart_) {
        return ObjectsForWindow(*chart_, positionMs, windowIndex);
    }
    return {};
}

bool WindowPlayer::HasObjects() const {
    if (compiled_) {
        return !compiled_->objectTable.empty();
    }
    return chart_ && !chart_->objects.empty();
}

namespace {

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
            p.shapeRadiusPercent != q.shapeRadiusPercent ||
            p.shapeRadiusSet != q.shapeRadiusSet ||
            p.hasShapeWidth != q.hasShapeWidth || p.hasShapeHeight != q.hasShapeHeight ||
            p.shapeWidthPercent != q.shapeWidthPercent ||
            p.shapeHeightPercent != q.shapeHeightPercent ||
            p.colorR != q.colorR || p.colorG != q.colorG || p.colorB != q.colorB ||
            p.textR != q.textR || p.textG != q.textG || p.textB != q.textB ||
            !close(p.shapeRadius, q.shapeRadius) ||
            !close(p.shapeWidth, q.shapeWidth) || !close(p.shapeHeight, q.shapeHeight) ||
            !close(p.colorA, q.colorA) ||
            !close(p.textA, q.textA) || !close(p.degree, q.degree) ||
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
    for (HWND hwnd : owned_) {
        if (!IsWindow(hwnd)) {
            continue;
        }
        StageContent* content =
            reinterpret_cast<StageContent*>(GetWindowLongPtrW(hwnd, GWLP_USERDATA));
        if (!content) {
            continue;
        }
        std::vector<DrawnObject> next = ObjectsAt(positionMs, content->index);
        if (SameObjects(content->objects, next)) {
            continue;
        }
        content->objects = std::move(next);
        InvalidateRect(hwnd, nullptr, FALSE);
    }
}

double WindowPlayer::LayerOf(int windowIndex) const {
    if (compiled_) {
        return CompiledLayerOf(*compiled_, windowIndex);
    }
    const ChartWindow* w = chart_ ? chart_->FindWindow(windowIndex) : nullptr;
    return w ? w->layer : 0.0;
}

bool WindowPlayer::InitialRect(int windowIndex, RECT& out) const {
    if (compiled_) {
        const CompiledWindow* w = compiled_->FindWindow(windowIndex);
        if (!w || !w->hasRect) {
            return false;
        }
        out = w->rect;
        return true;
    }
    const ChartWindow* w = chart_ ? chart_->FindWindow(windowIndex) : nullptr;
    if (!w || w->width <= 0.0 || w->height <= 0.0) {
        return false;
    }
    out.left = static_cast<LONG>(w->x);
    out.top = static_cast<LONG>(w->y);
    out.right = out.left + static_cast<LONG>(std::lround(w->width));
    out.bottom = out.top + static_cast<LONG>(std::lround(w->height));
    return true;
}

bool WindowPlayer::Begin(const std::vector<WindowTarget>& targets, double speedScale,
                         HWND keepAbove) {
    speed_ = std::clamp(speedScale > 0.0 ? speedScale : 1.0, kMinSpeed, kMaxSpeed);
    keepAbove_ = keepAbove;

    wins_.clear();
    owned_.clear();
    EnsureStageClass();

    // Objects that belong to one window at the first frame.
    auto objectsFor = [&](int index) { return ObjectsAt(0.0, index); };

    for (const WindowTarget& t : targets) {
        HWND hwnd = t.hwnd;
        if (t.selfHosted) {
            // Player-made window: the chart's addWindow rect is the first frame,
            // so spawn it already at that spot.
            RECT want{};
            if (!InitialRect(t.index, want)) {
                const RECT vs = VirtualScreenBounds();
                const LONG w = 200;
                const LONG h = 120;
                want.left = (vs.left + vs.right) / 2 - w / 2;
                want.top = (vs.top + vs.bottom) / 2 - h / 2;
                want.right = want.left + w;
                want.bottom = want.top + h;
            }
            wchar_t title[64] = {0};
            swprintf_s(title, L"WindowsMove #%d", t.index);
            StageContent* content = new StageContent();
            content->index = t.index;
            content->objects = objectsFor(t.index);
            hwnd = CreateWindowExW(
                WS_EX_TOOLWINDOW | WS_EX_NOACTIVATE, kStageClass, title,
                WS_POPUP | WS_CLIPCHILDREN, want.left, want.top,
                static_cast<int>(want.right - want.left), static_cast<int>(want.bottom - want.top),
                nullptr, nullptr, GetModuleHandleW(nullptr), content);
            if (!hwnd) {
                delete content;
                continue;
            }
            ShowWindow(hwnd, SW_SHOWNOACTIVATE);
            owned_.push_back(hwnd);
        } else if (!hwnd || !IsWindow(hwnd)) {
            continue;   // empty window: the chart may talk about it, nothing answers
        }
        RestoreIfMaximized(hwnd);

        RECT wr{};
        if (!GetWindowRect(hwnd, &wr)) {
            continue;
        }

        WindowState st{};
        st.index = t.index;
        st.hwnd = hwnd;
        st.curW = static_cast<int>(wr.right - wr.left);
        st.curH = static_cast<int>(wr.bottom - wr.top);

        // The chart declares each window's initial state; snap to it before the
        // first frame so a chart starts from a known geometry.
        RECT want{};
        if (InitialRect(t.index, want)) {
            const int w = static_cast<int>(want.right - want.left);
            const int h = static_cast<int>(want.bottom - want.top);
            if (w > 0 && h > 0 &&
                (want.left != wr.left || want.top != wr.top || w != st.curW || h != st.curH)) {
                SetWindowPos(hwnd, nullptr, want.left, want.top, w, h,
                             SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER);
                st.curW = w;
                st.curH = h;
            }
        }
        wins_.push_back(st);
    }

    if (wins_.empty()) {
        return false;
    }

    startTick_ = PerfNow();
    ApplyZOrder(true);
    Apply(0.0);
    return true;
}

void WindowPlayer::Stop() {
    chart_ = nullptr;
    compiled_ = nullptr;
    wins_.clear();
    for (HWND h : owned_) {
        if (IsWindow(h)) {
            DestroyWindow(h);
        }
    }
    owned_.clear();
    duration_ = 0.0;
    loop_ = false;
    paused_ = false;
    pausedMs_ = 0.0;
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
    pausedMs_ = target;
    if (!paused_) {
        const double elapsedNeeded = (target + AudioOffsetMs()) / speed_;
        startTick_ = PerfNow() - MsToTicks(elapsedNeeded);
    }
    Apply(target);
}

void WindowPlayer::Resume() {
    if (!Active() || !paused_) {
        return;
    }
    paused_ = false;
    // Re-base the clock on the frozen instant so nothing jumps backwards.
    const double elapsedNeeded = (pausedMs_ + AudioOffsetMs()) / speed_;
    startTick_ = PerfNow() - MsToTicks(elapsedNeeded);
    Apply(pausedMs_);
}

void WindowPlayer::SetSpeedScale(double scale) {
    if (scale <= 0.0) {
        return;
    }
    const double next = std::clamp(scale, kMinSpeed, kMaxSpeed);
    if ((chart_ || compiled_) && next != speed_) {
        // Re-base the clock so the timeline does not jump.
        const double pos = RealPositionMs();
        const double elapsedNeeded = (pos + AudioOffsetMs()) / next;
        startTick_ = PerfNow() - MsToTicks(elapsedNeeded);
    }
    speed_ = next;
}

double WindowPlayer::AudioOffsetMs() const {
    return chart_ ? chart_->audioOffsetMs : 0.0;
}

double WindowPlayer::RealPositionMs() const {
    if (!chart_ && !compiled_) {
        return 0.0;
    }
    if (paused_) {
        return pausedMs_;
    }
    const double elapsed = TicksToMs(PerfNow() - startTick_);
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
    if (!chart_ && !compiled_) {
        return;
    }
    if (paused_) {
        return;
    }

    const double elapsed = TicksToMs(PerfNow() - startTick_);
    double pos = elapsed * speed_ - AudioOffsetMs();

    if (pos < 0.0) {
        Apply(0.0);
        return;
    }

    if (pos >= duration_) {
        if (loop_) {
            startTick_ = PerfNow();
            Apply(0.0);
            return;
        }
        Apply(duration_);
        Stop();
        return;
    }

    Apply(pos);
}

void WindowPlayer::Apply(double positionMs) {
    ApplyZOrder(false);
    // Refresh the object lists first: moving/resizing a window repaints its
    // screen-space objects synchronously, and that paint should use the
    // objects of this frame, not the previous one.
    ApplyObjects(positionMs);
    for (WindowState& st : wins_) {
        if (!IsWindow(st.hwnd)) {
            continue;
        }
        ApplyTo(st, positionMs);
    }

    // Every bound window is gone: stop asking the host for more frames.
    const bool any = std::any_of(wins_.begin(), wins_.end(),
                                 [](const WindowState& st) { return IsWindow(st.hwnd) != FALSE; });
    if (!any) {
        Stop();
    }
}

void WindowPlayer::ApplyTo(WindowState& st, double positionMs) {
    const ChartSample s = SampleAt(positionMs, st.index);
    if (!s.hasPosition && !s.hasSize && !s.hasX && !s.hasY) {
        return;
    }

    const bool hasSize = s.hasSize;
    int w = hasSize ? static_cast<int>(std::lround(s.size.cx)) : st.curW;
    int h = hasSize ? static_cast<int>(std::lround(s.size.cy)) : st.curH;
    if (w <= 0 || h <= 0) {
        RECT wr{};
        if (GetWindowRect(st.hwnd, &wr)) {
            w = static_cast<int>(wr.right - wr.left);
            h = static_cast<int>(wr.bottom - wr.top);
        }
    }

    int x = 0;
    int y = 0;
    if (s.hasPosition || s.hasX || s.hasY) {
        // animateParameter may drive a single axis, so start from the current
        // centre and override only what the chart actually specified.
        double cx = 0.0;
        double cy = 0.0;
        RECT wr{};
        if (GetWindowRect(st.hwnd, &wr)) {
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
        RECT wr{};
        if (GetWindowRect(st.hwnd, &wr)) {
            x = wr.left;
            y = wr.top;
        }
    }

    TraceFrame(positionMs, st.index, x, y, hasSize ? w : st.curW, hasSize ? h : st.curH,
               hasSize);

    // Skip redundant moves: during holds and before the first keyframe the
    // rect does not change, and every SetWindowPos costs a cross-thread wait.
    if (st.hasApplied && x == st.lastX && y == st.lastY && hasSize == st.lastSized &&
        (!hasSize || (w == st.lastW && h == st.lastH))) {
        return;
    }

    UINT flags = SWP_NOZORDER | SWP_NOACTIVATE | SWP_NOOWNERZORDER;
    if (!hasSize) {
        flags |= SWP_NOSIZE;
    }

    SetWindowPos(st.hwnd, nullptr, x, y, hasSize ? w : 0, hasSize ? h : 0, flags);

    // Screen-space objects do not travel with the window: their position in
    // the client area changes whenever the window moves or resizes, so the
    // cached picture must be repainted. Without this the window carried its
    // old content along and the object only appeared on the next resize.
    StageContent* content =
        reinterpret_cast<StageContent*>(GetWindowLongPtrW(st.hwnd, GWLP_USERDATA));
    if (content && std::any_of(content->objects.begin(), content->objects.end(),
                               [](const DrawnObject& o) { return o.space == 1; })) {
        RedrawWindow(st.hwnd, nullptr, nullptr,
                     RDW_INVALIDATE | RDW_UPDATENOW | RDW_NOERASE);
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

