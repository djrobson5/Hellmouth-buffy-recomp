// Where the HUD goes in a wide frame (src/game/widescreen.cpp), as plain functions so that tools/hud_place_check.cpp can run them.
//
// The game draws its 2D for a 4:3 frame, 640 pixels wide here. In widescreen it is squeezed by f = (4/3) / (the frame's aspect), and the
// default is to centre it: x' = f * x + w / 2 * (1 - f). With "HUD at the screen edges", each HUD object (the player's bars, the weapon
// panel, ...: one object draws a number of quads and glyphs, which have to move together) is looked at as a whole. One that sits wholly
// in the left part of the frame keeps its gap from the left edge (b = 0), one wholly in the right part keeps its gap from the right edge
// (b = w * (1 - f)), and one that reaches across the middle stays centred. Its pieces keep their shape either way (the same f).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>

namespace hudplace {

// the left part is what ends at least this much of the frame's width left of its middle, the right part what starts at least this much
// right of it: the margin keeps what only touches the middle with the centre
constexpr float kMiddleMargin = 0.03f;
// an object wider than this share of the frame is not a corner's (a banner across the screen)
constexpr float kPieceMax = 0.45f;
// a draw this wide or wider (fades, letterbox, full screen passes) is not placed at all, and is not part of an object's extent either:
// gpu::SqueezeScreenX's rule as well
constexpr float kWide = 0.9f;

// what an object is placed as: State::screen_hud holds it for the draws of the object
enum class Mode : uint32_t { Centre = 0, Left = 1, Right = 2 };

// how an object with this extent (x0 to x1 on a frame w wide, f the squeeze, 1 for a 4:3 frame) is placed; no extent (x0 > x1) is centred
inline Mode Decide(float x0, float x1, float w, float f) {
    if (!(f < 1.0f) || !(w > 0) || x0 > x1 || x1 - x0 >= kPieceMax * w) return Mode::Centre;
    if (x1 <= w * (0.5f - kMiddleMargin)) return Mode::Left;
    if (x0 >= w * (0.5f + kMiddleMargin)) return Mode::Right;
    return Mode::Centre;
}

struct Placement {
    float a = 1, b = 0;  // x' = a * x + b
};

// a draw of an object placed as `mode`, with the extent x0 to x1 on a frame w wide: what gpu::g_screen_space_place sets. A draw as wide as
// the frame is left as it is, and so is everything in a 4:3 frame
inline Placement Place(float x0, float x1, float w, float f, Mode mode) {
    if (!(f < 1.0f) || !(w > 0) || x1 - x0 >= kWide * w) return {1, 0};
    switch (mode) {
        case Mode::Left: return {f, 0};
        case Mode::Right: return {f, w * (1 - f)};
        default: return {f, w / 2 * (1 - f)};
    }
}

inline const char* Name(Mode mode) {
    switch (mode) {
        case Mode::Left: return "left edge";
        case Mode::Right: return "right edge";
        default: return "centred";
    }
}

// The HUD item's small 3D view: a viewport on the pixels x to x + width of the frame, in the object that draws the 2D quad over the same
// rectangle, so it takes that object's mode. x' = a * x + b, the left end rounded up and the right end down, so that it stays inside
// the quad where that lands between pixels (at least 1 wide). A viewport as wide as the frame, or a 4:3 frame, is left as it is.
struct Span {
    uint32_t x, width;
    bool moved;
};
inline Span PlaceViewport(uint32_t x, uint32_t width, uint32_t frame_w, float f, Mode mode) {
    if (!(f < 1.0f) || float(width) >= kWide * float(frame_w)) return {x, width, false};
    const Placement p = Place(float(x), float(x + width), float(frame_w), f, mode);
    const uint32_t left = uint32_t(std::ceil(p.a * float(x) + p.b)), right = uint32_t(std::floor(p.a * float(x + width) + p.b));
    return {left, right > left ? right - left : 1, true};
}

// the horizontal extent of what an object drew, from its draws' extents (draws as wide as the frame are not counted)
struct Extent {
    float x0 = 1e30f, x1 = -1e30f;
    bool Empty() const { return x0 > x1; }
    void Add(float a, float b) {
        x0 = std::min(x0, a);
        x1 = std::max(x1, b);
    }
    void Merge(const Extent& o) {
        if (!o.Empty()) Add(o.x0, o.x1);
    }
};

// One HUD object as the game thread follows it from frame to frame. The game draws an object's quads one after the other, so where the
// object is isn't known until it has been drawn: each frame's draws are added up (Add) between Begin and End, and the next frame places the
// object by what the frames before it drew (Current). An object seen for the first time is centred for that one frame. What it drew
// stays in `known` for as long as it keeps being drawn, so a bar that grows and shrinks doesn't change side. It is kept through a gap
// too, a pause for one (the HUD is not drawn while the pause screen is up, and must not jump to the middle for a frame when the game goes
// on), but after a gap of kIdle seconds with nothing drawn what it draws next replaces it (it may be another thing in its place).
struct Tracker {
    static constexpr double kIdle = 0.5;
    Extent known, cur;
    double last = -1e30;
    void Begin() { cur = {}; }
    void Add(float x0, float x1, float w) {
        if (x1 - x0 < kWide * w) cur.Add(x0, x1);
    }
    void End(double now) {
        if (cur.Empty()) return;
        if (now - last > kIdle) known = cur;
        else known.Merge(cur);
        last = now;
    }
    Mode Current(float w, float f) const { return Decide(known.x0, known.x1, w, f); }
};

}  // namespace hudplace
