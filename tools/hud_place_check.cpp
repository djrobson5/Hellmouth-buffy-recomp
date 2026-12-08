// The rules that place the HUD in a wide frame (src/game/hud_place.h), run on this machine with no window, game or settings file: an
// object in the left part goes to the left edge, one in the right part to the right edge, one that reaches across the middle (the TIP box
// and subtitles are never HUD objects, but a banner would) or is wide stays centred, every draw of an object moves the same way even
// where its own extent is on the other side, a draw as wide as the frame is not moved, nothing moves with widescreen off, and the HUD
// item's viewport lands inside the quad of its ring, the same way. Prints PASS or FAIL for each check.
// tools/check_hud_place.sh builds and runs it.
#include <cmath>
#include <cstdio>
#include <string>

#include "game/hud_place.h"

using namespace hudplace;

namespace {

int g_fail = 0, g_pass = 0;
void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    (ok ? g_pass : g_fail)++;
}
void Check(bool ok, const std::string& what) { Check(ok, what.c_str()); }

constexpr float kW = 640;
constexpr float k169 = 0.75f;                     // (4/3) / (16/9)
const float kUltra = (4.0f / 3.0f) / (21.0f / 9);  // 0.5714

bool Near(float a, float b) { return std::fabs(a - b) < 1e-3f; }
float At(const Placement& p, float x) { return p.a * x + p.b; }
bool Identity(const Placement& p) { return p.a == 1 && p.b == 0; }

}  // namespace

int main() {
    // how an object is decided, from its extent
    Check(Decide(28, 236, kW, k169) == Mode::Left, "the player's bars (28 to 236, as the game draws them): left");
    Check(Decide(440, 612, kW, k169) == Mode::Right, "an object in the right part (440 to 612): right");
    Check(Decide(280, 360, kW, k169) == Mode::Centre, "an object across the middle (280 to 360): centred");
    Check(Decide(84, 596, kW, k169) == Mode::Centre, "a banner like the TIP box (84 to 596, 80% wide): centred");
    Check(Decide(30, 330, kW, k169) == Mode::Centre, "an object 300 wide that reaches past the middle (30 to 330): centred");
    Check(Decide(1e30f, -1e30f, kW, k169) == Mode::Centre, "no extent (nothing drawn yet): centred");
    {
        float left_limit = kW * (0.5f - kMiddleMargin), right_limit = kW * (0.5f + kMiddleMargin);
        Check(Decide(left_limit - 100, left_limit, kW, k169) == Mode::Left, "ending exactly at the left limit: left");
        Check(Decide(left_limit - 100, left_limit + 1, kW, k169) == Mode::Centre, "ending 1 pixel past the left limit: centred");
        Check(Decide(right_limit, right_limit + 100, kW, k169) == Mode::Right, "starting exactly at the right limit: right");
        Check(Decide(right_limit - 1, right_limit + 100, kW, k169) == Mode::Centre, "starting 1 pixel before the right limit: centred");
        float max = kPieceMax * kW;
        Check(Decide(0, max - 1, kW, k169) == Mode::Left && Decide(0, max, kW, k169) == Mode::Centre,
              "an object up to the width limit is a corner's, one as wide as the limit is not");
        Check(Decide(kW - (max - 1), kW, kW, k169) == Mode::Right, "the same limit on the right");
    }
    Check(Decide(28, 236, kW, 1.0f) == Mode::Centre && Decide(440, 612, kW, 1.0f) == Mode::Centre,
          "f = 1 (widescreen off, the front end, a movie): every object is centred, which moves nothing");
    Check(Decide(28, 236, kW, kUltra) == Mode::Left && Decide(440, 612, kW, kUltra) == Mode::Right, "21:9: the same sides");

    // how a draw is placed
    {
        Placement p = Place(28, 92, kW, k169, Mode::Left);
        Check(Near(p.a, k169) && Near(p.b, 0), "left: the squeeze unchanged, the gap from the edge kept (b = 0)");
        Check(Near(At(p, 28), 21) && Near(At(p, 92), 69), "left: 28 to 92 lands at 21 to 69 of the wide frame, 0.75 times its size");
        p = Place(460, 620, kW, k169, Mode::Right);
        Check(Near(p.a, k169) && Near(p.b, kW * (1 - k169)), "right: b = w * (1 - f)");
        Check(Near(kW - At(p, 620), k169 * (kW - 620)) && Near(At(p, 620) - At(p, 460), k169 * 160),
              "right: keeps its gap from the right edge, times f, and its shape");
        Check(Near(At(p, kW), kW), "right: the frame's right end maps to the wide frame's right end");
        p = Place(280, 360, kW, k169, Mode::Centre);
        Check(Near(p.a, k169) && Near(p.b, kW / 2 * (1 - k169)) && Near(At(p, 320), kW / 2), "centred: the middle stays the middle");
        Check(Identity(Place(0, kW, kW, k169, Mode::Left)) && Identity(Place(0, kW, kW, k169, Mode::Right)) &&
                  Identity(Place(0, kW, kW, k169, Mode::Centre)),
              "a draw as wide as the frame (0 to 640): not moved, in any mode");
        Check(Identity(Place(10, 10 + kWide * kW, kW, k169, Mode::Left)), "a draw 90% of the frame wide: not moved");
        Check(!Identity(Place(10, 9 + kWide * kW, kW, k169, Mode::Left)), "a draw just under 90%: placed");
        Check(Identity(Place(20, 180, kW, 1.0f, Mode::Left)) && Identity(Place(460, 620, kW, 1.0f, Mode::Right)),
              "f = 1: nothing is moved, in any mode");
        Placement u = Place(460, 620, kW, kUltra, Mode::Right);
        Check(Near(At(u, kW), kW) && Near(u.a, kUltra), "21:9: a right object's right end at the wide frame's right end");
        Check(Near(Place(280, 360, kW, kUltra, Mode::Centre).b, kW / 2 * (1 - kUltra)), "21:9: the centre stays the middle");
    }

    // an object's draws move together, whatever each one's own extent
    {
        // the pieces of an object that crosses the middle: caps at both ends and slices between (the TIP box was drawn like this)
        struct P { float x0, x1; };
        const P pieces[] = {{84, 116}, {116, 124}, {300, 308}, {340, 348}, {556, 564}, {564, 596}};
        Tracker t;
        t.Begin();
        for (const P& p : pieces) t.Add(p.x0, p.x1, kW);
        t.End(1.0);
        Mode m = t.Current(kW, k169);
        bool same = true;
        for (const P& p : pieces) same = same && Near(Place(p.x0, p.x1, kW, k169, m).b, Place(84, 116, kW, k169, m).b);
        Check(m == Mode::Centre && same, "an object across the middle: all its pieces centred together, though the first is in the left part");
        // an object in the left part, one of whose pieces ends right of the limit as drawn on its own: still all left
        Tracker l;
        l.Begin();
        for (const P& p : {P{28, 92}, P{74, 236}, P{150, 296}}) l.Add(p.x0, p.x1, kW);
        l.End(1.0);
        Check(l.Current(kW, k169) == Mode::Left, "an object whose parts all end before the middle: left");
        Check(Decide(150, 296, kW, k169) == Mode::Left && Decide(250, 304, kW, k169) == Mode::Centre, "(a piece that ends past the limit on its own would be centred)");
        Tracker mix;
        mix.Begin();
        for (const P& p : {P{28, 92}, P{250, 304}}) mix.Add(p.x0, p.x1, kW);
        mix.End(1.0);
        Check(mix.Current(kW, k169) == Mode::Centre, "...so an object with such a piece is centred as a whole, not torn");
    }

    // an object followed from frame to frame
    {
        Tracker t;
        Check(t.Current(kW, k169) == Mode::Centre, "tracker: an object not seen yet is centred");
        t.Begin();
        t.Add(28, 236, kW);
        Check(t.Current(kW, k169) == Mode::Centre, "tracker: still centred while its first frame is being drawn");
        t.End(0.016);
        Check(t.Current(kW, k169) == Mode::Left, "tracker: the next frame places it left");
        t.Begin();
        t.Add(28, 120, kW);  // the bar has shrunk
        t.Add(0, kW, kW);    // a fade over the whole frame is not part of it
        t.End(0.033);
        Check(t.Current(kW, k169) == Mode::Left && Near(t.known.x1, 236), "tracker: it keeps the side, and a full width draw is not counted");
        t.Begin();
        t.End(0.05);
        Check(t.Current(kW, k169) == Mode::Left, "tracker: a frame with nothing drawn changes nothing");
        // a pause: nothing is drawn for seconds, and the first frame after it is placed as before, not centred for a frame
        Check(t.Current(kW, k169) == Mode::Left, "tracker: after a pause the first frame is still placed left (nothing is known to have changed)");
        t.Begin();
        t.Add(28, 236, kW);
        t.End(5.0);
        Check(t.Current(kW, k169) == Mode::Left && Near(t.known.x0, 28) && Near(t.known.x1, 236), "tracker: drawn the same after the gap: the same");
        t.Begin();
        t.Add(450, 600, kW);  // later, something else is in its place
        t.End(10.0);
        Check(t.Current(kW, k169) == Mode::Right && Near(t.known.x0, 450) && Near(t.known.x1, 600),
              "tracker: what it draws after a gap of more than 0.5 s replaces what it knew");
        t.Begin();
        t.Add(30, 100, kW);  // within 0.5 s: added to what it drew, so the object now reaches across
        t.End(10.2);
        Check(t.Current(kW, k169) == Mode::Centre, "tracker: within 0.5 s a new extent is added to what it knew");
        Tracker w;
        w.Begin();
        w.Add(0, kW, kW);
        w.End(1.0);
        Check(w.Current(kW, k169) == Mode::Centre && w.known.Empty(), "tracker: an object that only drew full width draws has no extent: centred");
    }

    // the HUD item's viewport and its ring's quad
    {
        struct Ring { uint32_t x, w; Mode mode; };
        const Ring rings[] = {{40, 100, Mode::Left}, {500, 110, Mode::Right}, {300, 40, Mode::Centre}, {13, 77, Mode::Left}, {527, 89, Mode::Right},
                              {40, 100, Mode::Centre}, {500, 110, Mode::Centre}};
        for (float f : {k169, kUltra}) {
            for (const Ring& ring : rings) {
                // the quad Context_ClearDepthRect draws over the rectangle, and the viewport the game sets on it, in the same object
                Placement q = Place(float(ring.x), float(ring.x + ring.w), kW, f, ring.mode);
                Span v = PlaceViewport(ring.x, ring.w, 640, f, ring.mode);
                const float qleft = At(q, float(ring.x)), qright = At(q, float(ring.x + ring.w));
                bool inside = float(v.x) >= qleft - 1e-3f && float(v.x + v.width) <= qright + 1e-3f && v.width >= 1;
                bool tight = float(v.x) - qleft < 1.0f && qright - float(v.x + v.width) < 1.0f;  // within the pixels it lands between
                Check(v.moved && inside && tight,
                      std::string("viewport ") + std::to_string(ring.x) + "+" + std::to_string(ring.w) + " f " + std::to_string(f).substr(0, 5) + " " +
                          Name(ring.mode) + ": inside its quad, to within a pixel");
            }
        }
        const float f = k169;
        Span left = PlaceViewport(40, 100, 640, f, Mode::Left), right = PlaceViewport(500, 110, 640, f, Mode::Right);
        Check(left.x == uint32_t(std::ceil(f * 40)) && left.x + left.width == uint32_t(std::floor(f * 140)), "viewport of a left ring: at its quad at the left edge (b = 0)");
        Check(right.x >= 500 * f + kW * (1 - f) - 1e-3f && right.x + right.width <= 610 * f + kW * (1 - f) + 1e-3f && right.x > left.x + left.width,
              "viewport of a right ring: at the right edge, right of the left one");
        const float b = kW / 2 * (1 - f);
        Span centre = PlaceViewport(40, 100, 640, f, Mode::Centre);
        Check(centre.x == uint32_t(std::ceil(f * 40 + b)) && centre.x + centre.width == uint32_t(std::floor(f * 140 + b)),
              "viewport of a centred ring: the centred formula it had before");
        Check(!PlaceViewport(0, 640, 640, f, Mode::Left).moved, "a viewport as wide as the frame: left alone");
        Check(!PlaceViewport(40, 100, 640, 1.0f, Mode::Left).moved, "a viewport in a 4:3 frame: left alone");
    }

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
