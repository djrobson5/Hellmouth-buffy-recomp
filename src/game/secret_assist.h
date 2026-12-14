// The secret-finding assist (src/game/secrets.cpp), the parts that need no game: plain functions, so that tools/secret_assist_check.cpp can run
// them on this machine with no window, game or disc.
//
// A level's secret is an ISecretCounter, a logic object that is counted when something else fires it: its activator (a crystal, an elixir, a trigger
// volume, a kick, a door, a breakable). What the player has to reach is the activator, not the counter, which sits wherever the level's maker put it.
// Some activators are relays (ITriggerMulti) that something else fires; for those the thing to reach is the end of the chain behind it.
#pragma once
#include <cstdint>
#include <functional>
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

}  // namespace secretassist
