#pragma once

// OS-neutral value types shared by every layer. Nothing here may include a
// platform header: chart / compiled / player only ever see these.

#include <cstdint>
#include <string>

namespace wmove {
namespace platform {

// Integer point in virtual-screen pixels. Matches the historical POINT field
// names so call sites read the same as before.
struct Point {
    int x = 0;
    int y = 0;
};

struct Size {
    int cx = 0;
    int cy = 0;
};

// Half-open rectangle: right / bottom are exclusive, like Win32 RECT.
struct Rect {
    int left = 0;
    int top = 0;
    int right = 0;
    int bottom = 0;

    int Width() const { return right - left; }
    int Height() const { return bottom - top; }
    bool Empty() const { return right <= left || bottom <= top; }
    Point TopLeft() const { return Point{left, top}; }
    Size  Extent() const { return Size{Width(), Height()}; }
    Rect  Offset(int dx, int dy) const {
        return Rect{left + dx, top + dy, right + dx, bottom + dy};
    }
};

inline bool operator==(const Rect& a, const Rect& b) {
    return a.left == b.left && a.top == b.top && a.right == b.right && a.bottom == b.bottom;
}

// Straight alpha, 0 = transparent, 255 = opaque.
struct Rgba {
    std::uint8_t r = 0;
    std::uint8_t g = 0;
    std::uint8_t b = 0;
    std::uint8_t a = 255;
};

constexpr Rgba MakeRgba(std::uint8_t r, std::uint8_t g, std::uint8_t b,
                        std::uint8_t a = 255) {
    return Rgba{r, g, b, a};
}

} // namespace platform
} // namespace wmove