// The secret-finding assist (src/game/secrets.cpp), the parts that need no game: plain functions, so that tools/secret_assist_check.cpp can run
// them on this machine with no window, game or disc.
//
// A level's secret is an ISecretCounter, a logic object that is counted when something else fires it: its activator (a crystal, an elixir, a trigger
// volume, a kick, a door, a breakable). What the player has to reach is the activator, not the counter, which sits wherever the level's maker put it.
// Some activators are relays (ITriggerMulti) that something else fires; for those the thing to reach is the end of the chain behind it.
#pragma once
#include <algorithm>
#include <cmath>
#include <cstdint>
#include <functional>
#include <string>
#include <vector>

namespace secretassist {

// The ends of the chain of links that leads to `start`: what fires `start`, what fires that, and so on, up to the objects nothing fires. `into(n)` gives
// the objects that link to n. An object met twice is followed once, so a loop is cut (a loop with no way in has no end, and gives none); a chain longer
// than max_depth is cut there and the objects it reached are listed as they stand. `start` itself is never an end. Each root is listed once, in the order
// the walk meets them (breadth first).
inline std::vector<uint32_t> ChainRoots(uint32_t start, const std::function<std::vector<uint32_t>(uint32_t)>& into, int max_depth = 8) {
    std::vector<uint32_t> roots, seen{start}, level{start};
    auto met = [&](uint32_t n) {
        for (uint32_t s : seen)
            if (s == n) return true;
        return false;
    };
    for (int depth = 0; depth < max_depth && !level.empty(); depth++) {
        std::vector<uint32_t> next;
        for (uint32_t n : level) {
            const std::vector<uint32_t> from = into(n);
            if (from.empty() && n != start) roots.push_back(n);
            for (uint32_t f : from) {
                if (met(f)) continue;
                seen.push_back(f);
                next.push_back(f);
            }
        }
        level = std::move(next);
    }
    roots.insert(roots.end(), level.begin(), level.end());  // cut by the depth: as far as it went
    return roots;
}

// ---- where a secret is from Buffy, in words. Units are the game's (about an inch; Buffy is 65 tall), never shown.

struct Vec3 {
    float x = 0, y = 0, z = 0;
};

// a vector from Buffy to a point, in her own frame: right and ahead along the ground, up (the game's y is up)
struct Rel {
    float right = 0, ahead = 0, up = 0;
};

// Buffy's heading is the unit vector (fx, fz) on the ground; the game's frame is left handed (x right, y up, z ahead), so right is (fz, -fx).
inline Rel Relative(const Vec3& from, float fx, float fz, const Vec3& to) {
    const float dx = to.x - from.x, dz = to.z - from.z;
    return {dx * fz - dz * fx, dx * fx + dz * fz, to.y - from.y};
}

inline float Horizontal(const Rel& r) { return std::sqrt(r.right * r.right + r.ahead * r.ahead); }
inline float Distance(const Rel& r) { return std::sqrt(r.right * r.right + r.ahead * r.ahead + r.up * r.up); }

// closer than this on the ground is "right here" (a couple of Buffys), and a height difference of this much is another floor
constexpr float kHere = 130.0f;
constexpr float kStorey = 120.0f;

// "ahead", "ahead-left", "left", "behind-left", "behind", ... then ", above" or ", below" for another floor. Very near on the ground: "right here",
// "above you" or "below you".
inline std::string Direction(const Rel& r) {
    static const char* const kSector[8] = {"ahead", "ahead-right", "right", "behind-right", "behind", "behind-left", "left", "ahead-left"};
    const bool above = r.up >= kStorey, below = r.up <= -kStorey;
    if (Horizontal(r) < kHere) return above ? "above you" : below ? "below you" : "right here";
    const float degrees = std::atan2(r.right, r.ahead) * (180.0f / 3.14159265f);  // 0 ahead, 90 right
    const int sector = (int(std::floor(degrees / 45.0f + 0.5f)) % 8 + 8) % 8;
    std::string s = kSector[sector];
    if (above) s += ", above";
    if (below) s += ", below";
    return s;
}

// the nearest of the points (straight line, up and down counted), -1 for none
inline int Nearest(const std::vector<Rel>& points) {
    int best = -1;
    for (size_t i = 0; i < points.size(); i++)
        if (best < 0 || Distance(points[i]) < Distance(points[size_t(best)])) best = int(i);
    return best;
}

// ---- the pause screen's lines under "Secrets Found: n/m"
//   total and found are the game's own count (what the line above says); hidden: how many of those left have an activator that is not there yet (a pickup
//   that appears after something happens); nearest: Direction() of the nearest one that is there, "" when none has a place to point at
struct HintInput {
    int total = 0;  // 0: the level has no secrets, and no lines
    int found = 0;
    int hidden = 0;
    std::string nearest;
};

// "2 left here" and "nearest ahead-left" (the pause screen has room for short lines only, so one thought to a line), and for the ones not there yet "1 more
// appears after" and "something happens"; "All secrets found here" when there are none left. Never more left than the game's own count says: the hidden
// ones are at most those left.
inline std::vector<std::string> HintLines(const HintInput& h) {
    std::vector<std::string> lines;
    if (h.total <= 0) return lines;
    const int left = h.total - h.found;
    if (left <= 0) return {"All secrets found here"};
    const int hidden = std::min(std::max(h.hidden, 0), left), shown = left - hidden;
    if (shown > 0) {
        lines.push_back(std::to_string(shown) + " left here");
        if (!h.nearest.empty()) lines.push_back("nearest " + h.nearest);
    }
    if (hidden > 0) {
        lines.push_back(std::to_string(hidden) + " more " + (hidden == 1 ? "appears" : "appear") + " after");
        lines.push_back("something happens");
    }
    return lines;
}

}  // namespace secretassist
