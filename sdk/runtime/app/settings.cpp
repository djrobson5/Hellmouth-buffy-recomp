// the settings file: in the data folder (beside the exe unless --data says otherwise), or where --config says (core/settings_file.h for its form)
#ifdef _WIN32
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <atomic>
#include <fstream>
#include <sstream>

#include <toml++/toml.hpp>

#include "app/app.h"
#include "core/guide.h"
#include "core/log.h"

namespace app {

namespace {

std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

}  // namespace

std::string DefaultKeys(uint32_t action) {
    std::string text = action < keys::kCount ? keys::kDefaults[action] : "";
    for (const auto& [a, value] : kGame.key_defaults)
        if (a == action) text = value;  // the game's own, the last of them
    return text;
}

Settings& Get() {
    static Settings s = [] {
        Settings d;
        for (uint32_t i = 0; i < keys::kCount; i++) d.keys[i] = DefaultKeys(i);
#ifdef __ANDROID__
        // a handheld's screen is the window: the whole of it, at its own size (the desktop mode; a window of another size can't be asked for)
        d.display_mode = DisplayMode::Borderless;
#elif !defined(_WIN32)
        // a window that fits a laptop's screen, rather than taking the whole screen on first start
        d.display_mode = DisplayMode::Windowed;
        d.width = 960;
        d.height = 720;
#endif
        // Vulkan: the renderer the game's features were built on. On the Mac 0 is the reference renderer on the CPU, as there's no
        // Direct3D 12 there; on Windows it is Direct3D 12, which stays selectable, and is used when Vulkan cannot start
        d.renderer = 1;
        ApplyGameSettings(d);  // what the game doesn't support is off, and what it hasn't checked
        return d;
    }();
    return s;
}

std::filesystem::path SettingsFile() {
    return Args().config.empty() ? DataDir() / kGame.settings : Args().config;
}

void Load() {
    // the game's guide, if it has one: the settings list has the Guide's text size only then, so this is before the list is read
    guide::Locate(DataDir(), ExeDir());
    std::filesystem::path file = SettingsFile();
    std::error_code ec;
    bool fresh = !std::filesystem::exists(file, ec);
    std::string error;
    bool old_layout = false;
    if (!cfg::Read(file.string(), SettingsList(), error, &old_layout))
        Fail(kExitBadSettings, L"The settings file " + file.wstring() + L" could not be read: " + Wide(error) +
                                   L"\n\nFix it, or delete it to start again with the defaults.");
    if (kGame.load) {
        try {
            toml::table t = fresh ? toml::table{} : toml::parse_file(file.string());
            kGame.load(&t);
        } catch (...) {
        }
    }
    // a launcher's new settings file starts with every setting at its default; an older flat file is written again
    // in sections at once, its values kept, so a launcher finds the layout it edits
    if ((fresh && !Args().config.empty()) || old_layout) {
        if (old_layout) LOGR("settings: %s rewritten in sections, values kept", file.string().c_str());
        Save();
    }
}

namespace {
std::string g_note;
}

void SetSettingsNote(const std::string& comment_lines) { g_note = comment_lines; }

void Save() {
    if (!cfg::Write(SettingsFile().string(), SettingsList(), g_note))
        LOGW("settings: could not write %s", SettingsFile().string().c_str());
}

void LogSettings() {
    std::istringstream lines(cfg::Text(SettingsList()));
    LOGR("Settings: %s", SettingsFile().string().c_str());
    for (std::string line; std::getline(lines, line);)
        if (!line.empty()) LOGR("  %s", line.c_str());
}

#ifdef _WIN32
namespace {

// "\\.\DISPLAY2" as the setting names it: DISPLAY2
std::string ScreenName(const wchar_t* device) {
    std::wstring d = device;
    if (d.rfind(L"\\\\.\\", 0) == 0) d = d.substr(4);
    return std::string(d.begin(), d.end());
}

struct Screen {
    HMONITOR mon;
    std::string name;
    bool primary;
};

std::vector<Screen> Screens() {
    std::vector<Screen> out;
    EnumDisplayMonitors(nullptr, nullptr, [](HMONITOR m, HDC, LPRECT, LPARAM p) -> BOOL {
        MONITORINFOEXW mi{};
        mi.cbSize = sizeof(mi);
        if (GetMonitorInfoW(m, &mi))
            reinterpret_cast<std::vector<Screen>*>(p)->push_back({m, ScreenName(mi.szDevice), (mi.dwFlags & MONITORINFOF_PRIMARY) != 0});
        return TRUE;
    }, reinterpret_cast<LPARAM>(&out));
    std::sort(out.begin(), out.end(), [](const Screen& a, const Screen& b) { return a.name < b.name; });
    return out;
}

}  // namespace

const std::vector<std::string>& ScreenNames() {
    static const std::vector<std::string> names = [] {
        std::vector<std::string> n{"main"};
        for (const Screen& s : Screens()) n.push_back(s.name);
        return n;
    }();
    return names;
}

// read each time: a screen plugged in or out while the game runs is seen at the next display change
void* ScreenMonitor() {
    const std::string& want = Get().screen;
    HMONITOR main = MonitorFromPoint(POINT{0, 0}, MONITOR_DEFAULTTOPRIMARY);
    if (want.empty() || want == "main") return main;
    for (const Screen& s : Screens())
        if (_stricmp(s.name.c_str(), want.c_str()) == 0) return s.mon;
    static bool logged = false;
    if (!logged) {
        logged = true;
        LOGR("display: screen %s is not connected, using the main one", want.c_str());
    }
    return main;
}

Mode Desktop() {
    HMONITOR mon = static_cast<HMONITOR>(ScreenMonitor());
    MONITORINFOEXW mi{};
    mi.cbSize = sizeof(mi);
    DEVMODEW dm{};
    dm.dmSize = sizeof(dm);
    if (GetMonitorInfoW(mon, &mi) && EnumDisplaySettingsW(mi.szDevice, ENUM_REGISTRY_SETTINGS, &dm))
        return {dm.dmPelsWidth, dm.dmPelsHeight};
    return {uint32_t(GetSystemMetrics(SM_CXSCREEN)), uint32_t(GetSystemMetrics(SM_CYSCREEN))};
}
#endif  // _WIN32: elsewhere the host has ScreenNames, ScreenMonitor and Desktop

Mode Output() {
    const Settings& s = Get();
#ifndef _WIN32
    // full screen is the screen's shape, whatever the settings say (they don't switch modes here)
    if (uint64_t f = g_full_screen_size.load()) return {uint32_t(f >> 32), uint32_t(f)};
    // a window's size isn't a screen's: the default 4:3 window is made wide, rather than turning widescreen off
    if (s.widescreen && s.width && s.height) return {std::max(s.width, s.height * 16 / 9), s.height};
#endif
    if (s.width && s.height) return {s.width, s.height};
    return Desktop();
}

// what Output depends on, to tell when the frame's shape has to be found again
static uint64_t OutputKey(const Settings& s) {
    uint64_t k = uint64_t(s.width) << 32 | s.height;
#ifndef _WIN32
    k ^= g_full_screen_size.load() * 0x9E3779B97F4A7C15ull;
#endif
    return k;
}

bool Widescreen() {
    // asked per frame and per HUD quad: the desktop mode lookup only runs when the resolution setting changes
    static std::atomic<uint64_t> key{~0ull};
    static std::atomic<bool> wide{true};
    const Settings& s = Get();
    if (!s.widescreen) return false;  // the console's 4:3, side bars on a wide display
    const uint64_t k = OutputKey(s);
    if (key.exchange(k) != k) {
        Mode m = Output();
        wide = m.width * 2 >= m.height * 3;  // 3:2 or wider
    }
    return wide;
}

float g_max_frame_aspect = 16.0f / 9.0f;
std::atomic<bool> g_frame_43{false};
std::atomic<bool> g_high_frame_rate{false};

float FrameAspect() { return g_frame_43 ? 4.0f / 3.0f : WideAspect(); }

float WideAspect() {
    if (!Widescreen()) return 4.0f / 3.0f;
    static std::atomic<uint64_t> key{~0ull};
    static std::atomic<float> aspect{16.0f / 9.0f};
    const Settings& s = Get();
    const uint64_t k = OutputKey(s);
    if (key.exchange(k) != k) {
        Mode m = Output();
        aspect = m.height ? float(m.width) / float(m.height) : 16.0f / 9.0f;
    }
    return std::clamp(aspect.load(), 16.0f / 9.0f, std::max(g_max_frame_aspect, 16.0f / 9.0f));
}

float RenderScale(uint32_t guest_height) {
#ifdef _WIN32
    uint32_t out = Output().height, out_w = Output().width;
#else
    // a Mac's window sizes are in points, two pixels each on a Retina screen, and the window can be resized
    uint32_t out = g_pixel_height.load() ? g_pixel_height.load() : Output().height;
    uint32_t out_w = g_pixel_height.load() ? g_pixel_width.load() : Output().width;
#endif
    // a percentage is of the window's height; Native (0) is the height the picture fills once fitted, so a frame
    // narrower than the window (16:9 on a 16:10 or 3:2 screen) is drawn at exactly the pixels it is shown at
    float h = Get().render_percent ? out * (Get().render_percent / 100.0f)
                                   : std::min(float(out), out_w ? float(out_w) / FrameAspect() : float(out));
    return guest_height ? std::max(h / guest_height, 0.1f) : 1.0f;
}

}  // namespace app
