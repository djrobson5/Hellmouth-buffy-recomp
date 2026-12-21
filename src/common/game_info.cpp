#include "app/app.h"

#include "game/extras.h"
#include "game/rewind.h"
#include "game/secrets.h"
#include "game/sound_groups.h"

void WidescreenInit();  // game/widescreen.cpp

namespace {
void GameInit() {
    WidescreenInit();
    extras::Init();
    snapback::Init();  // after the settings are read: whether the rewind bookkeeping runs at all
    sound_groups::Init();  // the sound sliders' gains go to the mixer
}

// an achievement counted by a running total (ach::Add, ach::Count; game/achievements.cpp): the in-game menu's Achievements page shows the total over the
// target ("82 / 100") until it is earned. Written round the entry so that tools/check_recomp_achievements.py still reads the entry's own braces.
ach::Def Counted(ach::Def def, const char* counter, uint32_t target) {
    def.counter = counter;
    def.target = target;
    return def;
}

// the game's own settings: the checkpoints, the two secret assists (listed after it, in the menu and the settings file, not in a launcher), and the six
// sound sliders (listed after Volume, the same way)
std::vector<app::Option> GameOptions() {
    std::vector<app::Option> o = {{"gameplay", "mid_level_checkpoints", cfg::Type::Bool, "Mid-level checkpoints",
                                   "When Buffy dies and you choose Resurrect, the game goes back to a point saved in memory about a minute earlier, "
                                   "instead of the start of the level. Read at the start of each level; saved games are not affected.",
                                   &snapback::g_checkpoints}};
    for (app::Option& d : secrets::Options()) o.push_back(std::move(d));
    for (app::Option& d : sound_groups::Options()) o.push_back(std::move(d));
    return o;
}

// the settings the menu changes while playing: the sound sliders and the secret assists
std::vector<const char*> GameLiveSettings() {
    std::vector<const char*> k = sound_groups::LiveSettings();
    for (const char* s : secrets::LiveSettings()) k.push_back(s);
    return k;
}
}  // namespace

// what the runtime asks of the game; strings must be set, hooks may stay null
const app::GameInfo app::kGame = {
    .title = L"Buffy the Vampire Slayer",
    .short_title = L"Buffy",
    .name = L"Buffy",
    .log = "buffy",
    .settings = "settings.toml",
    .version = "buffy-port 0.5.3",
    .splash = L"splash",
    .missing = L"The game files couldn't be found. Give the game's disc image (.iso), or a folder with Default.xbe and its files.",
    .title_id = 0x45410012,
    .images = {{"default.xbe", "Buffy"}},  // lower case: the launch path is compared in lower case
    .options = GameOptions(),
    // what the host's settings need of the game (GameInfo::features): src/game/widescreen.cpp, the pieces marked with d3d::SetScreenHud,
    // the end of the 3D scene marked, d3d::ShadowFade, src/game/shadows.cpp and keyboard.cpp's mouse aim (the left trigger held). Not
    // system_link: the game doesn't use XNet. Mouse in the menus (in_menus) is not declared: the game has no hook for it.
    .features = {"widescreen", "screen_hud", "scene_marks", "shadow_fade", "far_shadows", "mouse_aim", "high_frame_rate"},
    // host settings that act on any game, checked on this one: they keep the SDK's default (on)
    .checked = {"graphics.generate_mips", "graphics.smooth_2d"},
    .init = GameInit,
    // TInputDeviceController::Poll (0x244F0), both sticks: centred inside 13107.2 of 32768, then rising to full at
    // 13107.2 + 18204.44 (1 / its scale, 0x618C74)
    .stick_deadzone = 13107.2f / 32768,
    .stick_full = (13107.2f + 18204.44f) / 32768,
    // the sound sliders change while playing; the menu tells the mixer's groups at once. The secret assists are read as they are drawn
    .live_settings = GameLiveSettings(),
    .setting_changed = sound_groups::Changed,
    // what earns each is in game/achievements.cpp. The ids are permanent once released. Descriptions name places, not bosses:
    // the menu's page lists them all from the start.
    .achievements = {
        {"ch_training", "Welcome to the Hellmouth", "Finish the Spanish Mission.", 5},
        {"boss_malik", "The Harvest", "Beat the High School's boss.", 10},
        {"boss_spike", "School Hard", "Beat The Bronze's boss.", 10},
        {"boss_scylla", "Bad Girls", "Beat the Cemetery's boss.", 10},
        {"boss_matereani", "Dead Man's Party", "Beat the Sunken Church's boss.", 10},
        {"boss_scylla_snake", "Reptile Boy", "Beat the Mansion's boss.", 10},
        {"boss_urd", "Go Fish", "Beat the Docks' boss.", 10},
        {"boss_malik_tiger", "Homecoming", "Beat the boss of the High School's return.", 10},
        {"boss_angel", "Becoming", "Beat the Foundry's boss.", 10},
        {"boss_dark_buffy", "Doppelgangland", "Beat the first boss of the Dreamers' Realm.", 10},
        {"boss_dreamers", "Restless", "Beat the last boss of the Dreamers' Realm.", 10},
        {"boss_master", "Prophecy Girl", "Beat the final boss.", 25},
        {"game_finished", "She Saved the World. A Lot.", "Finish the game, played from its start.", 50},
        {"game_hard", "Five by Five", "Finish the game on Hard, played from its start.", 50},
        {"kills_1", "Into Every Generation", "Kill your first enemy.", 5},
        Counted({"kills_100", "Mr. Pointy", "Kill 100 enemies.", 10}, "kills", 100),
        Counted({"kills_250", "Bored Now", "Kill 250 enemies.", 10}, "kills", 250),
        Counted({"kills_500", "The Slayer", "Kill 500 enemies.", 25}, "kills", 500),
        Counted({"kills_pole_20", "Smashed", "Kill 20 enemies with pole weapons: shovels, bats, axes and the like.", 10}, "kills_pole", 20),
        {"kill_soaker", "Something Blue", "Kill an enemy with the Super Soaker.", 10},
        Counted({"kills_crossbow_5", "Choices", "Kill 5 enemies with the crossbow.", 5}, "kills_crossbow", 5),
        {"secret_1", "Research Party", "Find a secret.", 5},
        {"secret_level", "What's My Line?", "Find every secret in a level with at least 3.", 10},
        {"secret_30", "The Watcher's Diary", "Find 30 secrets.", 25},
        {"secret_all", "Giles Would Be Proud", "Find all 77 secrets.", 50},
        {"die_once", "Killed by Death", "Die for the first time.", 5},
        {"chapter_deathless", "Not Today",
         "Go from a new game or a gang meeting in the Library to the next meeting (or the end) without dying, in a game played from its start.", 25},
        {"history", "Teacher's Pet", "Finish Buffy History 101 in Extras.", 5},
    },
    // RecompLauncher's id for this game: Recomp Achievements events are the ids above (tools/recomp-achievements.json is its list)
    .recomp_achievements_id = "hellmouth-buffy-recomp",
    // the menu's picture, beside its title: the game's own disc picture the first start made for the icon (<data>/Buffy.png, 256 square, the disc's picture as a full
    // square with no margin), all of it
    .menu_picture = {"Buffy.png", 0.0f, 0.0f, 1.0f, 1.0f},
    // the on-screen controls of a touch screen (the SDK's, core/touch.h): what TInputDeviceController::Poll (0x244F0) reads, both sticks, the face
    // buttons, Black, White, both triggers, Start and Back. No D-pad for now.
    .onscreen_controls = {touch::kLeftStick, touch::kRightStick, touch::kA, touch::kB, touch::kX, touch::kY, touch::kBlack, touch::kWhite,
                          touch::kLeftTrigger, touch::kRightTrigger, touch::kStart, touch::kBack},
    // Buffy's health bar fills the top left corner down to about 0.15 of the height (Pixel 9a, 2026-12-21): the top row starts below it
    .onscreen_top_clear = 0.17f,
};
