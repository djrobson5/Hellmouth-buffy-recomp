// A small made up game for the checks that need a game's declaration (check_menu_model, check_menu_paint, check_settings_filter): the
// GameInfo a game gives the SDK, with what the in-game menu and the settings list are made from, and no code, files or data of any game.
// It is shaped like a real game's: one setting of its own, the host's feature settings it wants (every one but system_link), the checked-type
// settings it has checked, a [controls] page, achievements, and a picture for the menu's header, so that the checks run over the same
// settings, pages and rows a game gets. The checks that count them (the menu's rows and pages, the settings the list leaves out) take
// their numbers from this declaration: change it, and they change.
#include "app/app.h"

namespace {
bool g_option = true;  // the game's own setting, the one a real game's option points at
}  // namespace

const app::GameInfo app::kGame = {
    .title = L"Fixture Game",
    .short_title = L"Fixture",
    .name = L"Fixture",
    .log = "fixture",
    .settings = "settings.toml",
    .version = "fixture 1.0",
    .splash = L"splash",
    .missing = L"The game files couldn't be found.",
    .title_id = 0x46495854,
    .images = {{"default.xbe", "Fixture"}},
    .options = {{"gameplay", "fixture_option", cfg::Type::Bool, "A game setting", "A setting of the game's own, to see that the menu lists it.", &g_option}},
    // every feature of the host's settings but system_link (XNet co-op: network.join_ip), and no in_menus: mouse_menus is left out
    .features = {"widescreen", "screen_hud", "scene_marks", "shadow_fade", "far_shadows", "mouse_aim", "high_frame_rate"},
    // host settings that act on any game, checked on this one: they keep the SDK's default (on)
    .checked = {"graphics.generate_mips", "graphics.smooth_2d"},
    .stick_deadzone = 0.4f,
    .stick_full = 1.0f,
    .achievements = {
        {"first", "The First", "Do the first thing.", 5},
        {"second", "The Second", "Do the second thing.", 10},
        {"third", "The Third", "Do the third thing.", 25},
    },
    .recomp_achievements_id = "fixture-game",
    // the menu's picture, beside its title: a PNG in the data folder (the checks draw their own picture, there is no file)
    .menu_picture = {"Fixture.png", 0.0f, 0.0f, 1.0f, 1.0f},
};
