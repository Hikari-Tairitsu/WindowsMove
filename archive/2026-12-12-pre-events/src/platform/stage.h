#pragma once

// A stage: the chrome-less window the player draws chart content into.
//
// The player decides what is on screen, the backend owns the window: creating
// it, keeping its background cache, and serving WM_PAINT. A backend for another
// OS only has to implement Stage and hand a Canvas to the painter.

#include <memory>
#include <string>

#include "platform/canvas.h"
#include "platform/types.h"
#include "platform/window.h"

namespace wmove {
namespace platform {

class StagePainter {
public:
    virtual ~StagePainter() = default;

    // Paint the chart content. The backend has already drawn the stage
    // furniture (gradient, corner brackets, and the index number when there is
    // no content), and `canvas` already maps (0, 0) to the client origin.
    // `clientOrigin` is that origin in virtual-screen pixels, which screen-space
    // objects need in order to land at the right place.
    virtual void PaintContent(Canvas& canvas, Point clientOrigin) = 0;

    // False when the stage has nothing to show, so the placeholder number stays.
    virtual bool HasContent() const = 0;

    // Screen-space objects shift inside the client area whenever the window
    // moves, so the player asks for a synchronous repaint after a move.
    virtual bool RepaintsOnMove() const = 0;
};

class Stage {
public:
    virtual ~Stage() = default;

    // `index` is the chart window index, used for the accent colour and the
    // oversized number. The painter must outlive the stage.
    static std::unique_ptr<Stage> Create(int index, const Rect& frame,
                                         const std::wstring& title,
                                         StagePainter* painter);

    virtual WindowId Id() const = 0;
    // Client (0, 0) in virtual-screen coordinates.
    virtual Point ClientOrigin() const = 0;

    virtual void Show() = 0;
    // Invalidate and let the message loop repaint when it gets there.
    virtual void Repaint() = 0;
    // Invalidate and repaint before returning.
    virtual void RepaintNow() = 0;
};

} // namespace platform
} // namespace wmove