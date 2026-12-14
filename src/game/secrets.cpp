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
#include "gpu/backend.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "xdk/d3d8.h"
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
    bool relay = false;  // an ITriggerMulti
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
    if (it != w.def_of.end()) {
        n.cls = DefName(it->second);
        n.relay = it->second == kRelayDef;
    }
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
            if (!a.relay) continue;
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

// ---- Buffy, and what is left to find (the pause screen's line and the arrow)

constexpr uint32_t kPlayerAxisZ = 0x234;  // the matrix at +0x21C is the x, y and z axes (3 floats each), then the translation at +0x240: z is where she faces
constexpr uint32_t kOperatorNew = 0x2BC1A0;

bool g_hint = false;   // [gameplay] secret_hint
bool g_arrow = false;  // [gameplay] secret_arrow

// where Buffy is and the unit vector of the ground she faces (x and z; y is up)
struct Pose {
    secretassist::Vec3 at;
    float fx = 0, fz = 1;
};

bool PlayerPose(Pose& pose) {
    const uint32_t game = Rd(kGame), p = game ? Rd(game + 0xF0) : 0;
    if (!p || !Ok(p, kPosition + 12)) return false;
    pose.at = {F32(p + kPosition), F32(p + kPosition + 4), F32(p + kPosition + 8)};
    float fx = F32(p + kPlayerAxisZ), fz = F32(p + kPlayerAxisZ + 8);
    const float n = std::sqrt(fx * fx + fz * fz);
    if (!std::isfinite(pose.at.x + pose.at.y + pose.at.z) || !(n > 1e-3f)) return false;
    pose.fx = fx / n;
    pose.fz = fz / n;
    return true;
}

// the secrets that are not found yet, as they are now: where each can be reached (an activator that is there, or the end of the chain behind a relay), how
// many are not there yet (a pickup the level hides until something reveals it), and how many have no place at all (a relay nothing leads to, a counter nothing
// fires)
struct Open {
    std::vector<secretassist::Vec3> spots;
    int hidden = 0, unplaced = 0, unfound = 0;
};

Open ReadOpen() {
    Open o;
    for (const Secret& s : g_level.secrets) {
        if (!s.counter.Alive() || Rd(s.counter.addr + kFound) != 0) continue;
        o.unfound++;
        bool ghosted = false, placed = false;
        auto note = [&](const Node& n) {
            float x, y, z;
            if (!Position(n, x, y, z)) return;
            if (kernel::G<uint8_t>(n.addr + kGhosted)) {
                ghosted = true;
                return;
            }
            o.spots.push_back({x, y, z});
            placed = true;
        };
        for (const Node& a : s.acts) {
            if (a.relay) continue;  // the ends of its chain are the places
            note(a);
        }
        for (const Node& r : s.roots) note(r);
        if (!placed) (ghosted ? o.hidden : o.unplaced)++;
    }
    return o;
}

// ---- the pause screen's lines

constexpr uint32_t kMenuFindControl = 0x84, kControlRect = 0x08, kControlGetFont = 0x78, kFontOf = 0x14;
constexpr uint32_t kSecretsText = 0x87;  // the pause screen's "Secrets Found: n/m" control. The screen's OnRender (0x223460) draws the label's own letters over
                                         // the control's first line, in the game's gold, so a second line in the control would be doubled off its label
constexpr uint32_t kGetBuffyManager = 0x217F30, kDrawBuffyString = 0x2180B0;
constexpr uint32_t kHintColour = 0xFFBC8FFF;  // the label's own colour
constexpr int kHintLineGap = 20;

std::vector<std::string> g_hint_lines;  // what the pause screen shows under its count, set when it opens

uint32_t Virt(X86Context& ctx, uint32_t obj, uint32_t slot, std::initializer_list<uint32_t> args) {
    const uint32_t fn = obj ? Rd(Rd(obj) + slot) : 0;
    if (!fn) return 0;  // a control the menu file does not have
    const uint32_t saved = ctx.ecx;
    ctx.ecx = obj;
    const uint32_t r = kernel::CallGuest(ctx, fn, args);
    ctx.ecx = saved;
    return r;
}

// a string in guest memory for a call that draws it at once: one buffer, reused, put back by a rewind
uint32_t GuestString(X86Context& ctx, const std::string& text) {
    static uint32_t buf = 0, cap = 0, epoch = 0;
    if (epoch != snapback::Epoch()) {  // a rewind put the guest's heap back: the buffer may be free memory now
        epoch = snapback::Epoch();
        buf = cap = 0;
    }
    if (text.size() + 1 > cap) {
        cap = std::max<uint32_t>(64, uint32_t(text.size() + 1));
        buf = kernel::CallGuest(ctx, kOperatorNew, {cap});
        if (!buf) cap = 0;
    }
    if (!buf) return 0;
    std::memcpy(kernel::HostPtr(buf), text.c_str(), text.size() + 1);
    return buf;
}

// the game's own count for the level, which the pause screen's "Secrets Found: n/m" shows: the total (TScriptRunOptions +0x28) and what the counters hold
// (ISecretCounter::GetCount adds their +0x274). The hint stops at none left, whatever the level's objects add up to.
void Counts(int& found, int& total) {
    found = 0;
    for (const Secret& s : g_level.secrets)
        if (s.counter.Alive()) found += int(Rd(s.counter.addr + kFound));
    total = int(Rd(Rd(Rd(kGame) + 0x24) + 0x28));
}

std::vector<std::string> PauseLines() {
    const Open open = ReadOpen();
    int found, total;
    Counts(found, total);
    secretassist::HintInput in{total, found, open.hidden, ""};
    Pose pose;
    if (!open.spots.empty() && PlayerPose(pose)) {
        std::vector<secretassist::Rel> rel;
        for (const secretassist::Vec3& s : open.spots) rel.push_back(secretassist::Relative(pose.at, pose.fx, pose.fz, s));
        in.nearest = secretassist::Direction(rel[size_t(secretassist::Nearest(rel))]);
    }
    return secretassist::HintLines(in);
}

// ---- the edge arrow

constexpr uint32_t kRenderHudEnabled = 0x94700;  // TGO::RenderHUDEnabled: false in a pause (time stopped), a cutscene, the letterbox, or when the level hides the HUD
constexpr uint32_t kDrawRectangle = 0x93490;     // TGORender::Draw_Rectangle(const TRectangle&, bool filled, const TRGBA& colour, const TRGBA&): cdecl, void
constexpr uint32_t kWorld2Camera = 0x835DA8;     // mWorld2Camera, 4 by 4 floats, row vectors (v * M)
constexpr float kGuestW = 640, kGuestH = 480;
constexpr float kArrowMargin = 34;
constexpr float kArrowAlpha = 0.9f;

// guest memory for one draw's arguments (a rectangle of 4 ints, two colours of 4 floats), kept; put back by a rewind
uint32_t DrawArgs(X86Context& ctx) {
    static uint32_t buf = 0, epoch = 0;
    if (epoch != snapback::Epoch()) {
        epoch = snapback::Epoch();
        buf = 0;
    }
    if (!buf) buf = kernel::CallGuest(ctx, kOperatorNew, {64});
    return buf;
}

// the camera's heading on the ground: unit vector of where it looks (x and z), from the world to camera matrix (the camera's z axis in the world is its third column)
bool CameraHeading(float& fx, float& fz) {
    fx = F32(kWorld2Camera + 4 * (0 * 4 + 2));
    fz = F32(kWorld2Camera + 4 * (2 * 4 + 2));
    const float n = std::sqrt(fx * fx + fz * fz);
    if (!std::isfinite(n) || !(n > 1e-3f)) return false;
    fx /= n;
    fz /= n;
    return true;
}

// one filled rectangle of the 640 by 480 guest frame, colour a, r, g, b
void FillRect(X86Context& ctx, uint32_t args, int x, int y, int w, int h, float a, float r, float g, float b) {
    kernel::W32(args + 0, uint32_t(x));
    kernel::W32(args + 4, uint32_t(y));
    kernel::W32(args + 8, uint32_t(w));
    kernel::W32(args + 12, uint32_t(h));
    const float colour[4] = {a, r, g, b};
    for (int i = 0; i < 4; i++) kernel::W32(args + 16 + 4 * i, std::bit_cast<uint32_t>(colour[i]));
    kernel::CallGuest(ctx, kDrawRectangle, {args, 1, args + 16, args + 16});
}

// the rows of the arrow as rectangles: neighbouring rows of the same extent are one
void DrawRuns(X86Context& ctx, uint32_t args, const std::vector<secretassist::Run>& runs, float x_to_guest, float a, float r, float g, float b) {
    size_t i = 0;
    while (i < runs.size()) {
        size_t j = i + 1;
        while (j < runs.size() && runs[j].y == runs[j - 1].y + 1 && runs[j].x0 == runs[i].x0 && runs[j].x1 == runs[i].x1) j++;
        FillRect(ctx, args, int(float(runs[i].x0) + x_to_guest), runs[i].y, runs[i].x1 - runs[i].x0, int(j - i), a, r, g, b);
        i = j;
    }
}

// how many the game itself says are left in the level: the hint says all are found at none, and the arrow is not drawn
int GameLeft() {
    int found, total;
    Counts(found, total);
    return total - found;
}

void DrawArrow(X86Context& ctx) {
    if (!g_in_level || !g_have || g_level.epoch != snapback::Epoch() || gpu::g_movie) return;
    if (!(kernel::CallGuest(ctx, kRenderHudEnabled, {}) & 0xFF)) return;  // the game's own say on whether the HUD is drawn now
    Pose pose;
    float cfx = 0, cfz = 1;
    if (GameLeft() <= 0 || !PlayerPose(pose) || !CameraHeading(cfx, cfz)) return;
    const Open open = ReadOpen();
    std::vector<secretassist::Rel> rel;
    for (const secretassist::Vec3& spot : open.spots) rel.push_back(secretassist::Relative(pose.at, cfx, cfz, spot));
    const int nearest = secretassist::Nearest(rel);
    if (nearest < 0) return;
    const secretassist::Rel to = rel[size_t(nearest)];
    const float alpha = secretassist::Fade(secretassist::Distance(to)) * kArrowAlpha;
    if (alpha < 0.02f) return;
    const uint32_t args = DrawArgs(ctx);
    if (!args) return;

    // The frame in square pixels, 480 tall: the game's 2D is drawn for a 640 wide 4:3 frame and a wide frame is that squeezed (widescreen.cpp), which puts an x
    // of the 640 at the left edge, the right edge or the middle of the wide frame, by the mode of the draws (State::screen_hud, d3d::SetScreenHud).
    const bool wide = app::Widescreen() && app::FrameAspect() > kGuestW / kGuestH + 0.01f;
    const float frame_w = wide ? kGuestH * app::FrameAspect() : kGuestW;
    // up on the screen is where the camera looks: a compass over the ground, so a secret straight ahead or behind never makes the arrow jump about
    const secretassist::ArrowPlace at = secretassist::PlaceOnEdge(to.right, -to.ahead, frame_w, kGuestH, kArrowMargin);
    uint32_t mode = 0;
    float shift = 0;  // an x of the frame to an x of the guest's 640
    if (wide) {
        if (at.x < kGuestW / 2) mode = 1;
        else if (at.x > frame_w - kGuestW / 2) mode = 2, shift = -(frame_w - kGuestW);
        else shift = -(frame_w - kGuestW) / 2;
    }
    if (logx::kVerbose) {
        static uint32_t n = 0;
        if (n++ % 120 == 0)
            LOGI("secrets: arrow to %.0f right, %.0f ahead, %.0f up: at %.0f,%.0f of %.0f wide, %.0f degrees (0 right, 90 down), mode %u, alpha %.2f", to.right, to.ahead, to.up, at.x,
                 at.y, frame_w, at.angle * (180.0f / 3.14159265f), mode, alpha);
    }
    if (wide) d3d::SetScreenHud(mode);
    const secretassist::ArrowShape shape;
    DrawRuns(ctx, args, secretassist::Rasterize(at, shape, 2), shift, alpha * 0.7f, 0.05f, 0.05f, 0.05f);
    DrawRuns(ctx, args, secretassist::Rasterize(at, shape), shift, alpha, 1.0f, 0.9f, 0.3f);
    if (wide) d3d::SetScreenHud(0);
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

namespace secrets {

std::vector<app::Option> Options() {
    app::Option hint{"gameplay", "secret_hint", cfg::Type::Bool, "Secret hint on the pause screen",
                     "Adds a line to the pause screen under Secrets Found: how many are left in the level and which way the nearest one is from where Buffy "
                     "stands and faces. Never a distance. Changes at once.",
                     &g_hint};
    hint.after = "gameplay.mid_level_checkpoints";
    hint.menu_only = true;
    app::Option arrow{"gameplay", "secret_arrow", cfg::Type::Bool, "Secret arrow",
                      "A small arrow at the edge of the screen points the way to the nearest secret not found yet, and fades as Buffy gets near. Changes at once.",
                      &g_arrow};
    arrow.after = "gameplay.mid_level_checkpoints";
    arrow.menu_only = true;
    return {hint, arrow};
}

std::vector<const char*> LiveSettings() { return {"gameplay.secret_hint", "gameplay.secret_arrow"}; }

// GUI::TMenuPause::OnLoad has built the screen: what to say under the count is worked out now, with Buffy where she stands
void PauseOpened() {
    g_hint_lines.clear();
    if (g_hint && g_in_level && g_have && g_level.epoch == snapback::Epoch()) g_hint_lines = PauseLines();
}

// GUI::TMenuPause::OnRender has drawn the screen: the lines go under the count, in the game's font, where the label of the count is drawn
void PauseRender(X86Context& ctx, uint32_t menu) {
    if (!g_hint || g_hint_lines.empty() || !Ok(menu, 0x60)) return;
    // as OnRender draws its labels: not in the confirm box, and not while the manager's object says so (+0x2C0 and +0x2C8)
    if (kernel::G<uint8_t>(menu + 0x49) || !Rd(menu + 0x50) || kernel::G<uint8_t>(menu + 0x54)) return;
    const uint32_t manager = kernel::CallGuest(ctx, kGetBuffyManager, {});
    const uint32_t gate = Rd(manager + 0x70);
    if (!manager || !gate || ((Virt(ctx, gate, 0x2C0, {}) & 0xFF) && (Virt(ctx, gate, 0x2C8, {}) & 0xFF))) return;
    const uint32_t control = Virt(ctx, menu, kMenuFindControl, {kSecretsText});
    const uint32_t font = Rd(Virt(ctx, control, kControlGetFont, {}) + kFontOf);
    if (!control || !font) return;
    const uint32_t x = Rd(control + kControlRect), y = Rd(control + kControlRect + 4) + 4;
    int line = 1;
    for (const std::string& text : g_hint_lines) {
        const uint32_t chars = GuestString(ctx, text);
        if (!chars) return;
        ctx.ecx = manager;
        kernel::CallGuest(ctx, kDrawBuffyString, {chars, font, kHintColour, x, y + uint32_t(kHintLineGap * line++), 0xFFFFFFFFu, 0, 0});
    }
}

}  // namespace secrets

// GUI::TMenuPause::OnLoad: the pause screen is built (the mission's text, then "Secrets Found: n/m")
X86_EXTERN_FUNC(__imp__sub_00223760);
X86_FUNC(sub_00223760) {
    __imp__sub_00223760(ctx, base);
    secrets::PauseOpened();
}

// GUI::TMenuPause::OnRender
X86_EXTERN_FUNC(__imp__sub_00223460);
X86_FUNC(sub_00223460) {
    const uint32_t menu = ctx.ecx;
    __imp__sub_00223460(ctx, base);
    secrets::PauseRender(ctx, menu);
}

// TGO::PostRender (cdecl, the render params): the PostRender of each object of the level's 2D group (the letterbox, the dialogue, the pause screen, the HUD's
// objects). The arrow goes over all of them, drawn by the game's own 2D call so that it is in both renderers and in screenshots
X86_EXTERN_FUNC(__imp__sub_000948C0);
X86_FUNC(sub_000948C0) {
    __imp__sub_000948C0(ctx, base);
    if (g_arrow) DrawArrow(ctx);
}
