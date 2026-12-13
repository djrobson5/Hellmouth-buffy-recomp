// [graphics] widescreen: more of the 3D scene at the sides of a level (up to 21:9), with its 2D kept in proportion. The front end and
// movies stay 4:3 with bars: the title screen's 3D set shows what's built past its frame, and movies are 4:3 pictures.
// [graphics] hud_edges: each object of the HUD (the player's bars, the weapon panel, ...) that sits wholly in the left or right part of the
// 4:3 frame moves to that edge of the wide picture (src/game/hud_place.h has the rule); the rest of the 2D (menus, the TIP box) stays in
// the middle.
#include <atomic>
#include <array>
#include <bit>
#include <chrono>
#include <cmath>

#include "app/app.h"
#include "core/log.h"
#include "game/extras.h"
#include "game/hud_place.h"
#include "game/rewind.h"
#include "game/widescreen.h"
#include "gpu/backend.h"
#include "gpu/texture.h"
#include "gpu/vertex.h"
#include "kernel/kernel.h"
#include "xdk/d3d8.h"
#include "xdk/hle.h"

namespace {

constexpr uint32_t kHalfFovX = 0x007F4248;  // UTClipState::clipState+0x90, half the horizontal field of view
constexpr uint32_t kViewW = 0x00836A2C, kViewH = 0x00836A30;  // UTRendState::rendState+8, +0xC
constexpr uint32_t kGuestW = 640, kGuestH = 480;
constexpr float kConsoleAspect = 4.0f / 3.0f;

constexpr uint32_t kMovieThreadUp = 0x007715E0, kMovieCurrent = 0x007F30E8;  // what Movie_Playing reads
std::atomic<bool> g_in_level{false};

// the game's 2D (HUD, menus, text): pretransformed vertices on the back buffer
bool Is2D(const gpu::State& s) {
    if ((s.vs_handle & 1) || (s.vs_handle & 0xE) != 0x4) return false;  // not pretransformed
    uint32_t w = 0, h = 0;
    gpu::SurfaceSize(s.rt, w, h);
    return w == kGuestW && h == kGuestH;
}

bool MoviePlaying() { return kernel::R32(kMovieThreadUp) && kernel::R32(kMovieCurrent); }

// Asked for every draw, which also keeps the frame's shape up to date and says when a movie is on.
// 2D drawn on the back buffer: pulled towards the middle, except what's about as wide as the frame (gpu::SqueezeScreenX)
float ScreenSpace(const gpu::State& s) {
    const bool movie = MoviePlaying();
    gpu::g_movie = movie;
    app::g_frame_43 = !g_in_level || movie;
    return Is2D(s) ? kConsoleAspect / app::FrameAspect() : 1.0f;
}

// The HUD. TGO::PostRender (0x948C0, called by TGame::Render after the 3D scene and the screen filters) calls the PostRender of each object
// of the level's group 0x100000, one after the other: the letterbox, the dialogue window, the TIP window, the pause screen and the HUD's own
// objects, each drawing its own 2D. Only the HUD's are placed by where they are (the pause screen is text and menu pieces across the whole
// frame, and the TIP box is a strip of 8 pixel slices and glyphs: moved piece by piece they would be torn apart); each of them is hooked
// below, and moves as a whole (src/game/hud_place.h: Tracker).
//
// An object's quads and glyphs are drawn one at a time, so where it sits is only known once it has been drawn. The game thread measures
// each 2D draw as it is made (gpu::g_screen_space_measure, which runs on the title's thread as the draw is issued) and the next frame places
// the object by what the frames before it drew. The decision is made on the game thread at the start of the object's PostRender and goes
// to the draws as State::screen_hud (d3d::SetScreenHud), in draw order: whichever thread assembles the vertices later, and however far
// behind the game it is, each draw is placed as the object it belongs to was. A global read at assembly time could not say that. The same
// value serves the item's viewport below, so that it can't disagree with the quad of its ring.
struct HudObject {
    uint32_t self = 0;  // the object's address in the guest: one per object, whatever its class
    const char* name = "";
    hudplace::Tracker tracker;
    int logged = -1;  // the mode last logged for it
    int forced = -1;  // a hudplace::Mode it always takes, whatever it drew (-1: placed by what it drew)
    hudplace::Mode Mode() const {
        return forced >= 0 ? hudplace::Mode(forced) : tracker.Current(float(kGuestW), kConsoleAspect / app::WideAspect());
    }
};
std::array<HudObject, 24> g_objects;
size_t g_object_count = 0;
int g_logged_objects = 0;

thread_local HudObject* t_hud_object = nullptr;  // the object being drawn, on the game thread
thread_local hudplace::Mode t_hud_mode = hudplace::Mode::Centre;
thread_local int t_hud_depth = 0;  // PostRender of a HUD class calls the one of its base class: the outermost counts

double Now() {
    using namespace std::chrono;
    return duration<double>(steady_clock::now().time_since_epoch()).count();
}

HudObject* FindObject(uint32_t self, const char* name) {
    for (size_t i = 0; i < g_object_count; i++)
        if (g_objects[i].self == self) return &g_objects[i];
    if (g_object_count == g_objects.size()) {  // more objects than there should be: the oldest known is replaced
        size_t oldest = 0;
        for (size_t i = 1; i < g_objects.size(); i++)
            if (g_objects[i].tracker.last < g_objects[oldest].tracker.last) oldest = i;
        g_objects[oldest] = {};
        g_objects[oldest].self = self;
        g_objects[oldest].name = name;
        return &g_objects[oldest];
    }
    HudObject& o = g_objects[g_object_count++];
    o.self = self;
    o.name = name;
    return &o;
}

struct HudScope {
    HudObject* object = nullptr;
    bool outer = false;
    // forced: the edge a piece always goes to. For text anchored to a corner by the game whose width changes (an item's name, a
    // right-justified caption): measured, a long line reaches past the middle and would stay there.
    explicit HudScope(uint32_t self, const char* name, int forced = -1) {
        outer = t_hud_depth++ == 0;
        if (!outer || !g_in_level || !app::Get().hud_edges || !app::Widescreen() || MoviePlaying()) return;
        object = FindObject(self, name);
        object->forced = forced;
        t_hud_mode = object->Mode();
        object->tracker.Begin();
        // the draws an earlier object pushed itself come out inside SetScreenHud: they are that object's, not this one's to measure
        d3d::SetScreenHud(uint32_t(t_hud_mode));
        t_hud_object = object;
    }
    ~HudScope() {
        if (!outer) {
            t_hud_depth--;
            return;
        }
        t_hud_depth = 0;
        if (!object) return;
        d3d::SetScreenHud(0);  // the draws the title pushed itself come out first, with this object's mode
        t_hud_object = nullptr;
        t_hud_mode = hudplace::Mode::Centre;
        object->tracker.End(Now());
        const hudplace::Mode now = object->Mode();
        if (!object->tracker.known.Empty() && int(now) != object->logged && g_logged_objects < 64) {
            g_logged_objects++;
            LOGR("widescreen: HUD %s at %08X drew x %.0f to %.0f of 640: %s%s", object->name, object->self, object->tracker.known.x0,
                 object->tracker.known.x1, hudplace::Name(now), object->logged < 0 ? "" : " (changed)");
        }
        if (!object->tracker.known.Empty()) object->logged = int(now);
    }
};

// each draw as the game thread makes it, for the object being drawn
void MeasureScreenSpace(const gpu::State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) {
    if (!t_hud_object || !Is2D(s)) return;
    float x0, x1, y0, y1;
    if (gpu::ScreenExtent(s, prim, start, count, indices, x0, x1, y0, y1) && std::isfinite(x0) && std::isfinite(x1) && x0 <= x1)
        t_hud_object->tracker.Add(x0, x1, float(kGuestW));
}

// where a draw's x range goes (gpu::ScreenSpacePlace): every 2D draw that is not as wide as the frame, as its object is placed, which the
// state says. May run on the render thread or the prep thread; it reads only the draw's state and its arguments.
void PlaceScreenSpace(const gpu::State& s, float x0, float x1, float, float, float width, float squeeze, float& a, float& b, float&,
                      float&) {
    const hudplace::Mode mode = s.screen_hud <= 2 ? hudplace::Mode(s.screen_hud) : hudplace::Mode::Centre;
    const hudplace::Placement p = hudplace::Place(x0, x1, width, squeeze, mode);
    a = p.a;
    b = p.b;
}

}  // namespace

// the PostRender of each class of the HUD's own objects (map symbols ?PostRender@<class>@@UAEXABUTGRenderParams@@@Z), thiscall: ecx is the
// object. The pause screen, the dialogue and TIP windows, the letterbox, the fader and the inventory are not in this list (the
// inventory's item message and the level's caption are placed below).
X86_EXTERN_FUNC(__imp__sub_00107F70);
X86_FUNC(sub_00107F70) {  // IHUDManager
    HudScope scope(ctx.ecx, "IHUDManager");
    __imp__sub_00107F70(ctx, base);
}
X86_EXTERN_FUNC(__imp__sub_00231DA0);
X86_FUNC(sub_00231DA0) {  // IStatDisplay
    HudScope scope(ctx.ecx, "IStatDisplay");
    __imp__sub_00231DA0(ctx, base);
}
X86_EXTERN_FUNC(__imp__sub_00231EA0);
X86_FUNC(sub_00231EA0) {  // ICharacterStatDisplay
    HudScope scope(ctx.ecx, "ICharacterStatDisplay");
    __imp__sub_00231EA0(ctx, base);
}
X86_EXTERN_FUNC(__imp__sub_00232570);
X86_FUNC(sub_00232570) {  // IPlayerStatDisplay
    HudScope scope(ctx.ecx, "IPlayerStatDisplay");
    __imp__sub_00232570(ctx, base);
}
X86_EXTERN_FUNC(__imp__sub_00232CF0);
X86_FUNC(sub_00232CF0) {  // IComboDisplay
    HudScope scope(ctx.ecx, "IComboDisplay");
    __imp__sub_00232CF0(ctx, base);
}
X86_EXTERN_FUNC(__imp__sub_00234360);
X86_FUNC(sub_00234360) {  // IEnemyStatDisplay
    HudScope scope(ctx.ecx, "IEnemyStatDisplay");
    __imp__sub_00234360(ctx, base);
}
X86_EXTERN_FUNC(__imp__sub_00236360);
X86_FUNC(sub_00236360) {  // IWeaponStatDisplay
    HudScope scope(ctx.ecx, "IWeaponStatDisplay");
    __imp__sub_00236360(ctx, base);
}

// Two more pieces of the HUD, drawn by objects that are not the HUD's own and anchored to a corner by the game (issue #14), so each
// goes to its edge whatever it drew. The item's message ("Stake" between two marks, 5 s after an item is picked up) is drawn by
// IInventory::RenderGotMessage at x 78 to 108 + its width, above the weapon panel: to the left edge with it. IInventory::PostRender
// itself is not hooked, as it also draws the whole-screen inventory. The level's opening caption (place and time, the level table's
// introtext) is ILevelProperties::PostRender, right-justified at x 560 for introtextlocation 1 (top right), which every level uses.
X86_EXTERN_FUNC(__imp__sub_002272C0);
X86_FUNC(sub_002272C0) {  // IInventory::RenderGotMessage
    HudScope scope(ctx.ecx, "IInventory::RenderGotMessage", int(hudplace::Mode::Left));
    __imp__sub_002272C0(ctx, base);
}
X86_EXTERN_FUNC(__imp__sub_0010E4F0);
X86_FUNC(sub_0010E4F0) {  // ILevelProperties
    HudScope scope(ctx.ecx, "ILevelProperties", int(hudplace::Mode::Right));
    __imp__sub_0010E4F0(ctx, base);
}

// TIF_Render_Implement::View_InternalSetup builds the projection and the culling planes from the half fields of view, so
// widening the horizontal one here shows more and culls less alike. The vertical one and the stored value stay, as
// View_SetViewport reads the stored value back and would widen it again.
X86_EXTERN_FUNC(__imp__sub_002A4870);
X86_FUNC(sub_002A4870) {
    const uint32_t stored = kernel::R32(kHalfFovX);
    if (!g_in_level || !app::Widescreen() || kernel::R32(kViewW) != kGuestW || kernel::R32(kViewH) != kGuestH) {
        __imp__sub_002A4870(ctx, base);
        return;
    }
    const float x = std::atan(std::tan(std::bit_cast<float>(stored)) * (app::WideAspect() / kConsoleAspect));
    kernel::W32(kHalfFovX, std::bit_cast<uint32_t>(x));
    __imp__sub_002A4870(ctx, base);
    kernel::W32(kHalfFovX, stored);
}

// The HUD's item (IWeaponStatDisplay::RenderViewItem) is a small 3D view: TGORender::CustomViewport_Render first draws a 2D
// quad over its rectangle at z 1 with ZFUNC ALWAYS and z writes on (Context_ClearDepthRect), so the world can't hide it,
// then sets a viewport on the same rectangle and draws the item. The quad is 2D, so it's pulled towards the middle with
// the rest of the HUD, and the viewport has to follow or the item is drawn beside its ring and behind the world.
bool g_custom_viewport = false;

X86_EXTERN_FUNC(__imp__sub_00098020);
X86_FUNC(sub_00098020) {
    g_custom_viewport = true;
    __imp__sub_00098020(ctx, base);
    g_custom_viewport = false;
}

// CD3DMatrixState::SetViewport(D3DVIEWPORT8*), which View_InternalSetup calls once the projection is built: within a
// custom view, narrowed and moved as gpu::SqueezeScreenX places 2D over the same rectangle (hudplace::PlaceViewport: nothing about as
// wide as the frame; as the HUD object it is drawn by is placed, which t_hud_mode holds, else towards the middle), and kept inside the quad
// where it lands between pixels. Only the device's viewport changes, so the item keeps the console's projection.
X86_EXTERN_FUNC(__imp__sub_002A3830);
X86_FUNC(sub_002A3830) {
    const uint32_t vp = kernel::R32(ctx.esp + 4);
    const float f = kConsoleAspect / app::FrameAspect();
    const uint32_t x = vp ? kernel::R32(vp) : 0, w = vp ? kernel::R32(vp + 8) : 0;
    if (!g_custom_viewport || !g_in_level || !vp || f >= 1.0f) {
        __imp__sub_002A3830(ctx, base);
        return;
    }
    const hudplace::Span span = hudplace::PlaceViewport(x, w, kGuestW, f, t_hud_mode);
    if (!span.moved) {
        __imp__sub_002A3830(ctx, base);
        return;
    }
    kernel::W32(vp, span.x);
    kernel::W32(vp + 8, span.width);
    LOG_FIRST(4, "widescreen: the HUD item's view at x %u, %u wide, is drawn at x %u, %u wide (%s)", x, w, span.x, span.width,
              hudplace::Name(t_hud_mode));
    __imp__sub_002A3830(ctx, base);
    kernel::W32(vp, x);
    kernel::W32(vp + 8, w);
}

// TGameManagerImplementation::MapSet: only a level has a map. Each level, and the front end, is its own process.
X86_EXTERN_FUNC(__imp__sub_00018800);
X86_FUNC(sub_00018800) {
    g_in_level = true;
    __imp__sub_00018800(ctx, base);
    extras::LevelStarted(ctx);
    snapback::LevelStarted(ctx);
}

bool InLevel() { return g_in_level; }

// With widescreen off these change nothing, as the frame's shape is 4:3; they stay in place for the menu to turn it on.
void WidescreenInit() {
    // up to 2.4:1, every 21:9 screen (2560x1080, 3440x1440, 3840x1600); wider ones get bars at the sides
    app::g_max_frame_aspect = 2.4f;
    app::g_frame_43 = true;
    gpu::g_wide_targets = true;
    gpu::g_screen_space_hook = ScreenSpace;
    gpu::g_screen_space_test = Is2D;
    gpu::g_screen_space_place = PlaceScreenSpace;
    gpu::g_screen_space_measure = MeasureScreenSpace;
}
