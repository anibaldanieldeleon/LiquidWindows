// Where glass and screen reads go: plain arithmetic, checked at every display scale by test/layout_check.cc.
#pragma once
#include <windows.h>

#include <algorithm>
#include <cmath>
#include <vector>

namespace lw {

// One piece of glass in screen pixels. The app gives it in device-independent pixels from its client area's top
// left; no width or height means to the client area's edge. Each edge is rounded by itself, as the UI kits round
// theirs, so two pieces that touch in the app touch on the screen at 125% too.
inline RECT PieceOn(const RECT& client, float scale, float x, float y, float width, float height) {
    const auto px = [scale](float dips) { return static_cast<LONG>(std::lround(dips * scale)); };
    return { client.left + px(x), client.top + px(y), width > 0 ? client.left + px(x + width) : client.right,
             height > 0 ? client.top + px(y + height) : client.bottom };
}

// The size of one read of `area`, when a read may be at most `most` big.
inline SIZE TileSize(const RECT& area, SIZE most) {
    return { std::min(area.right - area.left, most.cx), std::min(area.bottom - area.top, most.cy) };
}

// Covers `area` with reads of that one size. The last in a row or column overlaps its neighbour instead of being
// smaller: every other size would need a magnifier window of its own.
inline std::vector<RECT> Tiles(const RECT& area, SIZE most) {
    std::vector<RECT> tiles;
    const SIZE size = TileSize(area, most);
    if (size.cx <= 0 || size.cy <= 0) return tiles;
    for (LONG y = area.top; y < area.bottom; y += size.cy) {
        const LONG top = std::min(y, area.bottom - size.cy);
        for (LONG x = area.left; x < area.right; x += size.cx) {
            const LONG left = std::min(x, area.right - size.cx);
            tiles.push_back({ left, top, left + size.cx, top + size.cy });
        }
    }
    return tiles;
}

// The part of `area` worth reading around `glass`. Where one read of `most` holds the glass, only that much,
// centered on it: tiles take longer, and what lies around the glass is not worth that.
inline RECT WorthReading(const RECT& area, const RECT& glass, SIZE most) {
    RECT worth = area;
    if (glass.right - glass.left <= most.cx) {
        worth.left = (glass.left + glass.right - most.cx) / 2;
        worth.right = worth.left + most.cx;
    }
    if (glass.bottom - glass.top <= most.cy) {
        worth.top = (glass.top + glass.bottom - most.cy) / 2;
        worth.bottom = worth.top + most.cy;
    }
    RECT out{};
    IntersectRect(&out, &area, &worth);
    return out;
}

}  // namespace lw
