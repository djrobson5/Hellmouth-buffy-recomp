// The secret-finding assist (secrets.h): what a level's secrets are and where, read live from the game's objects once the level is up, as the game links
// them, with nothing taken from the disc.
//
// A secret is an ISecretCounter. Found is [counter + 0x274] != 0 (ISecretCounter::Trigger adds one per activator, once). What the player has to reach is
// the activator that fires it: a pickup (ICrystalPower, ICrystalHealth, IElixir, IElixirHoly, IHellFire) holds the counter's address at +0xB40 ("Trigger
// On Pickup"), and every ITrigger (ITriggerBound, ITriggerActivate, ITriggerMulti, IDoorOpener) keeps its targets in the TArray at +0x274 (capacity, count at
// +0x278, items at +0x27C). The other classes that fire things hold the address of what they fire in a property of their own ("Trigger When Dead",
// "Pass-through trigger", ...), so the links are read the way they are stored: every address in a class's own fields (from +0x274) that is the address of another
// object of the level, directly or in the items of a TArray, is a link from it, and in IObject's own part (below that) the three link properties every object
// has.
//
// The objects are those of the script defs the game keeps in a tree (TInstanceManager::sm_pScriptDefRoot): a def's objects are a list through
// [def + 0x10C] and [object + 0x30], its derived classes' defs the children at +0x11C and their siblings at +0x118 (TScriptDef::Object_QueryList).
#include "game/secrets.h"

#include <algorithm>
#include <bit>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "core/log.h"
#include "game/extras.h"
#include "game/rewind.h"
#include "game/secret_assist.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/hle.h"

namespace {

constexpr uint32_t kGame = 0x7D0090;            // TGame::gGame: +0xF0 the player
constexpr uint32_t kScriptDefRoot = 0x7D03B8;   // TInstanceManager::sm_pScriptDefRoot
constexpr uint32_t kSecretCounterDef = 0x7F2958;  // ISecretCounter::sm_aISecretCounterScriptDef
constexpr uint32_t kRelayDef = 0x7D7BD0;        // ITriggerMulti::sm_aITriggerMultiScriptDef

constexpr uint32_t kObjectId = 0x04;      // the id the level file gives an object
constexpr uint32_t kListNext = 0x30;      // the next object of the same def
constexpr uint32_t kObjectBase = 0x274;   // IObject ends here: the classes' own fields follow
constexpr uint32_t kWhenDead = 0x9C, kPassThrough = 0xEC, kPassThroughList = 0xF0;
constexpr uint32_t kGhosted = 0x1B0;      // byte: the object is hidden until something reveals it (List_GetNearObject leaves it out)
constexpr uint32_t kPosition = 0x240;     // IObject's matrix at +0x21C, its translation: x, y (up), z
constexpr uint32_t kFound = 0x274;        // ISecretCounter: how many activators have fired it

constexpr uint32_t kDefName = 0x04;       // TScriptDef: the class's name, a string
constexpr uint32_t kDefObjects = 0x10C, kDefChild = 0x11C, kDefSibling = 0x118;

constexpr uint32_t kMaxObjects = 40000;
constexpr uint32_t kMaxObjectSize = 0x4000;

float F32(uint32_t va) { return std::bit_cast<float>(kernel::R32(va)); }

// a guest address that can be read: in the user's memory and committed
bool Ok(uint32_t va, uint32_t n = 4) {
    return va >= 0x10000 && va < 0x7FFE0000 && va + n > va && mem::IsCommitted(va) && mem::IsCommitted(va + n - 1);
}
uint32_t Rd(uint32_t va) { return Ok(va) ? kernel::R32(va) : 0; }

// one object of the level, as it was when it was found: the vtable and id are how it is told from whatever is later in the same memory
struct Node {
    uint32_t addr = 0, vtable = 0, id = 0;
    std::string cls;
    bool Alive() const { return addr && Ok(addr, 0x300) && kernel::R32(addr) == vtable && kernel::R32(addr + kObjectId) == id; }
};

struct Secret {
    Node counter;
    std::vector<Node> acts;   // what fires the counter: usually one
    std::vector<Node> roots;  // for each activator that is a relay (ITriggerMulti), the ends of the chain behind it; empty when it has none
    bool relay = false;       // an activator is a relay
};

struct Level {
    std::string map;
    uint32_t epoch = 0;
    std::vector<Secret> secrets;
    uint32_t objects = 0, links = 0;
};

Level g_level;
bool g_have = false;        // g_level was read for the level being played
bool g_logged = false;     // its line is in the log (once for each level, a process)
uint32_t g_frames = 0;      // Frames since MapSet
bool g_in_level = false;

std::string DefName(uint32_t def) { return Ok(def + kDefName) ? kernel::ReadCString(def + kDefName, 64) : std::string(); }

void CollectDefs(uint32_t def, std::vector<uint32_t>& out, int depth) {
    if (!Ok(def, 0x120) || depth > 40 || out.size() > 4000) return;
    out.push_back(def);
    uint32_t child = kernel::R32(def + kDefChild);
    for (int n = 0; Ok(child, 0x120) && n < 4000; n++) {
        CollectDefs(child, out, depth + 1);
        child = kernel::R32(child + kDefSibling);
    }
}

uint32_t ObjectSize(X86Context& ctx, uint32_t obj) {
    const uint32_t saved = ctx.ecx;
    ctx.ecx = obj;
    const uint32_t size = kernel::CallGuest(ctx, Rd(Rd(obj) + 8), {});  // IObject::GetScriptSize
    ctx.ecx = saved;
    return size;
}

struct World {
    std::vector<uint32_t> objects;
    std::unordered_map<uint32_t, uint32_t> def_of;                 // object -> its def
    std::unordered_map<uint32_t, std::vector<uint32_t>> into;      // object -> the objects that link to it
};

World ReadWorld(X86Context& ctx) {
    World w;
    std::vector<uint32_t> defs;
    CollectDefs(Rd(kScriptDefRoot), defs, 0);
    for (uint32_t def : defs) {
        uint32_t o = Rd(def + kDefObjects);
        for (uint32_t n = 0; Ok(o, 0x40) && n < kMaxObjects && w.objects.size() < kMaxObjects; n++) {
            if (!w.def_of.emplace(o, def).second) break;  // met before: a loop
            w.objects.push_back(o);
            o = kernel::R32(o + kListNext);
        }
    }
    for (uint32_t o : w.objects) {
        uint32_t size = ObjectSize(ctx, o);
        if (size < 0x40 || size > kMaxObjectSize || !Ok(o, size)) continue;
        auto add = [&](uint32_t to) {
            if (to == o || !w.def_of.count(to)) return;
            std::vector<uint32_t>& v = w.into[to];
            if (std::find(v.begin(), v.end(), o) == v.end()) v.push_back(o);
        };
        // IObject's own part (below +0x274) holds the object's structure (its owner, its sector, the lists it is in), which is not what fires what;
        // its links are the three properties every object has: "Trigger When Dead" (+0x9C), "Pass-through trigger" (+0xEC) and "Pass-through
        // triggers" (+0xF0, a TArray). Past it, a class's own properties are links, read as stored.
        for (uint32_t k = 4; k + 4 <= size; k += 4) {
            const bool base = k < kObjectBase;
            if (base && k != kWhenDead && k != kPassThrough && k != kPassThroughList) continue;
            if (!base || k != kPassThroughList) add(kernel::R32(o + k));
            // a TArray: capacity, count, items
            if (k + 12 <= size && (!base || k == kPassThroughList)) {
                const uint32_t cap = kernel::R32(o + k), count = kernel::R32(o + k + 4), items = kernel::R32(o + k + 8);
                if (count >= 1 && count <= 256 && cap >= count && cap <= 4096 && (items & 3) == 0 && Ok(items, count * 4))
                    for (uint32_t i = 0; i < count; i++) add(kernel::R32(items + i * 4));
            }
        }
    }
    return w;
}

Node MakeNode(const World& w, uint32_t addr) {
    Node n;
    n.addr = addr;
    n.vtable = kernel::R32(addr);
    n.id = kernel::R32(addr + kObjectId);
    const auto it = w.def_of.find(addr);
    if (it != w.def_of.end()) n.cls = DefName(it->second);
    return n;
}

bool Position(const Node& n, float& x, float& y, float& z) {
    if (!n.Alive()) return false;
    x = F32(n.addr + kPosition);
    y = F32(n.addr + kPosition + 4);
    z = F32(n.addr + kPosition + 8);
    return std::isfinite(x) && std::isfinite(y) && std::isfinite(z);
}

Level ReadLevel(X86Context& ctx) {
    Level l;
    l.map = extras::CurrentMap();
    l.epoch = snapback::Epoch();
    const World w = ReadWorld(ctx);
    l.objects = uint32_t(w.objects.size());
    for (const auto& kv : w.into) l.links += uint32_t(kv.second.size());
    auto into = [&](uint32_t n) {
        const auto it = w.into.find(n);
        return it == w.into.end() ? std::vector<uint32_t>() : it->second;
    };
    for (uint32_t o : w.objects) {
        if (w.def_of.at(o) != kSecretCounterDef) continue;
        Secret s;
        s.counter = MakeNode(w, o);
        for (uint32_t a : into(o)) s.acts.push_back(MakeNode(w, a));
        for (const Node& a : s.acts) {
            const auto it = w.def_of.find(a.addr);
            if (it == w.def_of.end() || it->second != kRelayDef) continue;
            s.relay = true;
            for (uint32_t r : secretassist::ChainRoots(a.addr, into)) s.roots.push_back(MakeNode(w, r));
        }
        l.secrets.push_back(std::move(s));
    }
    return l;
}

void LogNode(char* out, size_t cap, const Node& n) {
    float x = 0, y = 0, z = 0;
    const bool ok = Position(n, x, y, z);
    std::snprintf(out, cap, "%s %#x at (%.0f, %.0f, %.0f)%s", n.cls.c_str(), n.id, ok ? x : 0, ok ? y : 0, ok ? z : 0,
                  ok && kernel::G<uint8_t>(n.addr + kGhosted) ? " ghosted" : "");
}

void LogLevel(const Level& l) {
    LOGR("secrets: %s: %zu counters of %u objects, %u links", l.map.c_str(), l.secrets.size(), l.objects, l.links);
    for (const Secret& s : l.secrets) {
        char a[200] = "none", r[200] = "";
        std::string acts;
        for (const Node& n : s.acts) {
            LogNode(a, sizeof a, n);
            acts += (acts.empty() ? "" : "; ") + std::string(a);
        }
        std::string roots;
        for (const Node& n : s.roots) {
            LogNode(r, sizeof r, n);
            roots += (roots.empty() ? "" : "; ") + std::string(r);
        }
        LOGR("secrets: %s counter %#x: found %u, activator %s%s%s", l.map.c_str(), s.counter.id, Rd(s.counter.addr + kFound), acts.empty() ? "none (never fires)" : acts.c_str(),
             s.relay ? ", relay, chain ends: " : "", s.relay ? (roots.empty() ? "none" : roots.c_str()) : "");
    }
}

}  // namespace

namespace secrets {

void LevelStarted() {
    g_in_level = true;
    g_have = g_logged = false;
    g_frames = 0;
}

void Frame(X86Context& ctx) {
    if (!g_in_level) return;
    g_frames++;
    const uint32_t game = Rd(kGame), player = game ? Rd(game + 0xF0) : 0;
    // the level is all in memory a few frames after MapSet; again after a rewind (the guest's memory was put back)
    if (g_frames < 20 || !player) return;
    if (!g_have || g_level.epoch != snapback::Epoch()) {
        g_level = ReadLevel(ctx);
        g_have = true;
        if (!g_logged) {
            g_logged = true;
            LogLevel(g_level);
        }
    }
}

}  // namespace secrets
