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

// ---- the edge arrow
// how solid the arrow is at this distance (straight line, game units): gone within kFadeNear, whole from kFadeFar on, between them it comes in smoothly
constexpr float kFadeNear = 150.0f;
constexpr float kFadeFar = 450.0f;
inline float Fade(float distance) {
    const float t = std::clamp((distance - kFadeNear) / (kFadeFar - kFadeNear), 0.0f, 1.0f);
    return t * t * (3.0f - 2.0f * t);
}

// Where the arrow sits and which way it points. The frame is w by h square pixels (y down). (dx, dy) is the way to the secret on the screen from the middle
// of the frame (camera right, camera down, whatever the depth: a secret behind the camera points the way to turn). The arrow's middle is where that ray leaves
// the frame inset by `margin`, and it points along the ray. With no way (straight ahead or straight behind) it sits at the bottom edge pointing down.
struct ArrowPlace {
    float x = 0, y = 0;  // the arrow's middle
    float angle = 0;     // the way it points, radians: 0 to the right, pi/2 down (y is down)
};
inline ArrowPlace PlaceOnEdge(float dx, float dy, float w, float h, float margin) {
    float len = std::sqrt(dx * dx + dy * dy);
    if (len < 1e-3f) {  // straight ahead or behind: no side to be on, the bottom
        dx = 0;
        dy = 1;
        len = 1;
    }
    const float ux = dx / len, uy = dy / len, hw = w / 2 - margin, hh = h / 2 - margin;
    float t = 1e30f;
    if (std::fabs(ux) > 1e-6f) t = std::min(t, hw / std::fabs(ux));
    if (std::fabs(uy) > 1e-6f) t = std::min(t, hh / std::fabs(uy));
    return {w / 2 + ux * t, h / 2 + uy * t, std::atan2(uy, ux)};
}

// The arrow's shape, pointing along +x with its middle at the origin: a head (a triangle, base at x = length / 2 - head) and a shaft (a rectangle) behind it.
struct ArrowShape {
    float length = 30, head = 14, head_half = 10, shaft_half = 3.5f;
};
struct Run {
    int y, x0, x1;  // pixels x0 up to x1 (exclusive) of the row y
};
namespace detail {
struct P {
    float x, y;
};
// where the row's middle line y cuts the convex polygon: false when it does not
inline bool Cut(const P* poly, int n, float y, float& x0, float& x1) {
    x0 = 1e30f;
    x1 = -1e30f;
    for (int i = 0; i < n; i++) {
        const P a = poly[i], b = poly[(i + 1) % n];
        if ((a.y <= y) == (b.y <= y)) continue;
        const float x = a.x + (y - a.y) * (b.x - a.x) / (b.y - a.y);
        x0 = std::min(x0, x);
        x1 = std::max(x1, x);
    }
    return x0 <= x1;
}
}  // namespace detail

// The pixels of the arrow as rows: for each pixel row its centre crosses, the run of pixels whose centres are inside (head and shaft joined where they
// meet). `grow` fattens the shape on every side by that many pixels (for an outline behind it). Rows run top to bottom.
inline std::vector<Run> Rasterize(const ArrowPlace& at, const ArrowShape& s, float grow = 0) {
    using detail::P;
    const float l = s.length / 2 + grow, hb = s.length / 2 - s.head, hh = s.head_half + grow, sh = s.shaft_half + grow;
    const P head[3] = {{l + grow * 0.5f, 0}, {hb - grow * 0.5f, -hh}, {hb - grow * 0.5f, hh}};
    const P shaft[4] = {{-l, -sh}, {hb + 1, -sh}, {hb + 1, sh}, {-l, sh}};
    const float c = std::cos(at.angle), sn = std::sin(at.angle);
    auto turn = [&](P p) { return P{at.x + p.x * c - p.y * sn, at.y + p.x * sn + p.y * c}; };
    P h[3], f[4];
    float top = 1e30f, bottom = -1e30f;
    for (int i = 0; i < 3; i++) {
        h[i] = turn(head[i]);
        top = std::min(top, h[i].y);
        bottom = std::max(bottom, h[i].y);
    }
    for (int i = 0; i < 4; i++) {
        f[i] = turn(shaft[i]);
        top = std::min(top, f[i].y);
        bottom = std::max(bottom, f[i].y);
    }
    std::vector<Run> runs;
    for (int y = int(std::floor(top)); y <= int(std::ceil(bottom)); y++) {
        const float yc = float(y) + 0.5f;
        float a0, a1, b0, b1;
        const bool ha = detail::Cut(h, 3, yc, a0, a1), fb = detail::Cut(f, 4, yc, b0, b1);
        auto add = [&](float x0, float x1) {
            const int p0 = int(std::ceil(x0 - 0.5f)), p1 = int(std::floor(x1 - 0.5f)) + 1;  // pixels whose centres are within [x0, x1]
            if (p1 > p0) runs.push_back({y, p0, p1});
        };
        if (ha && fb && std::max(a0, b0) <= std::min(a1, b1)) add(std::min(a0, b0), std::max(a1, b1));
        else {
            if (ha) add(a0, a1);
            if (fb) add(b0, b1);
        }
    }
    return runs;
}

}  // namespace secretassist
