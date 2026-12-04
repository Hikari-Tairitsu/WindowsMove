#include "framesource.h"

#include <algorithm>
#include <cmath>
#include <utility>

namespace wmove {

DrawnObject AssembleDrawnObject(const ObjectStyle& style, const ObjectFrame& frame,
                                const PaintLookup& paint) {
    const double transparent = std::clamp(frame.transparent, 0.0, 1.0);

    DrawnObject d;
    d.index = style.index;
    d.layer = style.layer;
    d.centerX = frame.centerX;
    d.centerY = frame.centerY;

    d.x = frame.x;
    d.y = frame.y;
    d.width = frame.width;
    d.height = frame.height;
    d.xPercent = frame.xPercent;
    d.yPercent = frame.yPercent;
    d.wPercent = frame.wPercent;
    d.hPercent = frame.hPercent;
    d.space = frame.space;

    d.text = style.text;
    d.shapeKind = style.shapeKind;
    d.shapeRadius = frame.shapeRadius;
    d.shapeRadiusPercent = frame.shapeRadiusPercent;
    d.shapeRadiusSet = frame.shapeRadiusSet;
    if (frame.path != nullptr) {
        // One copy per frame: every object borrowing the same outline gets its
        // own vector, because the painter scales it to that object's box.
        d.shapePath = *frame.path;
    }
    d.hasShapeWidth = frame.hasShapeWidth;
    d.hasShapeHeight = frame.hasShapeHeight;
    // A shape-only size that was never written stays zero, so the painter falls
    // back to the object box instead of reading an uninitialised fraction.
    d.shapeWidth = frame.hasShapeWidth ? frame.shapeWidth : 0.0;
    d.shapeHeight = frame.hasShapeHeight ? frame.shapeHeight : 0.0;
    d.shapeWidthPercent = frame.shapeWidthPercent;
    d.shapeHeightPercent = frame.shapeHeightPercent;
    d.degree = frame.degree;

    d.fillKind = style.fillKind;
    d.imagePath = style.imagePath;
    if (style.fillKind == static_cast<int>(FillKind::Color) && style.color >= 0) {
        paint(style.color, transparent, d.fillPaint);
    }

    d.borderKind = style.borderKind;
    d.borderLine = style.borderLine;
    d.borderThick = style.borderThick;
    d.borderThickPercent = style.borderThickPercent;
    if (style.borderKind == static_cast<int>(BorderKind::Line) && style.borderColor >= 0) {
        paint(style.borderColor, transparent, d.borderPaint);
    }

    d.fontFamily = style.fontFamily;
    d.fontSize = style.fontSize;
    d.fontSizePercent = style.fontSizePercent;
    d.hasFontSize = style.hasFontSize;
    d.fontWeight = style.fontWeight;
    d.italic = style.italic;
    d.textAlign = style.textAlign;
    d.textDirection = style.textDirection;
    d.marginTop = style.marginTop;
    d.marginRight = style.marginRight;
    d.marginBottom = style.marginBottom;
    d.marginLeft = style.marginLeft;
    d.marginPercent = style.marginPercent;

    // Text follows the fill unless it named a colour of its own; the painter
    // then only has to decide what "no colour at all" looks like.
    if (style.textColor >= 0) {
        paint(style.textColor, transparent, d.textPaint);
    } else if (style.fillKind == static_cast<int>(FillKind::Color) && style.color >= 0) {
        d.textPaint = d.fillPaint;
    }
    return d;
}

void SortDrawn(std::vector<DrawnObject>& objects) {
    std::stable_sort(objects.begin(), objects.end(),
                     [](const DrawnObject& a, const DrawnObject& b) {
                         if (std::fabs(a.layer - b.layer) > 1e-9) {
                             return a.layer < b.layer;
                         }
                         // Same layer keeps the historical order: the later
                         // declaration draws on top.
                         return a.index < b.index;
                     });
}

std::vector<int> FrameSource::Stack(const std::vector<int>& indices) const {
    std::vector<std::pair<std::pair<double, int>, int>> keyed;
    keyed.reserve(indices.size());
    for (int idx : indices) {
        // Keys: layer ascending (bottom first), then -index so a bigger index
        // ends up lower and a smaller one higher.
        keyed.emplace_back(std::pair<double, int>(LayerOf(idx), -idx), idx);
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

// ---------------------------------------------------------------------------
// ChartSource: program mode
// ---------------------------------------------------------------------------

double ChartSource::LayerOf(int windowIndex) const {
    const ChartWindow* w = chart_ ? chart_->WindowAt(windowIndex) : nullptr;
    return w ? w->layer : 0.0;
}

bool ChartSource::InitialRect(int windowIndex, platform::Rect& out) const {
    const ChartWindow* w = chart_ ? chart_->WindowAt(windowIndex) : nullptr;
    if (w == nullptr || w->width <= 0.0 || w->height <= 0.0) {
        return false;
    }
    out.left = w->x;
    out.top = w->y;
    out.right = out.left + static_cast<int>(std::lround(w->width));
    out.bottom = out.top + static_cast<int>(std::lround(w->height));
    return true;
}

ChartSample ChartSource::Sample(double ms, int windowIndex) const {
    if (chart_ == nullptr) {
        return ChartSample{};
    }
    return SampleChart(*chart_, ms, windowIndex);
}

std::vector<DrawnObject> ChartSource::ObjectsAt(double ms, int windowIndex) const {
    if (chart_ == nullptr) {
        return {};
    }
    return ObjectsForWindow(*chart_, ms, windowIndex);
}

// ---------------------------------------------------------------------------
// TableSource: table mode
// ---------------------------------------------------------------------------

double TableSource::LayerOf(int windowIndex) const {
    return chart_ ? CompiledLayerOf(*chart_, windowIndex) : 0.0;
}

bool TableSource::InitialRect(int windowIndex, platform::Rect& out) const {
    const CompiledWindow* w = chart_ ? chart_->WindowAt(windowIndex) : nullptr;
    if (w == nullptr || !w->hasRect) {
        return false;
    }
    out = w->rect;
    return true;
}

ChartSample TableSource::Sample(double ms, int windowIndex) const {
    if (chart_ == nullptr) {
        return ChartSample{};
    }
    return SampleCompiled(*chart_, ms, windowIndex);
}

std::vector<DrawnObject> TableSource::ObjectsAt(double ms, int windowIndex) const {
    if (chart_ == nullptr) {
        return {};
    }
    return ObjectsForWindow(*chart_, ms, windowIndex);
}

} // namespace wmove