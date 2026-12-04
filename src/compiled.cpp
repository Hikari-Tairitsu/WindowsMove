#include "compiled.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <cwchar>

namespace wmove {
namespace {

constexpr uint32_t kMagic = 0x31424D57;   // "WMB1"
constexpr uint32_t kVersion = 11;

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

void PutF64(std::vector<uint8_t>& out, double v) {
    uint8_t raw[8];
    std::memcpy(raw, &v, 8);
    out.insert(out.end(), raw, raw + 8);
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
    return out;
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

    FILE* fp = nullptr;
    if (_wfopen_s(&fp, path.c_str(), L"wb") != 0 || !fp) {
        error = L"无法写入 " + path;
        return false;
    }
    const bool ok = out.empty() ||
                    std::fwrite(out.data(), 1, out.size(), fp) == out.size();
    std::fclose(fp);
    if (!ok) {
        error = L"写入中间文件失败：" + path;
        return false;
    }
    return true;
}

bool LoadCompiled(const std::wstring& path, CompiledChart& chart, std::wstring& error) {
    FILE* fp = nullptr;
    if (_wfopen_s(&fp, path.c_str(), L"rb") != 0 || !fp) {
        error = L"无法读取 " + path;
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
        error = L"不是 WindowsMove 编译文件（magic 不对）";
        return false;
    }
    if (!Reader(in, pos, version) || version > kVersion) {
        error = L"编译文件版本太新，请重新编译";
        return false;
    }

    CompiledChart c;
    c.subpixelSamples = version >= 7;
    if (!ReaderF64(in, pos, c.durationMs) || !ReaderF64(in, pos, c.stepMs)) {
        error = L"编译文件头损坏";
        return false;
    }
    int32_t loop = 0;
    int32_t objects = 0;
    int32_t shows = 0;
    if (!ReaderI32(in, pos, loop) || !ReaderI32(in, pos, c.units) ||
        !ReaderI32(in, pos, c.coords) || !ReaderI32(in, pos, c.moves) ||
        !ReaderI32(in, pos, c.sizes) || !ReaderI32(in, pos, c.clocks) ||
        !ReaderI32(in, pos, c.params)) {
        error = L"编译文件头损坏";
        return false;
    }
    if (version >= 4) {
        if (!ReaderI32(in, pos, objects) || !ReaderI32(in, pos, shows)) {
            error = L"编译文件头损坏";
            return false;
        }
    }
    c.loop = loop != 0;
    c.objects = objects;
    c.shows = shows;
    if (!ReaderWString(in, pos, c.targetTitle)) {
        error = L"编译文件头损坏";
        return false;
    }

    uint32_t count = 0;
    if (!Reader(in, pos, count) || count > 256) {
        error = L"编译文件的窗口数不正常";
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
            error = L"编译文件的窗口表损坏";
            return false;
        }
        if (version >= 2 && !ReaderI32(in, pos, self)) {
            error = L"编译文件的窗口表损坏";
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
            error = L"编译文件的窗口表损坏";
            return false;
        }
        uint32_t rows = 0;
        if (!Reader(in, pos, rows) || rows > 4000000) {
            error = L"编译文件的轨迹表损坏";
            return false;
        }
        std::vector<CompiledSample> row;
        row.resize(rows);
        for (uint32_t k = 0; k < rows; ++k) {
            CompiledSample& s = row[k];
            if (!ReaderI32(in, pos, s.flags)) {
                error = L"编译文件的轨迹表损坏";
                return false;
            }
            if (version >= 7) {
                if (!ReaderF64(in, pos, s.x) || !ReaderF64(in, pos, s.y) ||
                    !ReaderF64(in, pos, s.w) || !ReaderF64(in, pos, s.h)) {
                    error = L"编译文件的轨迹表损坏";
                    return false;
                }
            } else {
                int32_t sx = 0;
                int32_t sy = 0;
                int32_t sw = 0;
                int32_t sh = 0;
                if (!ReaderI32(in, pos, sx) || !ReaderI32(in, pos, sy) ||
                    !ReaderI32(in, pos, sw) || !ReaderI32(in, pos, sh)) {
                    error = L"编译文件的轨迹表损坏";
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
                error = L"编译文件的对象表损坏";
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
                    error = L"编译文件的对象表损坏";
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
            error = L"编译文件的颜色表损坏";
            return false;
        }
        for (uint32_t i = 0; i < colorCount; ++i) {
            CompiledColor color;
            if (!ReaderI32(in, pos, color.index) || !ReaderI32(in, pos, color.r) ||
                !ReaderI32(in, pos, color.g) || !ReaderI32(in, pos, color.b) ||
                !ReaderI32(in, pos, color.a)) {
                error = L"编译文件的颜色表损坏";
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
                    error = L"编译文件的颜色表损坏";
                    return false;
                }
                for (uint32_t k = 0; k < stops; ++k) {
                    ColorStop s;
                    int32_t rr = 0, gg = 0, bb = 0, aa = 0;
                    if (!ReaderF64(in, pos, s.ratio) || !ReaderI32(in, pos, rr) ||
                        !ReaderI32(in, pos, gg) || !ReaderI32(in, pos, bb) ||
                        !ReaderI32(in, pos, aa)) {
                        error = L"编译文件的颜色表损坏";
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
            error = L"编译文件的形状表损坏";
            return false;
        }
        for (uint32_t i = 0; i < shapeCount; ++i) {
            CompiledShape shape;
            int32_t percent = 0;
            if (!ReaderI32(in, pos, shape.index) || !ReaderI32(in, pos, shape.kind) ||
                !ReaderF64(in, pos, shape.radius) || !ReaderI32(in, pos, percent)) {
                error = L"编译文件的形状表损坏";
                return false;
            }
            shape.radiusPercent = percent != 0;
            if (version >= 11) {
                uint32_t ops = 0;
                if (!Reader(in, pos, ops) || ops > 65536) {
                    error = L"编译文件的形状表损坏";
                    return false;
                }
                shape.path.reserve(ops);
                for (uint32_t k = 0; k < ops; ++k) {
                    int32_t cmd = 0;
                    platform::PathOp op;
                    if (!ReaderI32(in, pos, cmd)) {
                        error = L"编译文件的形状表损坏";
                        return false;
                    }
                    op.cmd = static_cast<platform::PathCmd>(cmd);
                    for (platform::PathPoint& p : op.p) {
                        if (!ReaderF64(in, pos, p.x) || !ReaderF64(in, pos, p.y)) {
                            error = L"编译文件的形状表损坏";
                            return false;
                        }
                    }
                    shape.path.push_back(op);
                }
            }
            c.shapes.push_back(shape);
        }
    }

    if (version >= 4) {
        uint32_t count2 = 0;
        if (!Reader(in, pos, count2) || count2 > 4096) {
            error = L"编译文件的对象表损坏";
            return false;
        }
        c.objectTable.clear();
        for (uint32_t i = 0; i < count2; ++i) {
            CompiledObject o;
            int32_t mask = 0;
            int32_t space = 0;
            if (!ReaderI32(in, pos, o.index) || !ReaderI32(in, pos, o.window) ||
                !ReaderI32(in, pos, mask)) {
                error = L"编译文件的对象表损坏";
                return false;
            }
            if (version >= 5 && !ReaderI32(in, pos, space)) {
                error = L"编译文件的对象表损坏";
                return false;
            }
            if (version >= 8) {
                int32_t radiusPercent = 0;
                if (!ReaderI32(in, pos, o.color) || !ReaderI32(in, pos, o.textColor) ||
                    !ReaderI32(in, pos, o.shapeKind) ||
                    !ReaderF64(in, pos, o.shapeRadius) ||
                    !ReaderI32(in, pos, radiusPercent) ||
                    !ReaderF64(in, pos, o.transparent) || !ReaderF64(in, pos, o.degree)) {
                    error = L"编译文件的对象表损坏";
                    return false;
                }
                o.shapeRadiusPercent = radiusPercent != 0;
                if (version >= 9) {
                    int32_t styleMask = 0;
                    if (!ReaderF64(in, pos, o.scale) ||
                        !ReaderF64(in, pos, o.shapeWidth) ||
                        !ReaderF64(in, pos, o.shapeHeight) ||
                        !ReaderI32(in, pos, styleMask)) {
                        error = L"编译文件的对象表损坏";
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
                error = L"编译文件的对象表损坏";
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
                error = L"编译文件的对象表损坏";
                return false;
            }
            for (uint32_t k = 0; k < showCount; ++k) {
                CompiledShow s;
                uint32_t ws = 0;
                if (!ReaderF64(in, pos, s.startMs) || !ReaderF64(in, pos, s.endMs) ||
                    !Reader(in, pos, ws) || ws > 256) {
                    error = L"编译文件的对象表损坏";
                    return false;
                }
                for (uint32_t j = 0; j < ws; ++j) {
                    int32_t w = 0;
                    if (!ReaderI32(in, pos, w)) {
                        error = L"编译文件的对象表损坏";
                        return false;
                    }
                    s.windows.push_back(w);
                }
                o.shows.push_back(std::move(s));
            }
            uint32_t sampleRows = 0;
            if (!Reader(in, pos, sampleRows) || sampleRows > 4000000) {
                error = L"编译文件的对象表损坏";
                return false;
            }
            for (uint32_t k = 0; k < sampleRows; ++k) {
                CompiledObjectSample s;
                if (!ReaderF64(in, pos, s.x) || !ReaderF64(in, pos, s.y) ||
                    !ReaderF64(in, pos, s.w) || !ReaderF64(in, pos, s.h)) {
                    error = L"编译文件的对象表损坏";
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
                        error = L"编译文件的对象表损坏";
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
                    error = L"编译文件的对象表损坏";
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
                    error = L"编译文件的对象表损坏";
                    return false;
                }
            }
            c.objectTable.push_back(std::move(o));
        }
        c.objects = static_cast<int>(c.objectTable.size());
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

std::vector<DrawnObject> ObjectsForWindow(const CompiledChart& chart, double ms,
                                          int windowIndex) {
    std::vector<DrawnObject> out;
    const double step = chart.stepMs > 0.05 ? chart.stepMs : 4.0;
    const auto findColor = [&](int index) -> const CompiledColor* {
        for (const CompiledColor& c : chart.colors) {
            if (c.index == index) {
                return &c;
            }
        }
        return nullptr;
    };
    const auto makePaint = [&](int index, double transparent, ColorPaint& paint) -> bool {
        const CompiledColor* c = findColor(index);
        if (c == nullptr) {
            return false;
        }
        paint.kind = static_cast<ColorKind>(c->kind);
        paint.r = static_cast<uint8_t>(std::clamp(c->r, 0, 255));
        paint.g = static_cast<uint8_t>(std::clamp(c->g, 0, 255));
        paint.b = static_cast<uint8_t>(std::clamp(c->b, 0, 255));
        paint.a = static_cast<uint8_t>(std::lround(
            static_cast<double>(std::clamp(c->a, 0, 255)) *
            (1.0 - std::clamp(transparent, 0.0, 1.0))));
        paint.direction = c->direction;
        paint.controlX = c->controlX;
        paint.controlY = c->controlY;
        paint.stops = c->stops;
        for (ColorStop& s : paint.stops) {
            s.a = static_cast<uint8_t>(std::lround(
                static_cast<double>(s.a) * (1.0 - std::clamp(transparent, 0.0, 1.0))));
        }
        return true;
    };
    for (const CompiledObject& o : chart.objectTable) {
        bool visible = false;
        if (o.shows.empty()) {
            // No home window: the object belongs to the screen and every stage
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

        double x = o.x;
        double y = o.y;
        double w = o.width;
        double h = o.height;
        double degree = o.degree;
        double transparent = o.transparent;
        double shapeWidth = o.shapeWidth;
        double shapeHeight = o.shapeHeight;
        double shapeRadius = o.shapeRadius;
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
                x = a.x + (b.x - a.x) * u;
                y = a.y + (b.y - a.y) * u;
                w = a.w + (b.w - a.w) * u;
                h = a.h + (b.h - a.h) * u;
            } else {
                x = a.x;
                y = a.y;
                w = a.w;
                h = a.h;
            }
            if (a.hasStyle) {
                degree = a.degree;
                transparent = a.transparent;
                shapeWidth = a.shapeWidth;
                shapeHeight = a.shapeHeight;
                shapeRadius = a.shapeRadius;
                if (u > 0.0 && k + 1 < o.samples.size()) {
                    const CompiledObjectSample& b = o.samples[k + 1];
                    if (b.hasStyle) {
                        degree = a.degree + (b.degree - a.degree) * u;
                        transparent = a.transparent + (b.transparent - a.transparent) * u;
                        shapeWidth = a.shapeWidth + (b.shapeWidth - a.shapeWidth) * u;
                        shapeHeight = a.shapeHeight + (b.shapeHeight - a.shapeHeight) * u;
                        shapeRadius = a.shapeRadius + (b.shapeRadius - a.shapeRadius) * u;
                    }
                }
            }
        }

        DrawnObject d;
        d.index = o.index;
        d.layer = o.layer;
        d.centerX = o.centerX;
        d.centerY = o.centerY;
        d.x = x;
        d.y = y;
        d.width = w;
        d.height = h;
        d.xPercent = o.xPercent;
        d.yPercent = o.yPercent;
        d.wPercent = o.wPercent;
        d.hPercent = o.hPercent;
        d.space = o.space;
        d.text = o.text;
        d.shapeKind = o.shapeKind;
        d.shapeRadius = shapeRadius;
        d.shapeRadiusPercent = o.shapeRadiusPercent;
        d.shapeRadiusSet = o.shapeRadiusSet;
        if (o.shapeSlot >= 0) {
            // The outline is shared by every object that borrowed this shape, so
            // it is copied here once per frame rather than re-parsed.
            const CompiledShape* shape = chart.FindShape(o.shapeSlot);
            if (shape != nullptr) {
                d.shapePath = shape->path;
            }
        }
        d.hasShapeWidth = o.hasShapeWidth;
        d.hasShapeHeight = o.hasShapeHeight;
        d.shapeWidth = o.hasShapeWidth ? shapeWidth : 0.0;
        d.shapeHeight = o.hasShapeHeight ? shapeHeight : 0.0;
        d.shapeWidthPercent = o.shapeWidthPercent;
        d.shapeHeightPercent = o.shapeHeightPercent;
        d.degree = degree;
        d.fillKind = o.fillKind;
        d.imagePath = o.imagePath;
        if (o.fillKind == static_cast<int>(FillKind::Color) && o.color >= 0) {
            makePaint(o.color, transparent, d.fillPaint);
        }
        d.borderKind = o.borderKind;
        d.borderLine = o.borderLine;
        d.borderThick = o.borderThick;
        d.borderThickPercent = o.borderThickPercent;
        if (o.borderKind == static_cast<int>(BorderKind::Line) && o.borderColor >= 0) {
            makePaint(o.borderColor, transparent, d.borderPaint);
        }
        d.fontFamily = o.fontFamily;
        d.fontSize = o.fontSize;
        d.fontSizePercent = o.fontSizePercent;
        d.hasFontSize = o.hasFontSize;
        d.fontWeight = o.fontWeight;
        d.italic = o.italic;
        d.textAlign = o.textAlign;
        d.textDirection = o.textDirection;
        d.marginTop = o.marginTop;
        d.marginRight = o.marginRight;
        d.marginBottom = o.marginBottom;
        d.marginLeft = o.marginLeft;
        d.marginPercent = o.marginPercent;
        if (o.textColor >= 0) {
            makePaint(o.textColor, transparent, d.textPaint);
        } else if (o.fillKind == static_cast<int>(FillKind::Color) && o.color >= 0) {
            d.textPaint = d.fillPaint;
        }
        out.push_back(std::move(d));
    }
    std::stable_sort(out.begin(), out.end(),
                     [](const DrawnObject& a, const DrawnObject& b) {
                         if (std::fabs(a.layer - b.layer) > 1e-9) {
                             return a.layer < b.layer;
                         }
                         // Equal layer keeps the historical order: later
                         // declarations draw on top of earlier ones.
                         return a.index < b.index;
                     });
    return out;
}

double CompiledLayerOf(const CompiledChart& chart, int windowIndex) {
    const CompiledWindow* w = chart.WindowAt(windowIndex);
    return w ? w->layer : 0.0;
}

} // namespace wmove
