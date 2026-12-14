// The rules of the secret-finding assist that need no game (src/game/secret_assist.h), run on this machine with no window, game or disc: the end of the
// chain of links behind a relay (one root, several, a chain of two, a loop, a diamond, nothing behind it, a chain cut by its depth). Prints PASS or FAIL
// for each check. tools/check_secret_assist.sh builds and runs it.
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
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
