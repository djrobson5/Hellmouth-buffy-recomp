// The in-game menu: F10 (or both stick clicks together) opens it over the game, which stands still behind it. It
// holds the settings that take effect at once; the rest stay in the launcher. Also [window] pause_unfocused and
// mute_unfocused: the same standstill, or silence, while another window has the focus.
//
// What the menu is and does is app/menu_model.h (no drawing, no clock); how it looks is app/menu_paint.h. This file joins them to the rest of the
// program: it turns the keyboard, the pointer, the controllers and the window's messages into the model's events, plays the sound each event calls
// for, saves and quits when the model says, masks what is held from the game as the menu opens and closes, and holds the game still.
//
// Standing still: the title's thread waits in Hold at its next Swap (xdk/d3d8.cpp), the last picture shown again
// with the menu over it; the guest's clocks stop (kernel::Freeze) and the sound output stops taking samples, so
// nothing in the game moves on, and it carries on from the same moment.
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <SDL3/SDL.h>
#endif

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include <imgui.h>

#include "app/app.h"
#include "app/menu_fonts.h"
#include "app/menu_model.h"
#include "app/menu_paint.h"
#include "app/overlay_font.h"
#include "app/touch_host.h"
#include "audio/menu_sound.h"
#include "core/guide.h"
#include "core/input.h"
#include "core/key_edit.h"
#include "core/keys.h"
#include "core/log.h"
#include "gpu/backend.h"
#include "kernel/kernel.h"

namespace keys {
void Swallow();  // keyboard.cpp: keys down now are not read again until released
}

namespace app {

namespace {

std::atomic<bool> g_open{false}, g_focus{true}, g_held{false};
// controller buttons held as the menu opened or closed, kept from the game until released: buttons, analog
std::atomic<uint16_t> g_mask_buttons[4];
std::atomic<uint8_t> g_mask_analog[4];
std::atomic<bool> g_combo[4];
std::atomic<bool> g_pads_fresh{false};  // the menu just opened: what's held now isn't a new press for it
ImFont* g_font = nullptr;
constexpr float kFontPixels = 48.0f;  // the atlas size; drawn smaller with UiScale

using Clock = std::chrono::steady_clock;

#ifdef _WIN32
constexpr bool kMacHost = false;
#else
constexpr bool kMacHost = true;
#endif

void MaskHeld() {
    for (int port = 0; port < 4; port++) {
        input::Pad p = input::Raw(port);
        uint8_t a = 0;
        for (int i = 0; i < 8; i++)
            if (p.analog[i] > 30) a |= uint8_t(1u << i);
        g_mask_buttons[port] = p.buttons;
        g_mask_analog[port] = a;
        // stick clicks already down don't open it: the pair that closed the menu would open it again at the next read
        g_combo[port] = (p.buttons & 0xC0) == 0xC0;
    }
    keys::Swallow();
}

// the model's clock: seconds since the first call
double Now() {
    static const Clock::time_point start = Clock::now();
    return std::chrono::duration<double>(Clock::now() - start).count();
}

menu::Painter g_painter;

void SaveSettings() {
    if (kGame.save_settings) kGame.save_settings();
    else Save();
    LOGR("menu: settings saved");
}

void PostQuit() {
#ifdef _WIN32
    PostMessageW(static_cast<HWND>(Window()), WM_CLOSE, 0, 0);
#else
    SDL_Event quit{};
    quit.type = SDL_EVENT_QUIT;
    SDL_PushEvent(&quit);
#endif
}

// `m` is the keys now: make them the keys the game reads (the model saves the settings when the menu closes)
void ApplyKeys(const keys::Map& m, const keys::Outcome& o) {
    if (!o.touched) return;
    keys::Apply(m, o.touched);
    for (uint32_t a = 0; a < keys::kCount; a++)
        if (o.touched & (1u << a)) LOGR("menu: keyboard.%s = %s", keys::kSettingKeys[a], keys::ListText(m.vk[a]).c_str());
}

// the model, made at the first use (every call into it is made with UiLock held: it is not thread safe)
menu::Menu& Model() {
    static menu::Menu model([] {
        menu::Env e;
        e.windows = !kMacHost;
        e.settings = [] {
            // the touch controls' rows only where they can be active (a phone, or XBE_TOUCH_FORCE=1)
            std::vector<cfg::Desc> l = SettingsList();
            l.erase(std::remove_if(l.begin(), l.end(), touchhost::Unavailable), l.end());
            return l;
        };
        e.keyboard_on = [] { return Get().keyboard; };
        e.sounds_on = [] { return Get().menu_sounds; };
        e.achievements = [] {
            std::vector<menu::AchRow> rows;
            for (const ach::Entry& a : ach::Entries()) rows.push_back({a.title, a.desc, a.earned, a.when, a.id, a.points, a.count, a.target});
            return rows;
        };
        if (kGame.achievements_credit) e.achievements_credit = kGame.achievements_credit;
        // the Game page's "Show a test note", right under Achievement notes (the setting is listed only for a game with achievements)
        e.actions.push_back({"achievements.notify", "Show a test note",
                             "Shows a note like the one an earned achievement gets, in the corner of the screen, to check that it shows (in a window or "
                             "full screen). Nothing is earned, saved or sent.",
                             [] {
                                 const bool on = ach::TestNote();
                                 return menu::ActionResult{on ? "A test note is showing in the corner of the screen."
                                                              : "Shown, but Achievement notes is off: real ones will not show until it is on.",
                                                           !on};
                             }});
        // the game's guide, if it has one (core/guide.h), and your place in it: a small file in the data folder, never in the app
        e.guide = [] { return guide::Current(); };
        e.guide_place = [] { return guide::ReadText(guide::PlaceFile(DataDir())); };
        e.guide_place_save = [](const std::string& text) {
            const std::filesystem::path file = guide::PlaceFile(DataDir());
            if (!guide::WriteText(file, text)) LOGR("menu: the place in the guide could not be written to %s", file.string().c_str());
        };
        e.keys_now = [] { return keys::Current(); };
        e.default_keys = [](uint32_t a) { return DefaultKeys(a); };
        e.keys_apply = ApplyKeys;
        e.setting_changed = [](const cfg::Desc& d) {
            const std::string k = std::string(d.section) + "." + d.key;
            if (k == "graphics.colour_look") gpu::g_colour_look = std::min(Get().colour_look, gpu::kColourLooks - 1);
            if (kGame.setting_changed) kGame.setting_changed(d);
            LOGR("menu: %s = %s", k.c_str(), cfg::ValueText(d).c_str());
        };
        return e;
    }());
    return model;
}

// what an event did, besides its sound: the menu opening or closing (what is held is kept from the game), the settings saved, the game quit
void Apply(const menu::Result& r) {
    audio::menu_sound::Play(r.sound.cue, r.sound.value);
    if (r.opened) {
        g_open = true;
        MaskHeld();
        g_pads_fresh = true;
        LOGR("menu: open");
    }
    if (r.closed) {
        MaskHeld();
        if (r.save) SaveSettings();
        g_open = false;
        g_painter.EndDrag();
        LOGR("menu: closed");
    }
    if (r.quit_game) {
        if (r.save) SaveSettings();
        PostQuit();
    }
}

void Open(menu::Source how) {
#ifndef _WIN32
    if (!g_ui_ready) return;  // the picture from the CPU has no menu to draw, and the game would stand still for nothing
#endif
    std::lock_guard lock(UiLock());
    if (g_open.load()) return;
    Apply(Model().Open(Now(), how));
}

void Close() {
    std::lock_guard lock(UiLock());  // the keys are saved as they stand: not while a key is being changed
    if (!g_open.load()) return;
    Apply(Model().Close(Now()));
}

void Toggle(menu::Source how) {
    if (g_open) Close();
    else Open(how);
}

// the host's settings the menu shows (IsLive) and the page each goes on (PageOf) are in settings_list.cpp

const char* const kPages[4] = {"Picture", "Controls", "Game", "Achievements"};

// the controllers while the menu is open, as the model's buttons: the buttons and the sticks that went down since the last look, the directions
// repeating while held. B while a key is waited for ends the wait (the model's Back); Start and both stick clicks again go back to the game.
void FeedPads() {
    using menu::Button;
    static input::Pad last{};
    static menu::HoldRepeat repeat[4];
    static bool let_go[4];  // a direction held as the menu opened (running, then both stick clicks) does nothing until it has been let go
    input::Pad p{};
    for (int port = 0; port < 4; port++) {
        input::Pad q = input::Raw(port);
        if (!q.connected) continue;
        p.buttons |= q.buttons;
        for (int i = 0; i < 8; i++) p.analog[i] = std::max(p.analog[i], q.analog[i]);
        if (std::abs(q.lx) > std::abs(p.lx)) p.lx = q.lx;
        if (std::abs(q.ly) > std::abs(p.ly)) p.ly = q.ly;
        if (std::abs(q.rx) > std::abs(p.rx)) p.rx = q.rx;
        if (std::abs(q.ry) > std::abs(p.ry)) p.ry = q.ry;
    }
    if (g_pads_fresh.exchange(false)) {
        last = p;
        for (menu::HoldRepeat& r : repeat) r = menu::HoldRepeat();
        for (bool& l : let_go) l = true;
    }
    auto pressed = [&](uint16_t bit) { return (p.buttons & bit) && !(last.buttons & bit); };
    auto analog_pressed = [&](int i) { return p.analog[i] > 30 && !(last.analog[i] > 30); };
    const bool both = (p.buttons & 0xC0) == 0xC0, both_was = (last.buttons & 0xC0) == 0xC0;
    constexpr int kDead = int(0.3f * 32767.0f);
    {
        std::lock_guard lock(UiLock());
        if (g_open.load()) {
            menu::Menu& m = Model();
            const double now = Now();
            const bool held[4] = {(p.buttons & 0x01) != 0 || p.ly > kDead, (p.buttons & 0x02) != 0 || p.ly < -kDead, (p.buttons & 0x04) != 0 || p.lx < -kDead,
                                  (p.buttons & 0x08) != 0 || p.lx > kDead};
            static const Button dirs[4] = {Button::Up, Button::Down, Button::Left, Button::Right};
            for (int i = 0; i < 4 && g_open.load(); i++) {
                if (let_go[i]) {
                    if (held[i]) continue;
                    let_go[i] = false;
                }
                if (repeat[i].Update(held[i], now)) Apply(m.Press(dirs[i], menu::Source::Pad, now));
            }
            struct Face {
                int analog;
                Button button;
            };
            // (the triggers, LT and RT, are a screen up and down in the Guide's reader; the model does nothing with them elsewhere)
            static const Face faces[] = {{0, Button::Accept}, {1, Button::Back}, {2, Button::Remove}, {3, Button::Quit}, {5, Button::PagePrev}, {4, Button::PageNext},
                                         {6, Button::ScreenPrev}, {7, Button::ScreenNext}};
            for (const Face& f : faces)
                if (g_open.load() && analog_pressed(f.analog)) Apply(m.Press(f.button, menu::Source::Pad, now));
            // the right stick scrolls the Guide's reader smoothly: up to kStickSpeed design units a second, from the dead zone out
            static double stick_time = 0;
            const double dt = std::clamp(now - stick_time, 0.0, 0.1);
            stick_time = now;
            if (g_open.load() && m.GuideReading() && std::abs(p.ry) > kDead) {
                constexpr float kStickSpeed = 900.0f;
                const float push = (float(std::abs(p.ry)) - float(kDead)) / (32767.0f - float(kDead));
                Apply(m.GuideScrollBy((p.ry > 0 ? -1.0f : 1.0f) * push * kStickSpeed * float(dt), menu::Source::Pad, now));
            }
            if (g_open.load() && (pressed(0x10) || (both && !both_was))) Apply(m.Press(Button::Menu, menu::Source::Pad, now));
        }
    }
    last = p;
}

// the keyboard while the menu is open, as the model's buttons (Esc and F10 come from the window's own code, the key waited for from KeyCaptureDown).
// ImGui has the keys: the host's events (Mac) or its Windows backend feed it, and it repeats a held one as the controller's directions do.
void PollKeys(menu::Menu& m, double now) {
    using menu::Button;
    // the key that ends a wait was the model's; ImGui saw it too, and must not take it as a press for the menu
    static bool was_capturing = false;
    const bool capturing = m.Capturing();
    const bool skip = capturing || was_capturing;
    was_capturing = capturing;
    if (skip) return;
    struct Binding {
        ImGuiKey key;
        Button button;
        bool repeat;
    };
    static const Binding kBindings[] = {
        {ImGuiKey_UpArrow, Button::Up, true},       {ImGuiKey_DownArrow, Button::Down, true},       {ImGuiKey_LeftArrow, Button::Left, true},
        {ImGuiKey_RightArrow, Button::Right, true}, {ImGuiKey_Enter, Button::Accept, false},       {ImGuiKey_KeypadEnter, Button::Accept, false},
        {ImGuiKey_Backspace, Button::Back, false},  {ImGuiKey_X, Button::Remove, false},
        {ImGuiKey_Delete, Button::Remove, false},   {ImGuiKey_Y, Button::Quit, false},             {ImGuiKey_Q, Button::PagePrev, false},
        {ImGuiKey_PageUp, Button::PagePrev, false}, {ImGuiKey_E, Button::PageNext, false},         {ImGuiKey_PageDown, Button::PageNext, false},
    };
    for (const Binding& b : kBindings)
        if (g_open.load() && ImGui::IsKeyPressed(b.key, b.repeat)) Apply(m.Press(b.button, menu::Source::Key, now));
    // Space is Accept, except in the Guide's reader, where it is a screen down (with Shift, up): the model says which
    if (g_open.load() && ImGui::IsKeyPressed(ImGuiKey_Space, false)) Apply(m.Press(m.SpaceButton(ImGui::GetIO().KeyShift), menu::Source::Key, now));
}

// XBE_MENU_OPEN=<screen>[:pad], for looking at the menu without pressing anything (screenshots, the draws' checks): a second or so into the run the
// menu opens on that screen, with the keyboard's hints, or with the controller's after ":pad". Screens: picture, picture-scrolled, controls, game,
// achievements, guide (the Guide's reader, for a game that has one), guide-contents, keys, keys-end, capture (waiting for a key), refused (a key the menu
// refuses, F6), quit, reset. Unset or empty: this does nothing.
void DebugOpen(double now) {
    static const char* const env = std::getenv("XBE_MENU_OPEN");
    static bool done = !env || !*env;
    static int frames = 0;
    if (done || ++frames < 90) return;  // the game shows a picture first
    done = true;
    std::string screen = env;
    menu::Source how = menu::Source::Key;
    if (const size_t colon = screen.find(':'); colon != std::string::npos) {
        if (screen.substr(colon + 1) == "pad") how = menu::Source::Pad;
        screen.resize(colon);
    }
    Open(how);
    menu::Menu& m = Model();
    if (!m.IsOpen()) return;
    using menu::Button;
    auto to_keys = [&] {
        m.PickPage(1, now);
        for (int i = 0; i < m.ItemCount(); i++)
            if (m.ItemRow(i).kind == menu::RowKind::Link) {
                m.PickRow(i, now);
                m.PickRow(i, now);
                break;
            }
    };
    if (screen == "picture-scrolled") {
        for (int i = 0; i < 12; i++) m.Press(Button::Down, how, now);
    } else if (screen == "controls") {
        m.PickPage(1, now);
    } else if (screen == "game") {
        m.PickPage(2, now);
    } else if (screen == "achievements") {
        m.PickPage(3, now);
        m.Press(Button::Down, how, now);
    } else if (screen == "guide" || screen == "guide-contents") {
        m.PickPage(menu::kGuidePage, now);
        if (screen == "guide-contents") m.Press(Button::Remove, how, now);
    } else if (screen == "keys" || screen == "keys-end" || screen == "capture" || screen == "refused") {
        to_keys();
        if (screen == "keys-end")
            for (int i = 0; i < 21; i++) m.Press(Button::Down, how, now);
        if (screen == "capture" || screen == "refused") m.Press(Button::Accept, how, now);
        if (screen == "refused") m.KeyDown(0x75, false, now);
    } else if (screen == "quit") {
        m.Press(Button::Quit, how, now);
    } else if (screen == "reset") {
        to_keys();
        for (int i = 0; i < 21; i++) m.Press(Button::Down, how, now);
        m.Press(Button::Accept, how, now);
    } else if (screen != "picture") {
        LOGR("menu: XBE_MENU_OPEN: no screen called '%s'", screen.c_str());
    }
}

}  // namespace

std::atomic<bool> g_ui_ready{false};
void* (*g_ui_picture)(const std::filesystem::path& png) = nullptr;

#ifndef _WIN32
// A launcher offers the menu's settings, those the menu can't change as they're read as the game starts, the game's own
// options (GameInfo::options, on the game's page; not those marked menu_only), and the keys the menu lists. The rest of the file does nothing on this host, and renderer's other choice is the CPU's picture.
std::string LauncherFields(const cfg::Desc& d) {
    const std::string k = std::string(d.section) + "." + d.key;
    if (d.menu_only) return {};  // the menu and the settings file alone
    if (touchhost::Unavailable(d)) return {};
    if (std::string(d.section) == "keyboard" && d.type == cfg::Type::String)
        return "\"page\": \"Keys\", \"advanced\": true";
    for (const auto& o : kGame.options)
        if (std::string(o.section) == d.section && std::string(o.key) == d.key) return std::string("\"page\": \"") + kPages[2] + "\"";
    if (!IsLive(d) && k != "display.mode" && k != "display.width" && k != "display.height") return {};
    return std::string("\"page\": \"") + kPages[PageOf(d)] + "\"";
}
#endif

bool OverlayOpen() { return g_open.load(); }

bool KeyCaptureDown(uint32_t vk, bool repeat) {
    if (!g_open.load()) return false;
    std::lock_guard lock(UiLock());
    menu::Menu& m = Model();
    if (!g_open.load() || !m.Capturing()) return false;  // not waiting: the press is the menu's and the game's as ever
    const double now = Now();
    const menu::Result r = m.KeyDown(vk, repeat, now);
    Apply(r);
    if (r.consumed && !repeat && m.NoteBad() && !m.Note(now).empty()) LOGR("menu: key refused: %s", m.Note(now).c_str());
    return r.consumed;
}
#ifdef __ANDROID__
// the game does not run while the app is away: the title's thread waits at its next Swap (Hold), the guest's clocks stopped and the sound silent
bool Paused() { return g_open.load() || (Get().pause_unfocused && !g_focus.load()) || InBackground(); }
#else
bool Paused() { return g_open.load() || (Get().pause_unfocused && !g_focus.load()); }
#endif
bool Held() { return g_held.load(); }
bool Muted() { return g_held.load() || (Get().mute_unfocused && !g_focus.load()); }

bool Focused() { return g_focus.load(); }

void SetFocus(bool focus) {
    if (g_focus.exchange(focus) == focus) return;
    // keys held across the switch (Alt-Tab's Alt) wait to be let go, and taps from before it are dropped
    keys::Swallow();
    if (Get().pause_unfocused || Get().mute_unfocused || !Get().background_input)
        LOGR("window: %s", focus ? "back in front" : "in the background");
}

void Hold(const std::function<void()>& present) {
    if (!Paused()) return;
    kernel::Freeze(true);
    g_held = true;
    LOG_FIRST(4, "pause: the game waits (%s)", g_open ? "menu" : "in the background");
    auto t0 = std::chrono::steady_clock::now();
    while (Paused()) {
        if (g_open) FeedPads();
        present();
        // a menu at the screen's pace (V-Sync waits too); behind another window, slower
        std::this_thread::sleep_for(std::chrono::milliseconds(g_focus ? 8 : 50));
    }
    g_held = false;
    kernel::Freeze(false);
    LOG_FIRST(4, "pause: %.1f s", std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count());
}

void OverlayPad(int port, input::Pad& p) {
    if (port < 0 || port > 3) return;
    bool both = (p.buttons & 0xC0) == 0xC0;
    if (both && !g_combo[port].exchange(true)) {
        Open(menu::Source::Pad);
        g_mask_buttons[port] = uint16_t(g_mask_buttons[port] | 0xC0);
    }
    if (!both) g_combo[port] = false;
    if (g_open) {
        bool c = p.connected;
        p = input::Pad{};
        p.connected = c;
        return;
    }
    // what was held as the menu opened or closed stays away from the game until let go
    uint16_t mb = g_mask_buttons[port];
    if (mb) {
        g_mask_buttons[port] = uint16_t(mb & p.buttons);
        p.buttons = uint16_t(p.buttons & ~mb);
    }
    uint8_t ma = g_mask_analog[port];
    if (ma) {
        uint8_t still = 0;
        for (int i = 0; i < 8; i++)
            if (ma & (1u << i)) {
                if (p.analog[i] > 30) still |= uint8_t(1u << i);
                p.analog[i] = 0;
            }
        g_mask_analog[port] = still;
    }
}

#ifndef _WIN32
void OverlayToggle() { Toggle(menu::Source::Key); }

bool OverlayEscape() {
    if (!g_open) return false;
    std::lock_guard lock(UiLock());
    if (g_open.load()) Apply(Model().Press(menu::Button::Back, menu::Source::Key, Now()));  // back out of a question, the keys, or the menu
    return true;
}
#else
// the virtual-key code of kKeys for a WM_KEYDOWN: Shift, Ctrl and Alt come without a side, which the scancode and the extended bit tell
static uint32_t KeyOfMessage(uintptr_t wp, intptr_t lp) {
    const bool extended = (lp & (intptr_t(1) << 24)) != 0;
    const uint32_t scan = uint32_t(lp >> 16) & 0xFF;
    switch (wp) {
        case VK_SHIFT: return scan == 0x36 ? VK_RSHIFT : VK_LSHIFT;
        case VK_CONTROL: return extended ? VK_RCONTROL : VK_LCONTROL;
        case VK_MENU: return extended ? VK_RMENU : VK_LMENU;
        default: return wp < 256 ? uint32_t(wp) : 256u;
    }
}

bool KeyCaptureMessage(uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result) {
    uint32_t vk;
    bool repeat = false;
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN:
            if (msg == WM_SYSKEYDOWN && wp == VK_F4) return false;  // Alt+F4 still closes the window
            vk = KeyOfMessage(wp, lp);
            repeat = (lp & (intptr_t(1) << 30)) != 0;
            break;
        case WM_LBUTTONDOWN: vk = VK_LBUTTON; break;
        case WM_RBUTTONDOWN: vk = VK_RBUTTON; break;
        case WM_MBUTTONDOWN: vk = VK_MBUTTON; break;
        case WM_XBUTTONDOWN: vk = HIWORD(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2; break;
        default: return false;
    }
    if (!KeyCaptureDown(vk, repeat)) return false;
    *result = msg == WM_XBUTTONDOWN ? TRUE : 0;  // WM_XBUTTONDOWN is answered with TRUE
    return true;
}

bool OverlayMessage(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result) {
    bool repeat = lp & (intptr_t(1) << 30);
    // a press the keyboard player's pad may not be read during (a tap shorter than a frame)
    switch (msg) {
        case WM_KEYDOWN:
        case WM_SYSKEYDOWN: keys::Latch(uint32_t(wp)); break;
        case WM_LBUTTONDOWN: keys::Latch(VK_LBUTTON); break;
        case WM_RBUTTONDOWN: keys::Latch(VK_RBUTTON); break;
        case WM_MBUTTONDOWN: keys::Latch(VK_MBUTTON); break;
        case WM_XBUTTONDOWN: keys::Latch(HIWORD(wp) == XBUTTON1 ? VK_XBUTTON1 : VK_XBUTTON2); break;
    }
    if (msg == WM_INPUT || msg == WM_MOUSEWHEEL || msg == WM_CREATE || msg == WM_ACTIVATE) keys::Mouse(hwnd, msg, wp, lp);
    switch (msg) {
        case WM_SYSKEYDOWN:
        case WM_KEYDOWN:
            if (wp == VK_F10) {  // a system key: also keeps Windows from starting menu mode
                if (!repeat) Toggle(menu::Source::Key);
                *result = 0;
                return true;
            }
            if (wp == VK_ESCAPE && g_open) {
                if (!repeat) {
                    std::lock_guard lock(UiLock());
                    if (g_open.load()) Apply(Model().Press(menu::Button::Back, menu::Source::Key, Now()));  // back out of a question, the keys, or the menu
                }
                *result = 0;
                return true;
            }
            break;
        case WM_SYSKEYUP:
            if (wp == VK_F10) {
                *result = 0;
                return true;
            }
            break;
        case WM_SYSCOMMAND:
            // Alt or F10 alone would put the window in menu mode (it has none) and hold the next key: Alt is the
            // walk key. Alt+Space, Alt+F4 and Alt+Tab are other commands and still work.
            if ((wp & 0xFFF0) == SC_KEYMENU && lp == 0) {
                *result = 0;
                return true;
            }
            break;
        case WM_SETCURSOR:
            // the pointer is hidden over the game, shown with the menu (ImGui sets it then)
            if (LOWORD(lp) == HTCLIENT && !g_open) {
                SetCursor(nullptr);
                *result = TRUE;
                return true;
            }
            break;
    }
    (void)hwnd;
    return false;
}
#endif

void OverlayInit() {
    ImGuiIO& io = ImGui::GetIO();
    ImFontConfig fc;
    fc.OversampleH = 2;
    // Latin with its accents (the Latin-1 and Extended-A letters: French, German, Spanish, Italian, Portuguese,
    // Polish, Dutch, Swedish), general punctuation, and Cyrillic: the menu's own text and the subtitles' languages
    static const ImWchar kRanges[] = {0x0020, 0x024F, 0x0400, 0x052F, 0x2000, 0x206F, 0x20AC, 0x20AC, 0x2122, 0x2122, 0};
    g_font = io.Fonts->AddFontFromMemoryCompressedTTF(overlay_font_compressed_data, int(overlay_font_compressed_size),
                                                      kFontPixels, &fc, kRanges);
    io.FontDefault = g_font;
    if (!menu::LoadFonts(io)) LOGR("menu: its fonts did not load, the menu is drawn in the default font");
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;  // the controllers come from the menu's own reading (FeedPads, as buttons for the model); the Win32 backend's XInput reading is compiled out
    ImGuiStyle& st = ImGui::GetStyle();
    ImGui::StyleColorsDark(&st);
    st.WindowRounding = 6;
    st.FrameRounding = 4;
    st.GrabRounding = 4;
    st.WindowBorderSize = 1;
    ImVec4* c = st.Colors;
    c[ImGuiCol_WindowBg] = ImVec4(0.07f, 0.06f, 0.05f, 0.94f);
    c[ImGuiCol_Border] = ImVec4(0.55f, 0.45f, 0.25f, 0.6f);
    c[ImGuiCol_FrameBg] = ImVec4(0.20f, 0.17f, 0.12f, 1.0f);
    c[ImGuiCol_FrameBgHovered] = ImVec4(0.32f, 0.26f, 0.16f, 1.0f);
    c[ImGuiCol_FrameBgActive] = ImVec4(0.40f, 0.32f, 0.18f, 1.0f);
    c[ImGuiCol_SliderGrab] = c[ImGuiCol_CheckMark] = ImVec4(0.85f, 0.70f, 0.40f, 1.0f);
    c[ImGuiCol_SliderGrabActive] = ImVec4(0.95f, 0.80f, 0.50f, 1.0f);
    c[ImGuiCol_Button] = c[ImGuiCol_Header] = c[ImGuiCol_Tab] = ImVec4(0.26f, 0.21f, 0.13f, 1.0f);
    c[ImGuiCol_ButtonHovered] = c[ImGuiCol_HeaderHovered] = c[ImGuiCol_TabHovered] = ImVec4(0.42f, 0.33f, 0.18f, 1.0f);
    c[ImGuiCol_ButtonActive] = c[ImGuiCol_HeaderActive] = c[ImGuiCol_TabSelected] = ImVec4(0.52f, 0.40f, 0.20f, 1.0f);
    c[ImGuiCol_NavHighlight] = ImVec4(0.95f, 0.80f, 0.45f, 1.0f);
    c[ImGuiCol_Separator] = ImVec4(0.55f, 0.45f, 0.25f, 0.5f);
    c[ImGuiCol_TitleBgActive] = ImVec4(0.26f, 0.21f, 0.13f, 1.0f);
}

float UiScale() {
    float h = ImGui::GetMainViewport()->Size.y;
    return std::max(16.0f, h / 720.0f * 20.0f) / kFontPixels;
}

void DrawOverlay(double fps) {
    ImGuiIO& io = ImGui::GetIO();
    // the game's own pointer is hidden; ImGui's shows with the menu
    if (g_open) io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    else io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    ach::Frame();  // once per presented frame, whatever is up: RecompLauncher's messages (that it shows the notes) are read here
    ach::DrawNotes(UiScale());
    if (gpu::g_pack_off) {  // F8: a reminder in the corner (screenshots are taken before it is drawn)
        const ImGuiViewport* v = ImGui::GetMainViewport();
        float f = ImGui::GetFontSize() * UiScale();
        ImGui::GetForegroundDrawList()->AddText(nullptr, f, ImVec2(v->Pos.x + f, v->Pos.y + f * 0.8f), IM_COL32(255, 220, 90, 230),
                                                "Texture packs off (F8)");
    }
    DrawSubtitles(UiScale());
    touchhost::Draw();  // the on-screen controls, while they are shown (never with the menu up)

    menu::Menu& m = Model();
    const double now = Now();
    DebugOpen(now);
    // the menu is drawn while it is open and while it fades out (the game goes on behind the fade)
    if (!m.Visible(now)) {
        g_painter.EndDrag();
        return;
    }
    if (g_open) {
        Apply(m.Tick(now));  // the wait for a key running out
        if (g_open) PollKeys(m, now);
    }

    // the frame rate the game ran at before it stood still (the rate of the picture shown again with the menu over it means nothing)
    static float running_fps = 0;
    if (!g_held && fps > 0) running_fps = float(fps);

    // the game's picture beside the title, from the data folder like the app's icon
    // (the file is looked for once; the renderer keeps the picture and says null while it cannot make it yet, so it is asked each frame)
    static std::filesystem::path disc_file;
    static bool disc_looked = false;
    if (!disc_looked && kGame.menu_picture.file) {
        disc_looked = true;
        std::error_code error;
        for (const std::filesystem::path& place : {DataDir(), ExeDir(), ExeDir().parent_path() / "Resources"}) {
            const std::filesystem::path file = place / kGame.menu_picture.file;
            if (std::filesystem::exists(file, error)) {
                disc_file = file;
                break;
            }
        }
    }
    void* disc = g_ui_picture && !disc_file.empty() ? g_ui_picture(disc_file) : nullptr;

    const ImGuiViewport* vp = ImGui::GetMainViewport();
    menu::PaintIn in;
    in.menu = &m;
    in.now = now;
    in.draw = ImGui::GetBackgroundDrawList();
    in.pos = vp->Pos;
    in.size = vp->Size;
    in.fps = running_fps;
    in.disc = {disc, kGame.menu_picture.u0, kGame.menu_picture.v0, kGame.menu_picture.u1, kGame.menu_picture.v1};
    in.icon = [](const std::string& id) { return ach::MenuIcon(id); };
    // the pointer: the move that goes with the menu opening (the position it was left at, a few events queued) is not the player's; the hints become
    // key names only when the pointer moves after that, or a button goes down
    static bool pointer_ready = false;
    static float wheel = 0;
    if (!g_open) {
        pointer_ready = false;
        wheel = 0;
    } else if (ImGui::IsMousePosValid()) {
        in.mouse = io.MousePos;
        in.mouse_down = io.MouseDown[0];
        in.mouse_clicked = io.MouseClicked[0];
        if ((pointer_ready && (io.MouseDelta.x != 0 || io.MouseDelta.y != 0)) || io.MouseClicked[0]) m.PointerMoved();
        pointer_ready = true;
    }
    // the wheel: a row for each notch (a trackpad's fractions add up to one); in the Guide's reader it scrolls smoothly, by what it turned
    if (g_open && m.GuideReading()) {
        wheel = 0;
        if (io.MouseWheel != 0) Apply(m.GuideScrollBy(-io.MouseWheel * 80.0f, menu::Source::Mouse, now));
    } else if (g_open) {
        wheel += io.MouseWheel;
        const int notches = int(wheel);
        if (notches) {
            wheel -= float(notches);
            Apply(m.Scroll(-notches, now));
        }
    }
    std::vector<menu::Click> clicks;
    g_painter.Paint(in, clicks);
    // what the painter learned of the reader's text (how tall it is), for the scrolling: the model reads it from the next press on
    if (const menu::GuideLayout* layout = g_painter.GuideReport()) m.SetGuideLayout(*layout, now);
    for (const menu::Click& c : clicks) {
        if (!g_open) break;
        using menu::Click;
        switch (c.kind) {
            case Click::Row: Apply(m.PickRow(c.a, now)); break;
            case Click::Slider: Apply(m.DragSlider(c.a, c.fraction, now)); break;
            case Click::Page: Apply(m.PickPage(c.a, now)); break;
            case Click::Slot: Apply(m.PickSlot(c.a, c.b, now)); break;
            case Click::Dialog: Apply(m.PickDialog(c.yes, now)); break;
            case Click::Sounds: Apply(m.ToggleSounds(now)); break;
            case Click::Scroll: Apply(m.Scroll(c.a, now)); break;
            case Click::Remove: Apply(m.RemoveSlot(c.a, c.b, now)); break;
            case Click::GuideScreen: Apply(m.Press(c.a < 0 ? menu::Button::ScreenPrev : menu::Button::ScreenNext, menu::Source::Mouse, now)); break;
            case Click::GuidePart: Apply(m.PickGuidePart(c.a, now)); break;
        }
    }
}

}  // namespace app
