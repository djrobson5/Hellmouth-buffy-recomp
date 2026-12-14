// The rules of the secret-finding assist that need no game (src/game/secret_assist.h), run on this machine with no window, game or disc: the end of the
// chain of links behind a relay (one root, several, a chain of two, a loop, a diamond, nothing behind it, a chain cut by its depth), the words for where a
// point is from Buffy (every side, another floor, right here), the nearest of several, and the lines of the pause screen (secrets left, none shown,
// some not there yet, all found), how solid the edge arrow is at a distance, where on the frame's edge it sits and which way it points (a narrow and a wide
// frame), and its shape as rows of pixels. Prints PASS or FAIL for each check. tools/check_secret_assist.sh builds and runs it.
#include <cmath>
#include <cstdio>
#include <map>
#include <string>
#include <vector>

#include "game/secret_assist.h"

using namespace secretassist;

namespace {

int g_fail = 0, g_pass = 0;
void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    (ok ? g_pass : g_fail)++;
}

using Graph = std::map<uint32_t, std::vector<uint32_t>>;  // an object, and the objects that link to it

std::vector<uint32_t> Roots(const Graph& g, uint32_t start, int depth = 8) {
    return ChainRoots(start, [&](uint32_t n) {
        const auto it = g.find(n);
        return it == g.end() ? std::vector<uint32_t>() : it->second;
    }, depth);
}

bool Near(float a, float b) { return std::fabs(a - b) < 1e-3f; }
Rel At(float right, float ahead, float up = 0) { return {right, ahead, up}; }

}  // namespace

int main() {
    using V = std::vector<uint32_t>;
    Check(Roots({}, 1).empty(), "nothing links to the relay: no root (the relay itself is not one)");
    Check(Roots({{1, {2}}}, 1) == V{2}, "one object fires the relay: it is the root");
    Check(Roots({{1, {2, 3}}}, 1) == V{2, 3}, "two objects fire it: both are roots, in order");
    Check(Roots({{1, {2}}, {2, {3}}, {3, {4}}}, 1) == V{4}, "a chain of three: the far end");
    Check(Roots({{1, {2}}, {2, {3, 4}}, {4, {5}}}, 1) == V{3, 5}, "a branch: the end of each, nearest first");
    Check(Roots({{1, {2, 3}}, {2, {4}}, {3, {4}}}, 1) == V{4}, "a diamond: the end is listed once");
    Check(Roots({{1, {2}}, {2, {1}}}, 1).empty(), "a loop with no way in: no root, and it ends");
    Check(Roots({{1, {2}}, {2, {3}}, {3, {2, 4}}}, 1) == V{4}, "a loop with a way in: that way's end");
    Check(Roots({{1, {2}}, {2, {3}}, {3, {4}}, {4, {5}}}, 1, 3) == V{4}, "a chain cut by the depth: the object it reached");

    // where a point is, in words (the game's units: Buffy is about 65 tall, a room is a few hundred across)
    Check(Direction(At(0, 500)) == "ahead", "straight ahead: ahead");
    Check(Direction(At(500, 500)) == "ahead-right", "ahead and to the right: ahead-right");
    Check(Direction(At(-500, 500)) == "ahead-left", "ahead and to the left: ahead-left");
    Check(Direction(At(500, 0)) == "right", "to the right: right");
    Check(Direction(At(-500, 0)) == "left", "to the left: left");
    Check(Direction(At(0, -500)) == "behind", "behind: behind");
    Check(Direction(At(500, -500)) == "behind-right", "behind and to the right: behind-right");
    Check(Direction(At(-500, -500)) == "behind-left", "behind and to the left: behind-left");
    Check(Direction(At(120, 500)) == "ahead", "a little off to one side (14 degrees): still ahead");
    Check(Direction(At(300, 500)) == "ahead-right", "31 degrees: ahead-right, the sector's edge is at 22.5");
    Check(Direction(At(207, 500)) == "ahead" && Direction(At(208, 500)) == "ahead-right", "the edge between ahead and ahead-right is 22.5 degrees");
    Check(Direction(At(0, 500, 200)) == "ahead, above", "a floor up: ahead, above");
    Check(Direction(At(-500, 0, -200)) == "left, below", "a floor down: left, below");
    Check(Direction(At(0, 500, 119)) == "ahead" && Direction(At(0, 500, -119)) == "ahead", "less than a storey of height is not mentioned");
    Check(Direction(At(30, -40, 10)) == "right here", "within a couple of Buffys on the ground: right here");
    Check(Direction(At(30, -40, 300)) == "above you" && Direction(At(30, -40, -300)) == "below you", "close on the ground, far up or down: above you, below you");
    Check(Direction(At(0, 129.9f)) == "right here" && Direction(At(0, 131)) == "ahead", "right here ends at 130 on the ground");
    {
        // Buffy faces +z (heading 0, 1): right is +x. Facing +x: right is -z. Facing -z: right is -x.
        const Vec3 from{100, 0, 100};
        Rel r = Relative(from, 0, 1, {100 + 50, 10, 100 + 300});
        Check(Near(r.right, 50) && Near(r.ahead, 300) && Near(r.up, 10), "facing +z: a point at +x is to the right, +z ahead, up is up");
        r = Relative(from, 1, 0, {100 + 300, 0, 100 - 50});
        Check(Near(r.right, 50) && Near(r.ahead, 300), "facing +x: a point at -z is to the right");
        r = Relative(from, 0, -1, {100 - 50, 0, 100 - 300});
        Check(Near(r.right, 50) && Near(r.ahead, 300), "facing -z: a point at -x is to the right, -z ahead");
        r = Relative(from, 0.6f, 0.8f, {100 + 0.6f * 200, 0, 100 + 0.8f * 200});
        Check(Near(r.ahead, 200) && Near(r.right, 0), "a heading that is not an axis: a point along it is straight ahead");
    }

    // the nearest of several points, straight line with the height counted; none gives -1
    Check(Nearest({}) == -1, "no points: none is nearest");
    Check(Nearest({At(0, 500), At(0, 300), At(0, 900)}) == 1, "the nearest of three");
    Check(Nearest({At(300, 400), At(0, 500)}) == 0 && Nearest({At(0, 500), At(300, 400)}) == 0, "equal distance: the first");
    Check(Nearest({At(0, 100, 400), At(0, 350)}) == 1, "a point a floor up is farther than its ground distance says");

    // the lines under "Secrets Found"
    using L = std::vector<std::string>;
    Check(HintLines({0, 0, 0, ""}).empty(), "a level with no secrets: no lines");
    Check(HintLines({3, 3, 0, ""}) == L{"All secrets found here"}, "all found: says so");
    Check(HintLines({3, 4, 0, "left"}) == L{"All secrets found here"}, "found beyond the total: all found");
    Check(HintLines({3, 1, 0, "ahead-left"}) == L{"2 left here", "nearest ahead-left"}, "two left, the nearest one's direction");
    Check(HintLines({1, 0, 0, "behind"}) == L{"1 left here", "nearest behind"}, "one left");
    Check(HintLines({3, 1, 0, ""}) == L{"2 left here"}, "left but none has a place to point at: the count alone");
    Check(HintLines({3, 2, 1, ""}) == L({"1 more appears after", "something happens"}), "the last one is not there yet");
    Check(HintLines({4, 1, 3, ""}) == L({"3 more appear after", "something happens"}), "all of those left are not there yet");
    Check(HintLines({4, 1, 1, "left"}) == L({"2 left here", "nearest left", "1 more appears after", "something happens"}), "one to find now, one later");
    Check(HintLines({4, 1, 2, "right"}) == L({"1 left here", "nearest right", "2 more appear after", "something happens"}), "two later");
    Check(HintLines({3, 1, 9, ""}) == L({"2 more appear after", "something happens"}), "more hidden than the game's count has left: the count wins");
    Check(HintLines({3, 1, -2, "ahead"}) == L{"2 left here", "nearest ahead"}, "a negative hidden count is none");
    {
        size_t longest = 0;
        for (const std::string& s : HintLines({9, 0, 4, "behind-right, below"})) longest = std::max(longest, s.size());
        Check(longest <= 28, "no line of the longest case is long: the pause screen has room for about 26 letters");
    }
    // the arrow: how solid it is at a distance
    Check(Near(Fade(0), 0) && Near(Fade(kFadeNear), 0) && Near(Fade(kFadeNear - 50), 0), "the arrow is gone when Buffy is near");
    Check(Near(Fade(kFadeFar), 1) && Near(Fade(kFadeFar + 5000), 1), "the arrow is whole when she is far");
    {
        bool rising = true;
        for (float d = kFadeNear; d < kFadeFar; d += 5) rising = rising && Fade(d + 5) >= Fade(d);
        Check(rising && Fade((kFadeNear + kFadeFar) / 2) > 0.4f && Fade((kFadeNear + kFadeFar) / 2) < 0.6f, "in between it comes in smoothly, half way at the middle");
    }

    // where it sits on a 640 by 480 frame (a 4:3 one) and a 1138 by 480 one (16:9), and which way it points (0 right, pi/2 down, y is down)
    {
        const ArrowPlace r = PlaceOnEdge(100, 0, 640, 480, 20);
        Check(Near(r.x, 620) && Near(r.y, 240) && Near(r.angle, 0), "the secret to the right: the right edge, middle, pointing right");
        const ArrowPlace l = PlaceOnEdge(-5, 0, 640, 480, 20);
        Check(Near(l.x, 20) && Near(l.y, 240) && Near(std::fabs(l.angle), 3.14159265f), "to the left: the left edge, pointing left");
        const ArrowPlace u = PlaceOnEdge(0, -300, 640, 480, 20);
        Check(Near(u.x, 320) && Near(u.y, 20) && Near(u.angle, -1.5707963f), "above: the top edge, pointing up");
        const ArrowPlace d = PlaceOnEdge(0, 300, 640, 480, 20);
        Check(Near(d.x, 320) && Near(d.y, 460) && Near(d.angle, 1.5707963f), "below: the bottom edge, pointing down");
        const ArrowPlace c = PlaceOnEdge(1000, -1000, 640, 480, 20);
        Check(Near(c.y, 20) && c.x > 320 && c.x < 620 && Near(c.angle, -0.7853982f), "up and to the right: the top edge, on the way, 45 degrees up");
        const ArrowPlace w = PlaceOnEdge(100, 0, 1138, 480, 20);
        Check(Near(w.x, 1118) && Near(w.y, 240), "a wide frame: its own right edge, not the 4:3 area's");
        const ArrowPlace wl = PlaceOnEdge(-100, 0, 1138, 480, 20);
        Check(Near(wl.x, 20), "and its left edge");
        const ArrowPlace n = PlaceOnEdge(0, 0, 640, 480, 20);
        Check(Near(n.x, 320) && Near(n.y, 460) && Near(n.angle, 1.5707963f), "no way (straight ahead or behind): the bottom edge");
        const ArrowPlace s = PlaceOnEdge(30, 1, 640, 480, 20);
        Check(Near(s.x, 620) && s.y > 240 && s.y < 260, "a slight slope: still the right edge, just below the middle");
        bool inside = true;
        for (int i = 0; i < 360; i += 7) {
            const float a = float(i) * 3.14159265f / 180;
            const ArrowPlace p = PlaceOnEdge(std::cos(a), std::sin(a), 1138, 480, 20);
            inside = inside && p.x >= 20 - 1e-2f && p.x <= 1118 + 1e-2f && p.y >= 20 - 1e-2f && p.y <= 460 + 1e-2f;
        }
        Check(inside, "in every direction the arrow's middle is within the margin");
    }

    // its shape as rows of pixels
    {
        const ArrowShape shape;
        const ArrowPlace right{100, 100, 0};
        const std::vector<Run> runs = Rasterize(right, shape);
        int x0 = 1 << 30, x1 = -(1 << 30), y0 = 1 << 30, y1 = -(1 << 30);
        long area = 0;
        bool sorted = true;
        for (size_t i = 0; i < runs.size(); i++) {
            x0 = std::min(x0, runs[i].x0);
            x1 = std::max(x1, runs[i].x1);
            y0 = std::min(y0, runs[i].y);
            y1 = std::max(y1, runs[i].y);
            area += runs[i].x1 - runs[i].x0;
            if (i && runs[i].y < runs[i - 1].y) sorted = false;
        }
        Check(!runs.empty() && sorted, "an arrow has rows, top to bottom");
        Check(x1 - x0 >= int(shape.length) - 2 && x1 - x0 <= int(shape.length) + 2, "pointing right, it is as long as it is");
        Check(y1 - y0 + 1 >= int(shape.head_half * 2) - 1 && y1 - y0 + 1 <= int(shape.head_half * 2) + 2, "and as tall as its head");
        // the head's tip is at the right: the column of its last pixels is narrower than the base of the head
        int tip_rows = 0, base_rows = 0;
        for (const Run& r : runs) {
            if (r.x1 >= x1 - 1) tip_rows++;
            if (r.x0 <= int(100 - shape.length / 2 + 1)) base_rows++;
        }
        Check(tip_rows <= 4 && base_rows >= 5 && base_rows <= int(shape.shaft_half * 2) + 2, "the point is at the right end, the shaft's end at the left");
        const long expected = long(shape.head * shape.head_half) + long((shape.length - shape.head) * shape.shaft_half * 2);
        Check(std::labs(area - expected) < expected / 8, "its area is the head triangle and the shaft");
        // the same arrow pointing down is the same shape turned: as tall as the first was wide
        const std::vector<Run> down = Rasterize({100, 100, 1.5707963f}, shape);
        int dy0 = 1 << 30, dy1 = -(1 << 30);
        long darea = 0;
        for (const Run& r : down) {
            dy0 = std::min(dy0, r.y);
            dy1 = std::max(dy1, r.y);
            darea += r.x1 - r.x0;
        }
        Check(dy1 - dy0 + 1 >= int(shape.length) - 2 && dy1 - dy0 + 1 <= int(shape.length) + 3 && std::labs(darea - area) < area / 10, "turned to point down: as tall as it was long, the same area");
        // a fatter outline (grow) covers the arrow
        const std::vector<Run> grown = Rasterize(right, shape, 2);
        long garea = 0;
        for (const Run& r : grown) garea += r.x1 - r.x0;
        Check(garea > area + 100, "an outline grown by 2 pixels is larger all round");
    }
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
