// Keyboard and mouse play ([keyboard] in the settings file): keys press the console controller's buttons and move
// its left stick, on player 1's port (or player 2's), together with any controller there. The keys are read only
// while the game window has the focus, and the mouse buttons only with the pointer over the picture.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#define VK_RBUTTON 0x02
#endif

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "app/app.h"
#include "core/input.h"
#include "core/key_edit.h"
#include "core/keys.h"
#include "core/log.h"

namespace keys {

std::atomic<bool> g_used{false};  // a key or mouse button has pressed something since the start

namespace {

// each action's keys, as virtual-key codes: read from the settings at the first read, and again when the menu changes them
// (Apply). The window thread, the pad's thread and the menu all come here, so a read takes the snapshot that was current and
// keeps it for as long as it needs it.
std::mutex g_bindings_mutex;
std::shared_ptr<const Map> g_bindings;

std::shared_ptr<const Map> Get() {
    std::lock_guard lock(g_bindings_mutex);
    if (!g_bindings) {
        const app::Settings& s = app::Get();
        std::vector<std::string> unknown;
        for (uint32_t a = 0; a < kCount; a++) {
            unknown.clear();
            ParseList(s.keys[a], &unknown);
            for (const std::string& name : unknown) LOGW("keyboard: unknown key \"%s\" for %s", name.c_str(), kSettingKeys[a]);
        }
        g_bindings = std::make_shared<Map>(ParseMap(s.keys));
        LOGR("keyboard: %s, player %u", s.keyboard ? "on" : "off", s.keyboard_player);
    }
    return g_bindings;
}

// keys held as the in-game menu opened or closed: not read again until let go (Esc closing it would pause the game)
std::atomic<uint64_t> g_swallowed[4];

// keys pressed since the keyboard player's pad was last read (window thread: Latch): a tap shorter than the game's
// frame still counts
std::atomic<uint64_t> g_latched[4];

// the mouse since the pad was last read (window thread: Mouse): raw movement in counts, wheel notches
std::atomic<int32_t> g_mouse_dx{0}, g_mouse_dy{0}, g_wheel{0};
float g_aim_x = 0, g_aim_y = 0;  // the aim the mouse holds the stick at, easing back when it stops

#ifdef _WIN32
bool KeyNow(uint8_t vk) { return (GetAsyncKeyState(vk) & 0x8000) != 0; }
bool InFront() {
    HWND w = static_cast<HWND>(app::Window());
    return w && GetForegroundWindow() == w;
}
#else
std::atomic<uint64_t> g_held[4];  // the window thread: Held
std::atomic<bool> g_over{false};
bool KeyNow(uint8_t vk) { return (g_held[vk >> 6].load() & (1ull << (vk & 63))) != 0; }
bool InFront() { return app::Window() && app::Focused(); }
#endif

bool Down(uint8_t vk, bool mouse_ok) {
    bool mouse = vk <= 0x06 && vk != 0x03;
    if (mouse && !mouse_ok) return false;
    bool down = KeyNow(vk) || (g_latched[vk >> 6].load() & (1ull << (vk & 63)));
    uint64_t bit = 1ull << (vk & 63);
    std::atomic<uint64_t>& w = g_swallowed[vk >> 6];
    if (w.load() & bit) {
        if (down) return false;
        w &= ~bit;
    }
    return down;
}

}  // namespace

void Latch(uint32_t vk) {
    auto one = [](uint32_t v) { g_latched[(v >> 6) & 3] |= 1ull << (v & 63); };
#ifdef _WIN32
    // the window's messages name Shift, Ctrl and Alt without a side: both sides count
    if (vk == VK_SHIFT) one(VK_LSHIFT), one(VK_RSHIFT);
    else if (vk == VK_CONTROL) one(VK_LCONTROL), one(VK_RCONTROL);
    else if (vk == VK_MENU) one(VK_LMENU), one(VK_RMENU);
    else
#endif
    if (vk < 256) one(vk);
}

#ifndef _WIN32
void Held(uint32_t vk, bool down) {
    if (vk >= 256) return;
    if (down) g_held[vk >> 6] |= 1ull << (vk & 63);
    else g_held[vk >> 6] &= ~(1ull << (vk & 63));
}
void MouseMoved(int32_t dx, int32_t dy) {
    g_mouse_dx += dx;
    g_mouse_dy += dy;
}
void Wheel(int32_t notches) { g_wheel += notches; }
void PointerOver(bool over) { g_over = over; }
void Mouse(void*, uint32_t, uintptr_t, intptr_t) {}
#else
void Mouse(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp) {
    static bool registered = false;
    if (!registered && hwnd) {
        RAWINPUTDEVICE d{0x01, 0x02, 0, static_cast<HWND>(hwnd)};  // generic desktop, mouse; no RIDEV_NOLEGACY
        registered = RegisterRawInputDevices(&d, 1, sizeof d) != FALSE;
    }
    if (msg == WM_INPUT) {
        RAWINPUT r;
        UINT size = sizeof r;
        if (GetRawInputData(reinterpret_cast<HRAWINPUT>(lp), RID_INPUT, &r, &size, sizeof(RAWINPUTHEADER)) != UINT(-1) &&
            r.header.dwType == RIM_TYPEMOUSE && !(r.data.mouse.usFlags & MOUSE_MOVE_ABSOLUTE)) {
            g_mouse_dx += r.data.mouse.lLastX;
            g_mouse_dy += r.data.mouse.lLastY;
        }
    } else if (msg == WM_MOUSEWHEEL) {
        g_wheel += GET_WHEEL_DELTA_WPARAM(wp) / WHEEL_DELTA;
    }
    (void)wp;
}
#endif

void Swallow() {
    for (auto& w : g_latched) w = 0;
    for (const Key& k : kKeys)
        if (KeyNow(k.vk)) g_swallowed[k.vk >> 6] |= 1ull << (k.vk & 63);
}

bool Claims(int port) {
    const app::Settings& s = app::Get();
    return s.keyboard && uint32_t(port) + 1 == s.keyboard_player;
}

bool Over() {
    if (!InFront()) return false;
#ifdef _WIN32
    HWND w = static_cast<HWND>(app::Window());
    POINT p;
    RECT r;
    if (!GetCursorPos(&p) || !ScreenToClient(w, &p) || !GetClientRect(w, &r)) return false;
    return p.x >= r.left && p.x < r.right && p.y >= r.top && p.y < r.bottom;
#else
    return g_over.load();
#endif
}

// input::Poll, after the game's own changes to the pad (kGame.pad): the keys go on top, so a layout made for the
// controller does not move them
void Merge(int port, input::Pad& p) {
    const app::Settings& s = app::Get();
    if (!s.keyboard || uint32_t(port) + 1 != s.keyboard_player) return;
    const std::shared_ptr<const Map> b = Get();
    p.connected = true;  // the game sees a controller on the port, so the keys work without one plugged in
    if (!InFront() || app::OverlayOpen()) return;
    bool mouse_ok = Over();
    bool menus = app::kGame.in_menus && app::kGame.in_menus();
    bool held[kCount] = {};
    bool any = false;
    bool right_click = false;  // the right button held, in the menus going back instead of its action
    for (uint32_t a = 0; a < kCount; a++)
        for (uint8_t vk : b->vk[a]) {
            if (menus && s.mouse_menus && vk == VK_RBUTTON) {
                right_click = right_click || Down(vk, mouse_ok);
                continue;
            }
            if (Down(vk, mouse_ok)) {
                held[a] = true;
                any = true;
            }
        }
    for (auto& w : g_latched) w = 0;  // read once
    int32_t dx = g_mouse_dx.exchange(0), dy = g_mouse_dy.exchange(0), wheel = g_wheel.exchange(0);
    if (!mouse_ok) dx = dy = wheel = 0;
    if (menus && s.mouse_menus) {
        if (right_click) held[kB] = any = true;
        if (wheel > 0) held[kDpadUp] = any = true;
        if (wheel < 0) held[kDpadDown] = any = true;
    }
    // mouse aiming: while the ranged attack's keys are held, the mouse's movement holds the left stick over, as far as
    // it moved (about 40 counts for full tilt at 100%), easing back over a few frames when it stops
    float ax = 0, ay = 0;
    if (s.mouse_aim && !menus && held[kLeftTrigger]) {
        float k = float(s.mouse_sensitivity) / 100.0f / 40.0f;
        auto toward = [](float cur, float want) {
            float v = want != 0 ? want : cur * 0.6f;
            return std::fabs(v) < 0.02f ? 0.0f : std::max(-1.0f, std::min(1.0f, v));
        };
        g_aim_x = toward(g_aim_x, float(dx) * k);
        g_aim_y = toward(g_aim_y, float(s.mouse_invert_y ? dy : -dy) * k);
        ax = g_aim_x;
        ay = g_aim_y;
        if (ax != 0 || ay != 0) any = true;
    } else {
        g_aim_x = g_aim_y = 0;
    }
    if (!any) return;
    if (!g_used.exchange(true)) LOGR("keyboard: first key press");
    // in the game's menus Esc (Start's keys) goes back, and Enter (A's) goes on the way those menus take it
    if (menus) {
        bool start = held[kStart];
        if (app::kGame.menu_accept_start) {
            held[kStart] = held[kA];
            held[kA] = false;
        } else {
            held[kStart] = app::kGame.menu_start_with_a && held[kA] &&
                           (!app::kGame.start_with_a_now || app::kGame.start_with_a_now());
        }
        held[kB] = held[kB] || start;
    }
    // the left stick: the keys' direction at full tilt (a diagonal no further than a straight push), half with walk
    int mx = int(held[kMoveRight]) - int(held[kMoveLeft]), my = int(held[kMoveUp]) - int(held[kMoveDown]);
    if (mx || my) {
        float len = held[kWalk] ? 0.5f : 1.0f;
        if (mx && my) len *= 0.70710678f;
        p.lx = int16_t(std::lround(mx * len * 32767));
        p.ly = int16_t(std::lround(my * len * 32767));
    } else if (ax != 0 || ay != 0) {
        p.lx = int16_t(std::lround(ax * 32767));
        p.ly = int16_t(std::lround(ay * 32767));
    }
    // the analog buttons, A B X Y black white left trigger right trigger, as input::Pad::analog
    for (uint32_t i = 0; i < 8; i++)
        if (held[kA + i]) p.analog[i] = 255;
    // dpad up/down/left/right, start, back, left thumb, right thumb, as input::Pad::buttons
    const Action bits[8] = {kDpadUp, kDpadDown, kDpadLeft, kDpadRight, kStart, kBack, kLeftStick, kRightStick};
    for (int i = 0; i < 8; i++)
        if (held[bits[i]]) p.buttons |= uint16_t(1u << i);
}

// the first key bound to an action, for the game's button prompts and the overlay; empty when none. Follows the menu's changes.
std::string FirstKey(Action a) {
    const std::shared_ptr<const Map> b = Get();
    const char* n = b->vk[a].empty() ? nullptr : NameOf(b->vk[a][0]);
    return n ? n : "";
}

Map Current() {
    std::lock_guard lock(g_bindings_mutex);
    return ParseMap(app::Get().keys);
}

void Apply(const Map& m, uint32_t touched) {
    Get();  // the first read, if nothing has made it yet: it is of the settings before this change
    std::lock_guard lock(g_bindings_mutex);
    app::Settings& s = app::Get();
    for (uint32_t a = 0; a < kCount; a++)
        if (touched & (1u << a)) s.keys[a] = ListText(m.vk[a]);
    g_bindings = std::make_shared<Map>(ParseMap(s.keys));
}

}  // namespace keys
