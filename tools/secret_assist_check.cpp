// The rules of the secret-finding assist that need no game (src/game/secret_assist.h), run on this machine with no window, game or disc: the end of the
// chain of links behind a relay (one root, several, a chain of two, a loop, a diamond, nothing behind it, a chain cut by its depth), the words for where a
// point is from Buffy (every side, another floor, right here), the nearest of several, and the text of the pause screen's line (secrets left, none shown,
// some not there yet, all found). Prints PASS or FAIL for each check. tools/check_secret_assist.sh builds and runs it.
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
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
