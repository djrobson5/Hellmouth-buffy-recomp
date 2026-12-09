// The in-game menu: F10 (or both stick clicks together) opens it over the game, which stands still behind it. It
// holds the settings that take effect at once; the rest stay in the launcher. Also [window] pause_unfocused and
// mute_unfocused: the same standstill, or silence, while another window has the focus.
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
#include "app/overlay_font.h"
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
std::atomic<bool> g_dirty{false};
// controller buttons held as the menu opened or closed, kept from the game until released: buttons, analog
std::atomic<uint16_t> g_mask_buttons[4];
std::atomic<uint8_t> g_mask_analog[4];
std::atomic<bool> g_combo[4];
std::atomic<bool> g_pads_fresh{false};  // the menu just opened: what's held now isn't a new press for it
ImFont* g_font = nullptr;
constexpr float kFontPixels = 48.0f;  // the atlas size; drawn smaller with UiScale

// Changing a key (Keyboard and mouse): the button that was clicked waits for a key or mouse button. All of this is read and
// written with UiLock held: the menu's frame, the controller's B, and the window thread's key presses (KeyCaptureDown).
using Clock = std::chrono::steady_clock;
constexpr int kCaptureSeconds = 5;  // nothing pressed by then: the wait ends
struct Capture {
    bool on = false;
    uint32_t action = 0;  // keys::Action
    int slot = -1;        // the key it replaces, or -1 for one more
    Clock::time_point since;
} g_cap;
std::string g_key_note;  // the line under the list: what moved, or why a key was refused
bool g_key_note_bad = false;
Clock::time_point g_key_note_until;

#ifdef _WIN32
constexpr bool kMacHost = false;
#else
constexpr bool kMacHost = true;
#endif

void KeyNote(const std::string& text, bool bad) {
    g_key_note = text;
    g_key_note_bad = bad;
    g_key_note_until = Clock::now() + std::chrono::seconds(6);
}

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

void Open() {
#ifndef _WIN32
    if (!g_ui_ready) return;  // the picture from the CPU has no menu to draw, and the game would stand still for nothing
#endif
    std::lock_guard lock(UiLock());
    if (g_open.exchange(true)) return;
    g_cap.on = false;
    g_key_note.clear();
    MaskHeld();
    g_pads_fresh = true;
    LOGR("menu: open");
}

void Close() {
    std::lock_guard lock(UiLock());  // the keys are saved as they stand: not while a key is being changed
    if (!g_open.load()) return;
    g_cap.on = false;
    MaskHeld();
    if (g_dirty.exchange(false)) {
        if (kGame.save_settings) kGame.save_settings();
        else Save();
        LOGR("menu: settings saved");
    }
    g_open = false;
    LOGR("menu: closed");
}

void Toggle() {
    if (g_open) Close();
    else Open();
}

// the host's settings the menu shows: they all take effect at once
#ifndef _WIN32
// those the Vulkan renderer and the SDL host act on; the others are Direct3D 12's, or Windows's
constexpr const char* kLive[] = {
    "display.show_fps", "display.vsync", "display.high_frame_rate", "display.render_percent",
    "graphics.smaa", "graphics.anisotropic_filtering", "graphics.lod_bias", "graphics.console_textures", "graphics.generate_mips", "graphics.sharpening",
    "graphics.smooth_2d", "graphics.colour_look", "graphics.look_strength", "graphics.ambient_occlusion", "graphics.ao_strength", "graphics.far_shadows", "graphics.soft_shadows", "graphics.brightness", "graphics.widescreen", "graphics.hud_edges",
    "textures.replace", "textures.dump", "audio.speakers", "input.vibration", "input.stick_deadzone", "input.trigger_threshold", "window.pause_unfocused",
    "window.mute_unfocused", "window.background_input", "keyboard.mouse_aim", "keyboard.mouse_sensitivity",
    "keyboard.mouse_invert_y", "keyboard.enabled", "keyboard.player", "achievements.notify"};
#else
constexpr const char* kLive[] = {
    "display.show_fps", "display.vsync", "display.render_percent", "graphics.upscaler", "graphics.upscaler_quality", "graphics.anti_aliasing",
    "graphics.anisotropic_filtering", "graphics.lod_bias", "graphics.console_textures", "graphics.generate_mips", "graphics.sharpening", "graphics.smooth_2d",
    "graphics.colour_look", "graphics.look_strength", "graphics.ambient_occlusion", "graphics.ao_strength", "graphics.far_shadows", "graphics.soft_shadows", "graphics.brightness", "graphics.widescreen", "graphics.hud_edges", "graphics.movie_display",
    "graphics.movie_sharpening", "graphics.cutscene_audio_delay", "audio.speakers", "input.vibration", "input.stick_deadzone",
    "input.trigger_threshold", "window.pause_unfocused", "window.mute_unfocused", "window.background_input", "keyboard.mouse_aim", "keyboard.mouse_sensitivity", "keyboard.mouse_invert_y", "keyboard.mouse_menus", "keyboard.enabled",
    "keyboard.player", "achievements.notify", "discord.enabled"};
#endif

bool IsLive(const cfg::Desc& d) {
    std::string k = std::string(d.section) + "." + d.key;
    for (const char* l : kLive)
        if (k == l) return true;
    for (const char* l : kGame.live_settings)
        if (k == l) return true;
    return false;
}

// which page a setting goes on: 0 picture, 1 controls, 2 game
int PageOf(const cfg::Desc& d) {
    std::string s = d.section;
    if (s == "display" || s == "graphics" || s == "textures") return 0;
    if (s == "input" || s == "keyboard" || s == "controls" || s == "window") return 1;
    if (s == "achievements" || s == "discord") return 2;
    return 2;
}

const char* const kPages[4] = {"Picture", "Controls", "Game", "Achievements"};

bool NumberChoices(const cfg::Desc& d) {
    for (const char* c : d.choices) {
        char* end = nullptr;
        std::strtol(c, &end, 10);
        if (!*c || *end) return false;
    }
    return !d.choices.empty();
}

// one setting's control; true when it changed
bool Control(const cfg::Desc& d) {
    ImGui::PushID(d.key);
    ImGui::PushID(d.section);
    bool changed = false;
    float w = ImGui::GetContentRegionAvail().x;
    ImGui::AlignTextToFramePadding();
    ImGui::TextUnformatted(d.label);
    if (d.help && ImGui::IsItemHovered()) ImGui::SetTooltip("%s", d.help);
    ImGui::SameLine(w * 0.45f);
    ImGui::SetNextItemWidth(w * 0.55f);
    switch (d.type) {
        case cfg::Type::Bool:
            if (d.flag) changed = ImGui::Checkbox("##v", d.flag);
            break;
        case cfg::Type::Int:
            if (d.value) {
                int v = int(*d.value);
                if (ImGui::SliderInt("##v", &v, int(d.min), int(d.max))) {
                    *d.value = uint32_t(std::clamp<int64_t>(v, d.min, d.max));
                    changed = true;
                }
            }
            break;
        case cfg::Type::Float:
            if (d.real) {
                float v = *d.real;
                if (ImGui::SliderFloat("##v", &v, float(d.min) / 100.0f, float(d.max) / 100.0f, "%.2f")) {
                    *d.real = std::round(v * 100.0f) / 100.0f;
                    changed = true;
                }
            }
            break;
        case cfg::Type::Choice: {
            int cur = -1;
            bool numbers = NumberChoices(d);
            for (size_t i = 0; i < d.choices.size(); i++) {
                if (d.flag) {
                    if (int(*d.flag) == int(i)) cur = int(i);
                } else if (d.value) {
                    uint32_t want = numbers ? uint32_t(std::atoi(d.choices[i])) : uint32_t(i);
                    if (*d.value == want) cur = int(i);
                }
            }
            auto label = [&](int i) { return size_t(i) < d.labels.size() ? d.labels[size_t(i)] : d.choices[size_t(i)]; };
            // a value this build does not offer (a settings file from another system) shows as it is, with a note
            const int offered = int(cfg::Offered(d));
            const std::string unoffered = cur >= offered ? std::string(label(cur)) + " (not available here)" : std::string();
            if (ImGui::BeginCombo("##v", cur >= offered ? unoffered.c_str() : cur >= 0 ? label(cur) : "")) {
                for (int i = 0; i < offered; i++) {
                    if (ImGui::Selectable(label(i), i == cur) && i != cur) {
                        if (d.flag) *d.flag = i != 0;
                        else if (d.value) *d.value = numbers ? uint32_t(std::atoi(d.choices[size_t(i)])) : uint32_t(i);
                        changed = true;
                    }
                    if (i == cur) ImGui::SetItemDefaultFocus();
                }
                ImGui::EndCombo();
            }
            break;
        }
        case cfg::Type::String: break;
    }
    ImGui::PopID();
    ImGui::PopID();
    if (changed) {
        std::string k = std::string(d.section) + "." + d.key;
        if (k == "graphics.colour_look") gpu::g_colour_look = std::min(Get().colour_look, gpu::kColourLooks - 1);
        if (kGame.setting_changed) kGame.setting_changed(d);
        LOGR("menu: %s = %s", k.c_str(), cfg::ValueText(d).c_str());
    }
    return changed;
}

// the actions' names as the menu shows them: the game's own for the buttons it names
void ActionLabels(const char* out[keys::kCount]) {
    for (uint32_t i = 0; i < keys::kCount; i++) {
        out[i] = keys::kLabels[i];
        if (i >= keys::kA && i <= keys::kRightTrigger && size_t(i - keys::kA) < kGame.button_actions.size() &&
            kGame.button_actions[i - keys::kA])
            out[i] = kGame.button_actions[i - keys::kA];
    }
}

// `m` is the keys now: make them the keys the game reads, and the settings (saved when the menu closes)
void ApplyKeys(const keys::Map& m, const keys::Outcome& o) {
    if (!o.touched) return;
    keys::Apply(m, o.touched);
    g_dirty = true;
    for (uint32_t a = 0; a < keys::kCount; a++)
        if (o.touched & (1u << a)) LOGR("menu: keyboard.%s = %s", keys::kSettingKeys[a], keys::ListText(m.vk[a]).c_str());
}

void KeyList() {
    const Settings& s = Get();
    if (!s.keyboard) return;
    ImGui::SeparatorText("Keyboard and mouse");
    const char* labels[keys::kCount];
    ActionLabels(labels);
    const keys::Map map = keys::Current();
    const ImGuiStyle& st = ImGui::GetStyle();
    const auto now = Clock::now();
    char waiting[48];
    {
        double left = kCaptureSeconds - std::chrono::duration<double>(now - g_cap.since).count();
        std::snprintf(waiting, sizeof waiting, "Press a key... %d", std::max(1, int(std::ceil(left))));
    }
    const float times = ImGui::CalcTextSize("\xC3\x97").x + st.FramePadding.x * 2;
    if (ImGui::BeginTable("##keys", 2, ImGuiTableFlags_SizingStretchProp)) {
        ImGui::TableSetupColumn("##action", ImGuiTableColumnFlags_WidthStretch, 0.32f);
        ImGui::TableSetupColumn("##keys", ImGuiTableColumnFlags_WidthStretch, 0.68f);
        for (uint32_t a = 0; a < keys::kCount; a++) {
            ImGui::TableNextRow();
            ImGui::TableNextColumn();
            ImGui::AlignTextToFramePadding();
            ImGui::TextUnformatted(labels[a]);
            ImGui::TableNextColumn();
            ImGui::PushID(int(a));
            const float right = ImGui::GetCursorScreenPos().x + ImGui::GetContentRegionAvail().x;
            bool first = true;
            // the next button of this action beside the last when it fits, else on the line below
            auto place = [&](float width) {
                if (!first && ImGui::GetItemRectMax().x + st.ItemSpacing.x + width <= right) ImGui::SameLine();
                first = false;
            };
            auto waiting_style = [&](bool here) {
                if (here) ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.52f, 0.40f, 0.20f, 1.0f));
            };
            for (size_t i = 0; i < map.vk[a].size(); i++) {
                ImGui::PushID(int(i));
                const bool here = g_cap.on && g_cap.action == a && g_cap.slot == int(i);
                const std::string text = here ? waiting : keys::NameOf(map.vk[a][i]);
                place(ImGui::CalcTextSize(text.c_str()).x + st.FramePadding.x * 2 + 2 + times);
                waiting_style(here);
                if (ImGui::Button((text + "###key").c_str())) {
                    g_cap = Capture{true, a, int(i), now};
                    g_key_note.clear();
                }
                if (here) ImGui::PopStyleColor();
                ImGui::SameLine(0, 2);
                if (ImGui::SmallButton("\xC3\x97###remove")) {
                    keys::Map m = map;
                    ApplyKeys(m, keys::Remove(m, keys::Action(a), int(i)));
                    if (g_cap.on) g_cap.on = false;
                }
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Take this key away");
                ImGui::PopID();
            }
            {
                ImGui::PushID(1000);
                const bool here = g_cap.on && g_cap.action == a && g_cap.slot == -1;
                const std::string text = here ? waiting : "+";
                place(ImGui::CalcTextSize(text.c_str()).x + st.FramePadding.x * 2);
                waiting_style(here);
                if (ImGui::Button((text + "###add").c_str())) {
                    g_cap = Capture{true, a, -1, now};
                    g_key_note.clear();
                }
                if (here) ImGui::PopStyleColor();
                if (ImGui::IsItemHovered()) ImGui::SetTooltip("Add another key");
                ImGui::PopID();
            }
            ImGui::PopID();
        }
        ImGui::EndTable();
    }
    // the line under the list
    if (g_cap.on) {
        ImGui::TextDisabled("Press the key or mouse button to use. F10 or B cancels.");
    } else if (!g_key_note.empty() && now < g_key_note_until) {
        ImGui::PushStyleColor(ImGuiCol_Text, g_key_note_bad ? ImVec4(1.0f, 0.65f, 0.35f, 1.0f) : ImVec4(0.55f, 0.90f, 0.55f, 1.0f));
        ImGui::TextWrapped("%s", g_key_note.c_str());
        ImGui::PopStyleColor();
    } else {
        ImGui::TextDisabled("Click a key to change it, + adds another, %s takes one away.", "\xC3\x97");
    }
    if (ImGui::Button("Reset keys to defaults")) ImGui::OpenPopup("##resetkeys");
    if (ImGui::BeginPopupModal("##resetkeys", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::SetWindowFontScale(UiScale());
        ImGui::TextUnformatted("Put every key back to the defaults?");
        if (ImGui::Button("Yes")) {
            std::string defaults[keys::kCount];
            for (uint32_t a = 0; a < keys::kCount; a++) defaults[a] = DefaultKeys(a);
            keys::Map m = map;
            const keys::Outcome o = keys::Reset(m, defaults);
            ApplyKeys(m, o);
            g_cap.on = false;
            KeyNote(o.message, false);
            ImGui::CloseCurrentPopup();
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
}

// the controllers while the menu is open, into ImGui's gamepad keys (the game reads none of it)
void FeedPads() {
    static input::Pad last{};
    input::Pad p{};
    for (int port = 0; port < 4; port++) {
        input::Pad q = input::Raw(port);
        if (!q.connected) continue;
        p.buttons |= q.buttons;
        for (int i = 0; i < 8; i++) p.analog[i] = std::max(p.analog[i], q.analog[i]);
        if (std::abs(q.lx) > std::abs(p.lx)) p.lx = q.lx;
        if (std::abs(q.ly) > std::abs(p.ly)) p.ly = q.ly;
    }
    if (g_pads_fresh.exchange(false)) last = p;
    auto pressed = [&](uint16_t bit) { return (p.buttons & bit) && !(last.buttons & bit); };
    bool b_now = p.analog[1] > 30, b_was = last.analog[1] > 30;
    bool both = (p.buttons & 0xC0) == 0xC0, both_was = (last.buttons & 0xC0) == 0xC0;
    {
        std::lock_guard lock(UiLock());
        ImGuiIO& io = ImGui::GetIO();
        io.AddKeyEvent(ImGuiKey_GamepadDpadUp, p.buttons & 0x01);
        io.AddKeyEvent(ImGuiKey_GamepadDpadDown, p.buttons & 0x02);
        io.AddKeyEvent(ImGuiKey_GamepadDpadLeft, p.buttons & 0x04);
        io.AddKeyEvent(ImGuiKey_GamepadDpadRight, p.buttons & 0x08);
        io.AddKeyEvent(ImGuiKey_GamepadFaceDown, p.analog[0] > 30);
        io.AddKeyEvent(ImGuiKey_GamepadFaceRight, b_now);
        io.AddKeyEvent(ImGuiKey_GamepadFaceLeft, p.analog[2] > 30);
        io.AddKeyEvent(ImGuiKey_GamepadFaceUp, p.analog[3] > 30);
        auto stick = [&](ImGuiKey neg, ImGuiKey pos, int v) {
            float f = std::clamp(v / 32767.0f, -1.0f, 1.0f);
            f = std::fabs(f) < 0.3f ? 0.0f : f;
            io.AddKeyAnalogEvent(neg, f < 0, f < 0 ? -f : 0.0f);
            io.AddKeyAnalogEvent(pos, f > 0, f > 0 ? f : 0.0f);
        };
        stick(ImGuiKey_GamepadLStickLeft, ImGuiKey_GamepadLStickRight, p.lx);
        stick(ImGuiKey_GamepadLStickDown, ImGuiKey_GamepadLStickUp, p.ly);
        // B while a key is waited for: the wait ends. B with nothing open in the menu, Start, or both stick clicks again: back to the game
        const bool b_press = b_now && !b_was;
        if (b_press && g_cap.on) {
            g_cap.on = false;
            g_key_note.clear();
        } else if (pressed(0x10) || (both && !both_was) || (b_press && !ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId))) {
            Close();
        }
    }
    last = p;
}

}  // namespace

std::atomic<bool> g_ui_ready{false};
void* (*g_ui_picture)(const std::filesystem::path& png) = nullptr;

#ifndef _WIN32
// A launcher offers the menu's settings, those the menu can't change as they're read as the game starts, the game's own
// options (GameInfo::options, on the game's page), and the keys the menu lists. The rest of the file does nothing on this host, and renderer's other choice is the CPU's picture.
std::string LauncherFields(const cfg::Desc& d) {
    const std::string k = std::string(d.section) + "." + d.key;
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
    if (!g_cap.on || !g_open.load()) return false;  // not waiting: the press is the menu's and the game's as ever
    if (repeat) return true;                        // a key held down since before the wait, or since the press
    if (vk == 0x79) {                               // F10 cancels, and does not also close the menu
        g_cap.on = false;
        g_key_note.clear();
        return true;
    }
    const char* labels[keys::kCount];
    ActionLabels(labels);
    keys::Map map = keys::Current();
    const keys::Action action = keys::Action(g_cap.action);
    const keys::Outcome o = keys::Bind(map, action, g_cap.slot, vk, labels, kMacHost);
    g_cap.on = false;
    if (!o.ok) {
        KeyNote(o.message, true);
        LOGR("menu: key refused: %s", o.message.c_str());
        return true;
    }
    ApplyKeys(map, o);
    if (o.message.empty()) g_key_note.clear();
    else KeyNote(o.message, false);
    return true;
}
bool Paused() { return g_open.load() || (Get().pause_unfocused && !g_focus.load()); }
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
        Open();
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
void OverlayToggle() { Toggle(); }

bool OverlayEscape() {
    if (!g_open) return false;
    bool popup;
    {
        std::lock_guard lock(UiLock());
        popup = ImGui::GetCurrentContext() && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
    }
    if (!popup) Close();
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
                if (!repeat) Toggle();
                *result = 0;
                return true;
            }
            if (wp == VK_ESCAPE && g_open) {
                bool popup;
                {
                    std::lock_guard lock(UiLock());
                    popup = ImGui::GetCurrentContext() && ImGui::IsPopupOpen("", ImGuiPopupFlags_AnyPopupId);
                }
                if (!popup && !repeat) Close();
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
    io.BackendFlags |= ImGuiBackendFlags_HasGamepad;  // FeedPads; the Win32 backend's XInput reading is compiled out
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

void DrawOverlay(double) {
    ImGuiIO& io = ImGui::GetIO();
    // the game's own pointer is hidden; ImGui's shows with the menu
    if (g_open) io.ConfigFlags &= ~ImGuiConfigFlags_NoMouseCursorChange;
    else io.ConfigFlags |= ImGuiConfigFlags_NoMouseCursorChange;
    static bool shown = false;  // drawn last frame: a new opening takes the keyboard and controller focus
    ach::Frame();               // once per presented frame, whatever is up: RecompLauncher's messages (that it shows the notes) are read here
    ach::DrawNotes(UiScale());
    if (gpu::g_pack_off) {  // F8: a reminder in the corner (screenshots are taken before it is drawn)
        const ImGuiViewport* v = ImGui::GetMainViewport();
        float f = ImGui::GetFontSize() * UiScale();
        ImGui::GetForegroundDrawList()->AddText(nullptr, f, ImVec2(v->Pos.x + f, v->Pos.y + f * 0.8f), IM_COL32(255, 220, 90, 230),
                                                "Texture packs off (F8)");
    }
    DrawSubtitles(UiScale());
    if (!g_open) {
        shown = false;
        return;
    }
    if (g_cap.on && Clock::now() - g_cap.since >= std::chrono::seconds(kCaptureSeconds)) g_cap.on = false;  // nothing pressed
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    float scale = UiScale();
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x / 2, vp->Pos.y + vp->Size.y / 2), ImGuiCond_Always, ImVec2(0.5f, 0.5f));
    ImGui::SetNextWindowSize(ImVec2(std::min(vp->Size.x * 0.9f, kFontPixels * scale * 34), vp->Size.y * 0.8f), ImGuiCond_Always);
    if (!shown) ImGui::SetNextWindowFocus();
    ImGui::Begin("Settings  -  F10, Esc or B to go back to the game", nullptr,
                 ImGuiWindowFlags_NoCollapse | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings);
    shown = true;
    ImGui::SetWindowFontScale(scale);
    std::vector<cfg::Desc> list = SettingsList();
    bool has[4] = {false, Get().keyboard, false, !kGame.achievements.empty()};
    for (const cfg::Desc& d : list)
        if (IsLive(d)) has[PageOf(d)] = true;
    // the controller's shoulder buttons, or Page Up and Down, step through the pages there are
    static int page = 0, want = -1;
    static bool lb = false, rb = false;
    {
        input::Pad p = input::Raw(0);
        bool l = p.analog[5] > 30, r = p.analog[4] > 30;
        int step = ((l && !lb) || ImGui::IsKeyPressed(ImGuiKey_PageUp, false)) ? 3
                 : ((r && !rb) || ImGui::IsKeyPressed(ImGuiKey_PageDown, false)) ? 1 : 0;
        if (step) {
            g_cap.on = false;  // a key is not bound on a page that is no longer showing
            want = page;
            do want = (want + step) % 4;
            while (!has[want] && want != page);
        }
        lb = l;
        rb = r;
    }
    if (ImGui::BeginTabBar("##pages")) {
        for (int i = 0; i < 4; i++) {
            if (!has[i]) continue;
            ImGuiTabItemFlags f = want == i ? ImGuiTabItemFlags_SetSelected : 0;
            if (ImGui::BeginTabItem(kPages[i], nullptr, f)) {
                page = i;
                ImGui::BeginChild("##list", ImVec2(0, -ImGui::GetFrameHeightWithSpacing() * 1.4f), ImGuiChildFlags_NavFlattened);
                for (const cfg::Desc& d : list)
                    if (IsLive(d) && PageOf(d) == i && Control(d)) g_dirty = true;
                if (i == 1) KeyList();
                if (i == 3) ach::DrawList();
                ImGui::EndChild();
                ImGui::EndTabItem();
            }
        }
        want = -1;
        ImGui::EndTabBar();
    }
    ImGui::Separator();
    if (ImGui::Button("Back to the game")) Close();
    ImGui::SameLine();
    ImGui::TextDisabled("LB / RB or Page Up / Down: pages");
    ImGui::SameLine(ImGui::GetContentRegionMax().x - ImGui::CalcTextSize("Quit the game").x - ImGui::GetStyle().FramePadding.x * 2);
    if (ImGui::Button("Quit the game")) ImGui::OpenPopup("##quit");
    if (ImGui::BeginPopupModal("##quit", nullptr, ImGuiWindowFlags_AlwaysAutoResize | ImGuiWindowFlags_NoTitleBar)) {
        ImGui::SetWindowFontScale(scale);
        ImGui::TextUnformatted("Quit the game? Progress since the last save is lost.");
        if (ImGui::Button("Quit")) {
            if (g_dirty.exchange(false)) {
                if (kGame.save_settings) kGame.save_settings();
                else Save();
            }
#ifdef _WIN32
            PostMessageW(static_cast<HWND>(Window()), WM_CLOSE, 0, 0);
#else
            SDL_Event quit{};
            quit.type = SDL_EVENT_QUIT;
            SDL_PushEvent(&quit);
#endif
        }
        ImGui::SameLine();
        if (ImGui::Button("Cancel")) ImGui::CloseCurrentPopup();
        ImGui::EndPopup();
    }
    ImGui::End();
}

}  // namespace app
