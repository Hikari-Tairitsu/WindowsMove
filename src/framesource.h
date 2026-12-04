#pragma once

#include <functional>
#include <string>
#include <vector>

#include "chart.h"
#include "compiled.h"
#include "platform/types.h"

namespace wmove {

// ---------------------------------------------------------------------------
// Object assembly
//
// A display object is half declaration, half moment: the style never changes
// between frames, the geometry does. Both the text chart and the compiled table
// fill the two halves below from their own declaration types and hand them to
// AssembleDrawnObject, so the rule that turns a declaration into something the
// painter understands exists exactly once. The alternative -- one copy per
// source -- is how the painter drifts from the compiler one field at a time.
// ---------------------------------------------------------------------------

// Everything about an object that does not move: the style block.
struct ObjectStyle {
    int          index = 0;
    double       layer = -1.0;
    std::wstring text;

    int          shapeKind = 0;          // ObjectShapeKind
    std::wstring imagePath;

    int          fillKind = -1;          // FillKind
    int          color = -1;             // index into the chart colour table
    int          textColor = -1;         // -1 = derive from color / default
    int          borderKind = 0;         // BorderKind
    int          borderLine = 0;         // BorderLine
    int          borderColor = -1;
    double       borderThick = 1.0;
    bool         borderThickPercent = false;

    std::wstring fontFamily;
    double       fontSize = 0.0;
    bool         fontSizePercent = false;
    bool         hasFontSize = false;
    int          fontWeight = 0;
    bool         italic = false;
    int          textAlign = 1;          // TextAlign
    int          textDirection = 0;      // TextDirection

    double       marginTop = 0.0;
    double       marginRight = 0.0;
    double       marginBottom = 0.0;
    double       marginLeft = 0.0;
    bool         marginPercent = true;
};

// Everything about an object at one instant: geometry, transform and the style
// values animateParameter is allowed to move. Units are those of the declaration
// (percent stays percent); space=1 rows are already screen pixels.
struct ObjectFrame {
    double x = 0.0;
    double y = 0.0;
    double width = 0.0;
    double height = 0.0;
    bool   xPercent = false;
    bool   yPercent = false;
    bool   wPercent = false;
    bool   hPercent = false;
    int    space = 0;

    double shapeWidth = 0.0;
    double shapeHeight = 0.0;
    bool   shapeWidthPercent = true;
    bool   shapeHeightPercent = true;
    bool   hasShapeWidth = false;
    bool   hasShapeHeight = false;
    double shapeRadius = 0.0;
    bool   shapeRadiusPercent = true;
    bool   shapeRadiusSet = false;

    double degree = 0.0;
    double centerX = 0.5;
    double centerY = 0.5;
    double transparent = 0.0;

    // Arbitrary outline in 0..1 box space, or nullptr for the basic shapes. The
    // caller keeps ownership: the paint side copies it once per frame.
    const std::vector<platform::PathOp>* path = nullptr;
};

// Colour lookup: fills `out` from the chart's colour table with alpha already
// scaled by `transparent`. False when the index names nothing.
using PaintLookup = std::function<bool(int color, double transparent, ColorPaint& out)>;

DrawnObject AssembleDrawnObject(const ObjectStyle& style, const ObjectFrame& frame,
                                const PaintLookup& paint);

// Paint order: ascending layer, then ascending index (a later declaration draws
// on top of an earlier one at the same layer).
void SortDrawn(std::vector<DrawnObject>& objects);

// ---------------------------------------------------------------------------
// Frame sources
//
// What one instant of a score looks like, independent of how the numbers were
// obtained. The playback modes are the implementations of this interface:
//
//   ChartSource  program mode -- the text is parsed once into a Chart, and every
//                frame evaluates the curves and the objects' parameters. Fast
//                enough for editing, and the only mode where a plugin or an
//                animateParameter track takes effect without recompiling.
//   TableSource  table mode -- a compiled .wmb, i.e. lookup plus interpolation.
//                No parsing, no curve evaluation, no plugin: what the score meant
//                when it was compiled is what plays, on any machine.
//
// Both must agree; `--diff` measures the gap.
// ---------------------------------------------------------------------------
class FrameSource {
public:
    virtual ~FrameSource() = default;

    // "program" / "table": for --check, --diff and the panel's status line.
    virtual const wchar_t* ModeName() const = 0;

    virtual double DurationMs() const = 0;
    virtual bool   Looping() const = 0;
    virtual double AudioOffsetMs() const = 0;

    virtual double LayerOf(int windowIndex) const = 0;
    // The window's declared geometry at t=0. False when the score says nothing.
    virtual bool   InitialRect(int windowIndex, platform::Rect& out) const = 0;

    virtual bool   HasObjects() const = 0;
    virtual ChartSample Sample(double ms, int windowIndex) const = 0;
    // Everything window `windowIndex` paints at ms, ascending by layer then index.
    virtual std::vector<DrawnObject> ObjectsAt(double ms, int windowIndex) const = 0;

    // Stacking order of the given windows, bottom first: bigger layer higher, and
    // at equal layer the smaller index higher.
    std::vector<int> Stack(const std::vector<int>& indices) const;
};

class ChartSource final : public FrameSource {
public:
    explicit ChartSource(const Chart* chart) : chart_(chart) {}

    const wchar_t* ModeName() const override { return L"program"; }
    double DurationMs() const override { return chart_ ? chart_->durationMs : 0.0; }
    bool   Looping() const override { return chart_ && chart_->loop; }
    double AudioOffsetMs() const override { return chart_ ? chart_->audioOffsetMs : 0.0; }
    double LayerOf(int windowIndex) const override;
    bool   InitialRect(int windowIndex, platform::Rect& out) const override;
    bool   HasObjects() const override { return chart_ && !chart_->objects.empty(); }
    ChartSample Sample(double ms, int windowIndex) const override;
    std::vector<DrawnObject> ObjectsAt(double ms, int windowIndex) const override;

    const Chart* chart() const { return chart_; }

private:
    const Chart* chart_ = nullptr;
};

class TableSource final : public FrameSource {
public:
    explicit TableSource(const CompiledChart* chart) : chart_(chart) {}

    const wchar_t* ModeName() const override { return L"table"; }
    double DurationMs() const override { return chart_ ? chart_->durationMs : 0.0; }
    bool   Looping() const override { return chart_ && chart_->loop; }
    double AudioOffsetMs() const override { return 0.0; }   // baked into the rows
    double LayerOf(int windowIndex) const override;
    bool   InitialRect(int windowIndex, platform::Rect& out) const override;
    bool   HasObjects() const override { return chart_ && !chart_->objectTable.empty(); }
    ChartSample Sample(double ms, int windowIndex) const override;
    std::vector<DrawnObject> ObjectsAt(double ms, int windowIndex) const override;

    const CompiledChart* chart() const { return chart_; }

private:
    const CompiledChart* chart_ = nullptr;
};

} // namespace wmove