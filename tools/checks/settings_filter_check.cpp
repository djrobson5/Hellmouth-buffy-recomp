// The game-aware settings list (runtime/app/settings_list.cpp), run on this machine with no window, game or Settings of the player's: which
// host settings each game's declaration (GameInfo::features, checked, in_menus, achievements, discord, remap_controls) leaves in SettingsList, that
// a setting the game doesn't list is off whatever a settings file says, that a setting that needs a check starts off but takes the file's value,
// that a game's presets and live_settings never name a setting the filter removes, and what the in-game menu lists on each platform.
// One game per build (VARIANT_BARE, VARIANT_FULL, VARIANT_RECOMP, VARIANT_BAD, VARIANT_FIXTURE, the last with tools/checks/fixture/game_info.cpp, the made
// up game the menu checks use, shaped like a real game's declaration); tools/checks/check_settings_filter.sh builds and runs each. Prints PASS or FAIL for each check; with --menu it prints the menu's lists instead.
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <set>
#include <sstream>
#include <string>
#include <vector>

#include "app/app.h"
#include "core/guide.h"

namespace app {
// as the harness's Get(): the SDK's values, then what the game's declaration turns off
Settings& Get() {
    static Settings s = [] {
        Settings d;
        ApplyGameSettings(d);
        return d;
    }();
    return s;
}
const std::vector<std::string>& ScreenNames() {
    static const std::vector<std::string> n{"main"};
    return n;
}
}  // namespace app

#if defined(VARIANT_BARE) || defined(VARIANT_FULL) || defined(VARIANT_RECOMP) || defined(VARIANT_BAD)
namespace {
[[maybe_unused]] bool InMenus() { return false; }
#if defined(VARIANT_FULL)
// two sliders of the game's own that ask to be listed right after the host's Volume, in the menu and the file only, in steps of 10
uint32_t g_level[2] = {100, 100};
bool g_extra = true;
cfg::Desc Slider(const char* key, uint32_t& level) {
    cfg::Desc d{"audio", key, cfg::Type::Int, "A game's slider", "Listed after Volume.", nullptr, &level, nullptr, 0, 100};
    d.step = 10;
    d.after = "audio.volume";
    d.menu_only = true;
    return d;
}
#endif
}  // namespace
// a game made for the check: only the strings the structure needs
const app::GameInfo app::kGame = {
    .title = L"Check",
    .short_title = L"Check",
    .name = L"Check",
    .log = "check",
    .settings = "settings.toml",
    .version = "check 0",
#if defined(VARIANT_FULL)
    .options = {{"gameplay", "extra", cfg::Type::Bool, "Extra", "A game's own.", &g_extra}, Slider("first", g_level[0]), Slider("second", g_level[1])},
#endif
#if defined(VARIANT_BAD)
    .presets = {{"wide", {{"graphics.widescreen", "true"}, {"display.vsync", "true"}, {"graphics.nothing", "1"}}}},
#endif
#if defined(VARIANT_FULL)
    .features = {"widescreen", "screen_hud", "scene_marks", "shadow_fade", "far_shadows", "mouse_aim", "system_link", "high_frame_rate"},
    .checked = {"graphics.generate_mips", "graphics.smooth_2d"},
#endif
#if !defined(VARIANT_FULL)
    .remap_controls = false,  // [controls] is built only for a game that has it
#endif
#if defined(VARIANT_BAD)
    .live_settings = {"graphics.hud_edges", "keyboard.mouse_menus", "graphics.generate_mips", "network.join_ip"},
#endif
#if defined(VARIANT_FULL)
    .in_menus = InMenus,
    .achievements = {{"a", "A", "an achievement"}},
#endif
#if defined(VARIANT_RECOMP)
    .recomp_achievements_id = "check-game",
#endif
#if defined(VARIANT_FULL)
    .discord_app_id = "1",
#endif
};
#endif

namespace {

int g_fail = 0, g_pass = 0;
void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    (ok ? g_pass : g_fail)++;
}
void Check(bool ok, const std::string& what) { Check(ok, what.c_str()); }

std::string Key(const cfg::Desc& d) { return std::string(d.section) + "." + d.key; }

std::vector<std::string> Keys(const std::vector<cfg::Desc>& l) {
    std::vector<std::string> k;
    for (const cfg::Desc& d : l) k.push_back(Key(d));
    return k;
}
bool Has(const std::vector<std::string>& l, const std::string& k) {
    for (const std::string& s : l)
        if (s == k) return true;
    return false;
}
[[maybe_unused]] std::string Join(const std::vector<std::string>& l) {
    std::string s;
    for (const std::string& k : l) s += (s.empty() ? "" : ", ") + k;
    return s;
}

// every host setting before the game's say, as the SDK defines them, but the one the game's guide brings (checked on its own, below: whether a game has
// a guide is found at run time, not declared)
std::vector<cfg::Desc> Everything() {
    static app::Settings raw;
    std::vector<cfg::Desc> all = app::HostSettings(raw), out;
    for (cfg::Desc& d : all)
        if (!d.feature || std::strcmp(d.feature, "guide") != 0) out.push_back(std::move(d));
    return out;
}

// what the filter takes out of the host's settings for this game
[[maybe_unused]] std::vector<std::string> Removed() {
    const std::vector<std::string> shown = Keys(app::SettingsList());
    std::vector<std::string> out;
    for (const cfg::Desc& d : Everything())
        if (!Has(shown, Key(d))) out.push_back(Key(d));
    return out;
}

// the settings each feature brings (the check's own record of the design, so a setting moved to another feature fails here)
struct FeatureSettings {
    const char* feature;
    std::vector<std::string> settings;
};
const std::vector<FeatureSettings>& Features() {
    static const std::vector<FeatureSettings> f = {
        {"widescreen", {"graphics.widescreen"}},
        {"screen_hud", {"graphics.hud_edges"}},
        {"scene_marks", {"graphics.ambient_occlusion", "graphics.ao_strength"}},
        {"shadow_fade", {"graphics.soft_shadows"}},
        {"far_shadows", {"graphics.far_shadows"}},
        {"mouse_aim", {"keyboard.mouse_aim", "keyboard.mouse_sensitivity", "keyboard.mouse_invert_y"}},
        {"system_link", {"network.join_ip"}},
        {"high_frame_rate", {"display.high_frame_rate"}},
    };
    return f;
}
const std::vector<std::string> kChecked = {"graphics.generate_mips", "graphics.smooth_2d"};

// Problems with GameInfo::presets and live_settings: a setting the filter removes, or one that does not exist
[[maybe_unused]] std::vector<std::string> Problems() {
    const std::vector<std::string> every = Keys(Everything()), shown = Keys(app::SettingsList());
    std::vector<std::string> p;
    auto look = [&](const std::string& where, const std::string& k) {
        if (Has(every, k) && !Has(shown, k)) p.push_back(where + " names " + k + ", which this game's list leaves out");
        else if (!Has(every, k) && !Has(shown, k)) p.push_back(where + " names " + k + ", which is no setting");
    };
    for (const char* k : app::kGame.live_settings) look("live_settings", k);
    for (const cfg::Preset& pr : app::kGame.presets)
        for (const auto& v : pr.values) look(std::string("preset ") + pr.name, v.first);
    return p;
}

// the in-game menu's lists for a platform, by page: the settings of SettingsList that it shows
std::vector<std::string> Menu(bool windows) {
    static const char* const kPageName[3] = {"Picture", "Controls", "Game"};
    std::vector<std::string> lines;
    const std::vector<cfg::Desc> list = app::SettingsList();
    for (int page = 0; page < 3; page++) {
        std::string line = std::string(windows ? "windows " : "mac ") + kPageName[page] + ":";
        for (const cfg::Desc& d : list)
            if (app::IsLiveOn(windows, d) && app::PageOf(d) == page) line += " " + Key(d);
        lines.push_back(line);
    }
    return lines;
}

[[maybe_unused]] std::string WriteFile(const std::filesystem::path& p, const std::string& text) {
    std::ofstream(p) << text;
    return p.string();
}

[[maybe_unused]] bool ValueIs(const std::vector<cfg::Desc>& l, const char* key, const char* value) {
    for (const cfg::Desc& d : l)
        if (Key(d) == key) return cfg::ValueText(d) == value;
    return false;
}

// the names a game declares are names the SDK knows
void CheckNames() {
    bool ok = true;
    for (const char* f : app::kGame.features) {
        bool known = false;
        for (const char* k : app::KnownFeatures()) known = known || std::strcmp(f, k) == 0;
        if (!known) {
            Check(false, std::string("GameInfo::features names an unknown feature: ") + f);
            ok = false;
        }
    }
    for (const char* c : app::kGame.checked) {
        bool known = false;
        for (const cfg::Desc& d : Everything()) known = known || (d.needs_check && Key(d) == c);
        if (!known) {
            Check(false, std::string("GameInfo::checked names a setting that needs no check: ") + c);
            ok = false;
        }
    }
    Check(ok, "every name in GameInfo::features and checked is one the SDK knows");
}

}  // namespace

int main(int argc, char** argv) {
    if (argc > 1 && std::strcmp(argv[1], "--menu") == 0) {
        for (bool windows : {false, true})
            for (const std::string& l : Menu(windows)) std::printf("%s\n", l.c_str());
        return 0;
    }
    namespace fs = std::filesystem;
    const fs::path dir = argc > 1 ? fs::path(argv[1]) : fs::temp_directory_path() / "settings_filter_check";
    fs::create_directories(dir);

    // the SDK's own: every feature has settings, every setting named by the check's table exists, and the table covers every gated one
    {
        std::set<std::string> table;
        bool all = true;
        for (const FeatureSettings& f : Features()) {
            bool known = false;
            for (const char* k : app::KnownFeatures()) known = known || f.feature == std::string(k);
            all = all && known;
            for (const std::string& s : f.settings) table.insert(s);
        }
        bool covered = true, derived_only = true;
        for (const cfg::Desc& d : Everything()) {
            if (d.feature && std::strcmp(d.feature, "in_menus") != 0 && !table.count(Key(d))) covered = false;
            if (table.count(Key(d)) && !d.feature) derived_only = false;
        }
        Check(all && app::KnownFeatures().size() == Features().size(), "the SDK's feature names are the eight of the design (high_frame_rate added by Q382)");
        Check(covered && derived_only, "every setting with a feature is in the check's table, under that feature");
        bool needs = true;
        for (const cfg::Desc& d : Everything())
            if (d.needs_check) needs = needs && (Key(d) == kChecked[0] || Key(d) == kChecked[1]);
        Check(needs, "the settings that need a check are generate_mips and smooth_2d");
    }
    CheckNames();

    // Guide text size: there only for a game that has a guide (core/guide.h), whatever the game declares; on the Game page of both menus; in the settings
    // file but never in a launcher (menu_only)
    {
        auto find = [](const std::vector<cfg::Desc>& l) -> const cfg::Desc* {
            for (const cfg::Desc& d : l)
                if (Key(d) == "menu.guide_text_size") return &d;
            return nullptr;
        };
        guide::SetCurrent(nullptr);
        Check(!find(app::SettingsList()) && cfg::Text(app::SettingsList()).find("guide_text_size") == std::string::npos,
              "no guide: Guide text size is not in the list, and not in the settings file");
        guide::SetCurrent(std::make_shared<guide::Doc>(guide::Parse("Some text.")));
        const std::vector<cfg::Desc> list = app::SettingsList();
        const cfg::Desc* d = find(list);
        Check(d && d->type == cfg::Type::Choice && d->choices.size() == 3 && d->labels.size() == 3 && cfg::ValueText(*d) == "\"medium\"" && app::Get().guide_text_size == 1,
              "a guide: Guide text size is there, a choice of small, medium and large, medium to start");
        Check(d && d->menu_only && d->feature && std::strcmp(d->feature, "guide") == 0 && app::IsLiveOn(false, *d) && app::IsLiveOn(true, *d) && app::PageOf(*d) == 2,
              "Guide text size is kept out of launchers (menu_only), is on the Game page of both menus, and belongs to the derived feature guide");
        bool known = false;
        for (const char* k : app::KnownFeatures()) known = known || std::strcmp(k, "guide") == 0;
        Check(!known && app::Supports("guide"), "guide is a derived feature (like in_menus), not one a game lists");
        Check(cfg::Text(list).find("[menu]") != std::string::npos && cfg::Text(list).find("guide_text_size = \"medium\"") != std::string::npos, "with a guide the settings file has [menu] guide_text_size");
        const std::string file = WriteFile(dir / "guide-settings.toml", "[menu]\nguide_text_size = \"large\"\n");
        std::string error;
        const bool read = cfg::Read(file, list, error);
        Check(read && app::Get().guide_text_size == 2, "a settings file with guide_text_size = \"large\" is read");
        app::Get().guide_text_size = 1;
        guide::SetCurrent(nullptr);
        Check(!find(app::SettingsList()) && !app::Supports("guide"), "the guide gone: the setting is gone again");
    }

    const std::vector<std::string> shown = Keys(app::SettingsList());
    [[maybe_unused]] const app::Settings& s = app::Get();
    [[maybe_unused]] const std::vector<cfg::Desc> list = app::SettingsList();

#if defined(VARIANT_BARE)
    // a game with no features and nothing checked
    for (const FeatureSettings& f : Features())
        for (const std::string& k : f.settings) Check(!Has(shown, k), "bare game: no " + k + " (feature " + f.feature + ")");
    Check(Has(shown, "graphics.generate_mips") && Has(shown, "graphics.smooth_2d"), "bare game: the settings that need a check are shown");
    Check(ValueIs(list, "graphics.generate_mips", "false") && ValueIs(list, "graphics.smooth_2d", "false"), "bare game: and they start off");
    Check(!s.widescreen && !s.hud_edges && !s.ambient_occlusion && !s.soft_shadows && !s.far_shadows && !s.mouse_aim && !s.mouse_menus,
          "bare game: every hidden bool is off");
    Check(!Has(shown, "keyboard.mouse_menus"), "bare game: no mouse in the menus without in_menus");
    Check(!Has(shown, "achievements.notify"), "bare game: no achievement notes without achievements");
    Check(!Has(shown, "discord.enabled") && !Has(shown, "discord.app_id"), "bare game: no Discord settings without an application id");
    Check(!Has(shown, "controls.a"), "bare game: no [controls] without remap_controls");
    for (const char* k : {"display.mode", "display.vsync", "graphics.anti_aliasing", "graphics.brightness", "graphics.colour_look", "textures.replace",
                          "input.vibration", "audio.volume", "audio.speakers", "audio.menu_sounds", "window.pause_unfocused", "keyboard.enabled", "keyboard.player"})
        Check(Has(shown, k), std::string("bare game: the general setting ") + k + " is shown");
    // a settings file from a player (or an older build) holds values for settings this game doesn't have; checked ones take the file's value
    const std::string stale =
        "[graphics]\nwidescreen = true\nhud_edges = true\nambient_occlusion = true\nfar_shadows = true\nsoft_shadows = true\n"
        "generate_mips = true\n[keyboard]\nmouse_aim = true\nmouse_menus = true\n[network]\njoin_ip = \"10.0.0.1\"\n[achievements]\nnotify = true\n";
    const std::string file = WriteFile(dir / "settings.toml", stale);
    std::string error;
    Check(cfg::Read(file, app::SettingsList(), error), "bare game: a settings file with values for hidden settings is read");
    Check(!s.widescreen && !s.hud_edges && !s.ambient_occlusion && !s.far_shadows && !s.soft_shadows && !s.mouse_aim && !s.mouse_menus &&
              s.join_ip.empty(),
          "bare game: a stale true for a hidden setting ends up off");
    Check(ValueIs(app::SettingsList(), "graphics.generate_mips", "true") && s.generate_mips && !s.smooth_2d,
          "bare game: the file's true for a checked-type setting wins, and the other stays off");
    // written back, the hidden settings are not in what the list writes, and a read of the result changes nothing
    Check(cfg::Text(app::SettingsList()).find("hud_edges") == std::string::npos, "bare game: the settings text has no hud_edges");
    Check(cfg::Write(file, app::SettingsList()), "bare game: the settings file is written");
    Check(cfg::Read(file, app::SettingsList(), error) && !s.hud_edges && s.generate_mips, "bare game: written and read again, hidden stays off");
    Check(cfg::Describe(app::SettingsList()).find("hud_edges") == std::string::npos, "bare game: --describe-settings has no hud_edges");

#elif defined(VARIANT_FULL)
    // a game that lists every feature, checked both, and has what the derived settings need
    for (const FeatureSettings& f : Features())
        for (const std::string& k : f.settings) Check(Has(shown, k), "full game: " + k + " is shown (feature " + f.feature + ")");
    Check(ValueIs(list, "graphics.generate_mips", "true") && ValueIs(list, "graphics.smooth_2d", "true"), "full game: checked settings keep their default (on)");
    Check(s.widescreen && s.hud_edges && !s.ambient_occlusion && !s.soft_shadows && !s.far_shadows && s.mouse_aim && s.mouse_menus,
          "full game: listed features keep the SDK's defaults");
    Check(Has(shown, "keyboard.mouse_menus"), "full game: mouse in the menus is shown with in_menus");
    Check(Has(shown, "achievements.notify"), "full game: achievement notes are shown with achievements");
    Check(Has(shown, "discord.enabled") && Has(shown, "discord.app_id"), "full game: the Discord settings are shown with an application id");
    Check(Has(shown, "controls.a") && Has(shown, "controls.right_trigger"), "full game: [controls] is shown");
    Check(Has(shown, "gameplay.extra"), "full game: the game's own settings are shown");
    {
        // Desc::after: an option listed right after the host's Volume, two of them in the order the game gave, not with the game's other options
        size_t volume = 0, first = 0, second = 0, extra = 0, textures = 0, speakers = 0;
        for (size_t i = 0; i < shown.size(); i++) {
            if (shown[i] == "audio.volume") volume = i;
            if (shown[i] == "audio.first") first = i;
            if (shown[i] == "audio.second") second = i;
            if (shown[i] == "audio.speakers") speakers = i;
            if (shown[i] == "gameplay.extra") extra = i;
            if (shown[i] == "textures.replace") textures = i;
        }
        Check(volume && first == volume + 1 && second == volume + 2 && speakers == volume + 3, "full game: options that ask are listed right after Volume, in their order, before Speakers");
        Check(extra && extra < textures && extra < volume, "full game: an option that does not ask is listed with the game's, before the textures");
        bool carried = false, menu_only = false;
        for (const cfg::Desc& d : list)
            if (Key(d) == "audio.first") carried = d.step == 10 && d.min == 0 && d.max == 100, menu_only = d.menu_only;
        Check(carried && menu_only, "full game: the step and menu_only of an option are kept in the list");
        const std::string text = cfg::Text(list);
        Check(text.find("first = 100") != std::string::npos && text.find("second = 100") != std::string::npos, "full game: a menu_only option is in the settings file, with its value");
    }
    Check(Removed().empty(), "full game: nothing is left out");
    Check(Problems().empty(), "full game: no problems");

#elif defined(VARIANT_RECOMP)
    // achievements through Recomp Achievements alone
    Check(Has(shown, "achievements.notify"), "recomp id only: achievement notes are shown");
    Check(!Has(shown, "discord.enabled") && !Has(shown, "keyboard.mouse_menus"), "recomp id only: no Discord, no mouse in the menus");

#elif defined(VARIANT_BAD)
    // presets and live_settings that name what the filter removes
    const std::vector<std::string> p = Problems();
    Check(p.size() == 5, "bad game: five problems found: " + std::to_string(p.size()));
    auto found = [&](const char* needle) {
        for (const std::string& x : p)
            if (x.find(needle) != std::string::npos) return true;
        return false;
    };
    Check(found("preset wide names graphics.widescreen, which this game's list leaves out"), "bad game: a preset naming a hidden setting is caught");
    Check(found("preset wide names graphics.nothing, which is no setting"), "bad game: a preset naming no setting is caught");
    Check(found("live_settings names graphics.hud_edges, which"), "bad game: live_settings naming a hidden setting is caught");
    Check(found("live_settings names keyboard.mouse_menus, which"), "bad game: live_settings naming a derived hidden setting is caught");
    Check(found("live_settings names network.join_ip, which"), "bad game: live_settings naming a hidden string setting is caught");
    Check(!found("generate_mips") && !found("display.vsync"), "bad game: a setting the list has is not a problem");

#else
    // the fixture game, tools/checks/fixture/game_info.cpp: a game that lists seven features, has both checked, no in_menus, no Discord, [controls]
    // and achievements, and one setting of its own
    const std::vector<std::string> removed = Removed();
    Check(removed.size() == 2 && Has(removed, "network.join_ip") && Has(removed, "keyboard.mouse_menus"),
          "the fixture game: the list is every host setting but network.join_ip and keyboard.mouse_menus (left out: " + Join(removed) + ")");
    Check(Has(shown, "gameplay.fixture_option") && Has(shown, "achievements.notify"), "the fixture game: its own setting and the achievement notes are shown");
    Check(!Has(shown, "discord.enabled") && Has(shown, "controls.a"), "the fixture game: no Discord (no application id), [controls] shown");
    Check(Has(shown, "audio.menu_sounds") && s.menu_sounds && ValueIs(list, "audio.menu_sounds", "true"), "the fixture game: Menu sounds is there, and on by default");
    // every setting it shows starts as it did before the filter, and its order is the SDK's
    bool same = true;
    {
        app::Settings plain;
        const std::vector<cfg::Desc> all = app::HostSettings(plain);
        for (const cfg::Desc& d : list) {
            for (const cfg::Desc& a : all)
                if (Key(a) == Key(d) && cfg::ValueText(a) != cfg::ValueText(d)) {
                    same = false;
                    std::printf("     %s starts as %s, was %s\n", Key(d).c_str(), cfg::ValueText(d).c_str(), cfg::ValueText(a).c_str());
                }
        }
    }
    Check(same, "the fixture game: every setting it shows starts with the value it had before");
    Check(s.widescreen && s.hud_edges && s.generate_mips && s.smooth_2d && s.mouse_aim && !s.ambient_occlusion && !s.soft_shadows && !s.far_shadows,
          "the fixture game: the defaults of the features it lists, and of the settings it has checked, are the SDK's");
    Check(Problems().empty(), "the fixture game: its presets and live_settings name nothing the list leaves out");
    // the menu on each platform: as the unfiltered list would show it, but for the settings the filter removes
    for (bool windows : {false, true}) {
        std::vector<std::string> before;
        for (const cfg::Desc& d : Everything())
            if (app::IsLiveOn(windows, d)) before.push_back(Key(d));
        std::vector<std::string> now;
        for (const cfg::Desc& d : list)
            if (app::IsLiveOn(windows, d)) now.push_back(Key(d));
        std::string gone;
        for (const std::string& k : before)
            if (!Has(now, k)) gone += (gone.empty() ? "" : ", ") + k;
        const std::string want = windows ? "keyboard.mouse_menus" : "";
        Check(gone == want, std::string("the fixture game: the ") + (windows ? "Windows" : "Mac") + " menu loses [" + gone + "], as the design says [" + want + "]");
    }
    // Menu sounds is on both platforms' menus, on the Game page
    for (bool windows : {false, true}) {
        bool on_game_page = false;
        for (const cfg::Desc& d : list)
            if (Key(d) == "audio.menu_sounds") on_game_page = app::IsLiveOn(windows, d) && app::PageOf(d) == 2;
        Check(on_game_page, std::string("the fixture game: Menu sounds is on the Game page of the ") + (windows ? "Windows" : "Mac") + " menu");
    }
    // Volume is on both platforms' menus, on the Game page with Speakers: a whole percentage from 0 to 200, 100 by default
    for (bool windows : {false, true}) {
        bool on_game_page = false;
        for (const cfg::Desc& d : list)
            if (Key(d) == "audio.volume") on_game_page = app::IsLiveOn(windows, d) && app::PageOf(d) == 2 && d.type == cfg::Type::Int && d.min == 0 && d.max == 200;
        Check(on_game_page, std::string("the fixture game: Volume (0 to 200) is on the Game page of the ") + (windows ? "Windows" : "Mac") + " menu");
    }
    Check(s.volume == 100 && ValueIs(list, "audio.volume", "100"), "the fixture game: Volume is 100 by default");
    // the settings text starts the same: the hidden ones are not written
    Check(cfg::Text(list).find("join_ip") == std::string::npos && cfg::Text(list).find("mouse_menus") == std::string::npos,
          "the fixture game: the settings file no longer carries join_ip or mouse_menus");
    // a settings file from before: stale values for hidden settings are read past and kept off
    const std::string file = WriteFile(dir / "settings.toml", "[keyboard]\nmouse_menus = false\n[network]\njoin_ip = \"10.0.0.1\"\n[graphics]\nhud_edges = false\n");
    std::string error;
    Check(cfg::Read(file, list, error) && !s.hud_edges && s.join_ip.empty(), "the fixture game: an older settings file reads: hud_edges off by its file, join_ip not taken");
#endif

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
