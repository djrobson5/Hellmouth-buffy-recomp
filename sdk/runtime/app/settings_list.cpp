// every setting the settings file holds, described once: the host's here, the game's in GameInfo::options. No
// platform code, so the list can be checked anywhere.
#include <algorithm>
#include <cstring>
#include <map>
#include <string>

#include "app/app.h"
#include "audio/surround.h"
#include "core/guide.h"
#include "core/input.h"

// the parts of [audio] speakers' help that differ: what auto counts as a surround output, and what the Mac adds (Spatial headphones is a Mac output)
#ifdef _WIN32
#define PACK_DIR(name) "textures\\" name
#define SWITCH_APPS "Alt-Tab"
#define SPEAKERS_AUTO "(a surround receiver or speakers; headphones with Windows Sonic or Dolby Atmos on count too)"
#define SPEAKERS_SPATIAL ""
constexpr bool kSpatialOutput = false;
#else
#define PACK_DIR(name) "textures/" name
#define SWITCH_APPS "Cmd-Tab"
#define SPEAKERS_AUTO "(a surround receiver or speakers)"
#define SPEAKERS_SPATIAL \
    " Spatial headphones (Mac only) is for headphones and AirPods: it plays that same 5.1 mix so that it sounds around you, in front, to the " \
    "sides and behind, instead of inside your head. Auto never picks it."
constexpr bool kSpatialOutput = true;
#endif

namespace app {

namespace {
std::vector<const char*> ScreenChoices() {
    std::vector<const char*> c;
    for (const std::string& n : ScreenNames()) c.push_back(n.c_str());
    return c;
}
// the settings that need the game's own code (cfg::Desc::feature), or that act on any game but may be unchecked on this one
cfg::Desc Needs(const char* feature, cfg::Desc d) {
    d.feature = feature;
    return d;
}
cfg::Desc Checked(cfg::Desc d) {
    d.needs_check = true;
    return d;
}
// the menu and the settings file alone: no launcher lists it (cfg::Desc::menu_only)
cfg::Desc MenuOnly(cfg::Desc d) {
    d.menu_only = true;
    return d;
}
// what the in-game menu shows after the number of a whole slider (cfg::Desc::unit)
cfg::Desc Unit(const char* unit, cfg::Desc d) {
    d.unit = unit;
    return d;
}

bool Listed(const std::vector<const char*>& names, const char* name) {
    for (const char* n : names)
        if (std::strcmp(n, name) == 0) return true;
    return false;
}
}  // namespace

// the host's settings, before the game's say: the defaults are the values of `s` when this is called
std::vector<cfg::Desc> HostSettings(Settings& s) {
    using cfg::Type;
    static_assert(sizeof(DisplayMode) == sizeof(uint32_t));
    uint32_t* mode = reinterpret_cast<uint32_t*>(&s.display_mode);
    // labels and help as ROTK Fix words them, so the launcher reads the same for every game
    std::vector<cfg::Desc> l = {
        {"display", "mode", Type::Choice, "Display mode",
#ifdef _WIN32
         "Borderless: fills the screen and switches instantly with " SWITCH_APPS " (recommended).\n"
         "Fullscreen: the screen switches to the chosen resolution and refresh rate.\n"
         "Windowed: a normal window you can move around.",
#else
         "Borderless and Fullscreen: macOS's own full screen, at the screen's resolution.\n"
         "Windowed: a normal window you can move around.",
#endif
         nullptr, mode, nullptr, 0, 0, {"fullscreen", "borderless", "windowed"}, "display_mode", nullptr,
         {"Fullscreen", "Borderless", "Windowed"}},
        {"display", "screen", Type::Choice, "Monitor", "Which screen the game runs on.", nullptr, nullptr, &s.screen, 0,
         0, ScreenChoices()},
        {"display", "refresh", Type::Int, "Refresh rate",
         "Only used in fullscreen. Borderless and windowed use the desktop's refresh rate. 0 is the highest the screen "
         "offers.",
         nullptr, &s.refresh, nullptr, 0, 500},
        {"display", "width", Type::Int, "Width",
         "The size of the picture on screen, with height. 0 uses the screen's own size.", nullptr, &s.width, nullptr, 0,
         16384, {}, "width"},
        {"display", "height", Type::Int, "Height",
         "The size of the picture on screen, with width. 0 uses the screen's own size.", nullptr, &s.height, nullptr, 0,
         16384, {}, "height"},
        {"display", "vsync", Type::Bool, "V-Sync",
         "Prevents tearing. The frame rate can't go above the screen's refresh rate.", &s.vsync, nullptr, nullptr, 0, 0,
         {}, "vsync"},
        // a game made ready for 120 (its timing, camera and animation run at the new rate) says so: elsewhere it only runs the game twice as fast
        Needs("high_frame_rate", {"display", "high_frame_rate", Type::Bool, "120 frames a second",
         "Off keeps the original game's 60. Needs a screen that shows 120. F6 changes it while playing.",
         &s.high_frame_rate}),
        {"display", "show_fps", Type::Bool, "Frame rate counter",
         "Shows the frames per second in the top right corner of the screen.", &s.show_fps},
        {"display", "render_percent", Type::Choice, "Render resolution",
         "The game is drawn at this share of the screen's height, then fitted to it. Native draws exactly the pixels "
         "the picture fills on screen, which is less than 100% when the picture has black bars above and below. Above "
         "gives a cleaner, sharper picture (supersampling) and costs speed; below is faster but softer.",
         nullptr, &s.render_percent, nullptr, 0, 0, {"50", "75", "0", "100", "125", "150", "200", "250", "300"},
         "render_percent", nullptr,
         {"50%", "75%", "Native", "100% (screen's height)", "125%", "150%", "200% (supersampling)",
          "250% (supersampling)", "300% (supersampling)"}},
        {"graphics", "anti_aliasing", Type::Choice, "Anti-aliasing",
         "Smooths jagged edges (MSAA). Higher costs speed, most of all with a high render resolution.", nullptr,
         &s.msaa, nullptr, 0, 0, {"0", "2", "4", "8"}, nullptr, nullptr, {"Off", "2x", "4x", "8x"}},
        {"graphics", "smaa", Type::Bool, "SMAA",
         "Smooths jagged edges after the picture is drawn, including the outlines of leaves and grass that "
         "anti-aliasing misses. Works with anti-aliasing on or off; costs very little.",
         &s.smaa},
        {"graphics", "upscaler", Type::Choice, "Upscaler",
         "Draws the game smaller and rebuilds a sharp, smooth picture from several frames: faster, and it smooths jagged "
         "edges as well. FSR works on any graphics card (FSR 4 on the newest AMD ones); DLSS needs an NVIDIA RTX card. "
         "Replaces Render resolution and Anti-aliasing while on. DLSS takes effect at the next start.",
         nullptr, &s.upscaler, nullptr, 0, 0, {"0", "1", "2"}, nullptr, nullptr, {"Off", "AMD FSR", "NVIDIA DLSS"}},
        {"graphics", "upscaler_quality", Type::Choice, "Upscaler quality",
         "How much smaller the game is drawn for the upscaler. Native draws it at full size and only smooths it (DLAA "
         "with DLSS); Quality is the best balance; Performance and Ultra performance are fastest but softer.",
         nullptr, &s.upscaler_quality, nullptr, 0, 0, {"0", "1", "2", "3", "4"}, nullptr, nullptr,
         {"Native", "Quality", "Balanced", "Performance", "Ultra performance"}},
        {"graphics", "anisotropic_filtering", Type::Choice, "Texture filtering",
         "Anisotropic filtering: keeps ground and walls sharp at a distance.", nullptr, &s.aniso, nullptr, 0, 0,
         {"0", "2", "4", "8", "16"}, "anisotropic_filtering", nullptr, {"Off", "2x", "4x", "8x", "16x"}},
        {"graphics", "lod_bias", Type::Float, "Texture sharpness",
         "Shows textures at higher detail sooner. Too high can shimmer. 0.00 is the game's own.", nullptr, nullptr,
         nullptr, -100, 0, {}, nullptr, &s.lod_bias},
        {"graphics", "console_textures", Type::Bool, "Original texture softness",
         "At high resolutions the game's textures show their full, raw detail (lava, rock and water look grainier "
         "than on a TV). This draws them at the detail the Xbox used at its own resolution: softer, as you remember "
         "them. Menus and the HUD are not changed.",
         &s.console_textures},
        Checked({"graphics", "generate_mips", Type::Bool, "Fill in missing mipmaps",
         "Many of the game's ground and wall textures have no smaller copies for distance, so they shimmer and crawl "
         "as they recede. This makes the copies when the texture loads. Menus and the HUD are not changed. "
         "Off: as the game draws them.",
         &s.generate_mips}),
        Unit("%", {"graphics", "sharpening", Type::Int, "Sharpening",
         "Crisper picture. 0 turns it off. While playing, [ switches it on and off to compare.", nullptr, &s.sharpening,
         nullptr, 0, 100}),
        Checked({"graphics", "smooth_2d", Type::Bool, "Smooth menus and HUD",
         "Menu pictures, icons and text that the game draws unfiltered are upscaled smoothly instead of turning into "
         "blocks at higher render resolutions. Off: as the game draws them.",
         &s.smooth_2d}),
        {"graphics", "colour_look", Type::Choice, "Colour look",
         "Original: the game's own colours.\nFilm: richer contrast, cool shadows and warm highlights.\nVivid: stronger "
         "colour.\nDark fantasy: cooler and moodier, with less colour.\nWhile playing, ] switches between them.",
         nullptr, &s.colour_look, nullptr, 0, 0, {"original", "film", "vivid", "dark"}, nullptr, nullptr,
         {"Original", "Film", "Vivid", "Dark fantasy"}},
        Unit("%", {"graphics", "look_strength", Type::Int, "Look strength", "How strongly the colour look is applied.", nullptr,
         &s.look_strength, nullptr, 0, 100}),
        Needs("scene_marks", {"graphics", "ambient_occlusion", Type::Bool, "Contact shading",
         "Darkens the 3D scene a little where surfaces meet: wall bases, under props, around a character's feet. "
         "A short reach, not whole rooms. Needs the Vulkan renderer: with Direct3D 12 it does nothing. While playing, ' "
         "switches it on and off to compare.",
         &s.ambient_occlusion}),
        Needs("scene_marks", Unit("%", {"graphics", "ao_strength", Type::Int, "Contact shading strength",
         "How dark the shading is at its darkest. 0 shows no shading.", nullptr, &s.ao_strength, nullptr, 0, 100})),
        Needs("far_shadows", {"graphics", "far_shadows", Type::Bool, "Longer shadow distance",
         "The game draws the shadows of characters other than Buffy only within about 9 metres (350 units) of the camera, so an enemy "
         "gets its shadow when it is close. On draws them out to about 25 metres (1000 units). Off is the game's own distance. It takes "
         "effect within a moment, with either renderer.",
         &s.far_shadows}),
        Needs("shadow_fade", {"graphics", "soft_shadows", Type::Bool, "Soft shadow edges",
         "Blurs the edge of the shadows of characters a little, so that it is not the hard, stepped line the game draws: the shadow stays "
         "as dark and as sharp in shape as before. Needs the Vulkan renderer: with Direct3D 12 it does nothing.",
         &s.soft_shadows}),
        {"graphics", "brightness", Type::Float, "Brightness",
         "1.00 is the game's own picture. Higher lifts dark scenes and caves without washing out white.", nullptr,
         nullptr, nullptr, 50, 200, {}, nullptr, &s.brightness},
        {"graphics", "hdr", Type::Bool, "HDR",
         "For HDR screens with Windows HDR on: fire, sky and lights shine brighter. The game was made for normal "
         "screens, so this brightens what it drew rather than adding detail. On other screens the picture stays as it is.",
         &s.hdr},
        {"graphics", "renderer", Type::Choice, "Renderer",
#ifdef _WIN32
         "Vulkan is the default: the renderer this game's own features were built on. Direct3D 12 has what Vulkan still lacks, "
         "HDR and the upscalers, so choose it for those. If Vulkan can't start, Direct3D 12 is used. "
         "Takes effect at the next start.",
#else
         "Direct3D 12 is the tested renderer. Vulkan is still being made: it draws the game but is untested and lacks "
         "HDR and the upscalers. If it can't start, Direct3D 12 is used. Takes effect at the next start.",
#endif
         nullptr, &s.renderer, nullptr, 0, 0, {"0", "1"}, nullptr, nullptr,
#ifdef _WIN32
         {"Direct3D 12", "Vulkan"}},
#else
         {"Direct3D 12", "Vulkan (in development)"}},
#endif
        Needs("widescreen", {"graphics", "widescreen", Type::Bool, "Widescreen correction",
         "Shows more at the sides on a screen 3:2 or wider (on by default). Off keeps the original 4:3 picture, with bars at the sides.", &s.widescreen, nullptr,
         nullptr, 0, 0, {}, "widescreen"}),
        Needs("screen_hud", {"graphics", "hud_edges", Type::Bool, "HUD at the screen edges",
         "With widescreen: the health bar, the weapon and the other pieces of the in-game display sit at the left and right edges of the "
         "wide picture (on by default). Off keeps them in the middle, where the 4:3 picture was. Menus and the tips box stay in the middle "
         "either way.",
         &s.hud_edges}),
        {"graphics", "movie_display", Type::Choice, "Movie display",
         "Fit: the movies fill a wide screen with correct proportions (the black bars above and below the film are "
         "cut off).\nStretch: the whole movie frame is stretched to the screen.\n4:3: the movie as on the console, with "
         "bars at the sides.\nZoom: as Fit, and the movies made for a 4:3 screen fill a wide screen too, their top and "
         "bottom cut off.",
         nullptr, &s.movie_display, nullptr, 0, 0, {"fit", "stretch", "4:3", "zoom"}, nullptr, nullptr,
         {"Fit", "Stretch", "4:3", "Zoom"}},
        {"graphics", "movie_subtitles", Type::Bool, "Movie subtitles",
         "Subtitles for the film clips, from subtitle files (.srt) in the subtitles folder beside the game, named as "
         "the movie (the log names each movie as it starts). The games have none of their own.",
         &s.movie_subtitles},
        Unit("%", {"graphics", "movie_sharpening", Type::Int, "Sharper cutscenes",
         "The movies are only 640 x 480. This sharpens them at their own pixel size before they are stretched to your "
         "screen, so faces and edges look crisper. 0 shows them as the game always did.",
         nullptr, &s.movie_sharpening, nullptr, 0, 100}),
        Unit(" ms", {"graphics", "cutscene_audio_delay", Type::Int, "Cutscene sound delay",
         "Bluetooth speakers and headphones play sound late. This holds the movie picture back to match (150-300 ms is "
         "typical). 0 = off.",
         nullptr, &s.movie_delay, nullptr, 0, 500}),
        {"textures", "replace", Type::Bool, "Use texture packs",
         "Shows sharper or remade pictures from texture packs. A pack goes in its own folder inside " PACK_DIR("replace") "; "
         "remove the folder to go back to the original pictures.",
         &s.texture_replace},
        {"textures", "dump", Type::Bool, "Save game textures",
         "For making texture packs: every picture the game uses is saved as a PNG in " PACK_DIR("dump") " as you play. Levels "
         "load a little slower the first time. Turn it off when you have what you need.",
         &s.texture_dump, nullptr, nullptr, 0, 0, {}, "texture_dump"},
        Unit("%", {"input", "vibration", Type::Int, "Vibration",
         "Controller rumble from the original Xbox version. 0 turns it off.", nullptr, &s.vibration, nullptr, 0, 100}),
        Unit("%", {"input", "stick_deadzone", Type::Int, "Stick deadzone",
         "How far a stick must move before it counts, in % of its travel. 0 leaves it to the game, as on the Xbox. "
         "Where the game's own is known, any other value replaces it, so a lower one makes the sticks quicker to "
         "answer; raise it if your character drifts.",
         nullptr, &s.stick_deadzone, nullptr, 0, 50}),
        Unit("%", {"input", "trigger_threshold", Type::Int, "Trigger sensitivity",
         "How far the triggers must be pulled to count as pressed, in % of their travel. 0 leaves it to the game, as "
         "on the Xbox.",
         nullptr, &s.trigger_threshold, nullptr, 0, 90}),
        {"touch", "controls", Type::Choice, "Touch controls",
         "On a phone or tablet: Auto draws the buttons on the screen until you use a controller, and brings them back when you touch the "
         "screen. Off never draws them; a touch is then a mouse click, as it is without them.",
         nullptr, &s.touch_controls, nullptr, 0, 0, {"auto", "off"}, nullptr, nullptr, {"Auto", "Off"}},
        {"touch", "size", Type::Choice, "Touch control size", "How big the buttons on the screen are.", nullptr, &s.touch_size,
         nullptr, 0, 0, {"small", "medium", "large"}, nullptr, nullptr, {"Small", "Medium", "Large"}},
        Unit("%", {"touch", "opacity", Type::Int, "Touch control opacity",
         "How solid the buttons on the screen are drawn: lower is more see-through.", nullptr, &s.touch_opacity, nullptr, 10, 100}),
        Unit("%", {"audio", "volume", Type::Int, "Volume",
         "The whole game's sound. Over 100% raises quiet sound for quiet speakers or headphones; a limiter keeps the loudest moments from "
         "crackling. 100% is as the game plays it.",
         nullptr, &s.volume, nullptr, 0, 200}),
        {"audio", "speakers", Type::Choice, "Speakers",
         "Stereo, or 5.1 surround. Auto uses 5.1 when your sound output has 6 or more channels " SPEAKERS_AUTO ", stereo otherwise. "
         "In 5.1 the sounds that come from a place in the game move between the front and the back speakers as it did on the Xbox "
         "in surround; music and the rest stay in front." SPEAKERS_SPATIAL,
         nullptr, &s.speakers, nullptr, 0, 0, {"auto", "stereo", "5.1", "headphones"}, nullptr, nullptr,
         {"Auto", "Stereo", "5.1 surround", "Spatial headphones"}, audio::OfferedSpeakerChoices(kSpatialOutput)},
        {"audio", "menu_sounds", Type::Bool, "Menu sounds", "Sounds as you move around this menu and change settings.", &s.menu_sounds},
        // a derived feature ("guide"): the game has a guide.md (core/guide.h). A launcher can't know whether a player dropped one in, so it never lists this
        Needs("guide", MenuOnly({"menu", "guide_text_size", Type::Choice, "Guide text size",
         "How big the text on the Guide page is. It changes at once, and the page stays where you were reading.",
         nullptr, &s.guide_text_size, nullptr, 0, 0, {"small", "medium", "large"}, nullptr, nullptr, {"Small", "Medium", "Large"}})),
        Needs("system_link", {"network", "join_ip", Type::String, "Co-op host address",
         "Also looks for a co-op host at this address, past the local network. Empty searches the local network only.",
         nullptr, nullptr, &s.join_ip, 0, 0, {}, "join_ip"}),
    };
    // [controls]: which controller button presses each Xbox button, named by what the game does with it
    static const char* const kKeys[8] = {"a", "b", "x", "y", "black", "white", "left_trigger", "right_trigger"};
    static const char* const kXbox[8] = {"Xbox A", "Xbox B", "Xbox X", "Xbox Y", "Xbox Black", "Xbox White",
                                         "Xbox left trigger", "Xbox right trigger"};
    std::vector<const char*> sources(std::begin(input::kSources), std::end(input::kSources));
    std::vector<const char*> names(std::begin(input::kSourceNames), std::end(input::kSourceNames));
    for (int i = 0; i < (kGame.remap_controls ? 8 : 0); i++) {
        const char* action = size_t(i) < kGame.button_actions.size() ? kGame.button_actions[size_t(i)] : nullptr;
        cfg::Desc d{"controls", kKeys[i], Type::Choice, action ? action : kXbox[i],
                    "The button on your controller that does this. As on the Xbox by default (the Xbox's Black and "
                    "White buttons are the bumpers).",
                    nullptr, &s.buttons[i], nullptr, 0, 0, sources, nullptr, nullptr, names};
        l.push_back(d);
    }
    l.push_back({"window", "pause_unfocused", Type::Bool, "Pause in the background",
                 "The game stops, picture and sound, while another window is in front (" SWITCH_APPS "), and carries on "
                 "where it was when you come back.",
                 &s.pause_unfocused});
    l.push_back({"window", "mute_unfocused", Type::Bool, "Mute in the background",
                 "No sound while another window is in front; the game keeps running.", &s.mute_unfocused});
    l.push_back({"window", "background_input", Type::Bool, "Controller in the background",
                 "Controllers still play the game while another window is in front. Off: only the window in front "
                 "gets them, so pressing buttons in another program does nothing here.",
                 &s.background_input});
    l.push_back({"system", "one_core", Type::Bool, "One processor core",
                 "The game's own threads take turns on one processor core, as they did on the Xbox, instead of "
                 "running side by side. A little slower. Try it if the game crashes at random on a Windows on ARM "
                 "PC; read at start.",
                 &s.one_core});
    if (!kGame.achievements.empty() || kGame.recomp_achievements_id)
        l.push_back({"achievements", "notify", Type::Bool, "Achievement notes",
                     "A note in the corner of the screen when you earn an achievement. The list is on the in-game "
                     "menu (F10) and in the launcher.",
                     &s.achievement_notes});
    if (kGame.discord_app_id) {
        l.push_back({"discord", "enabled", Type::Bool, "Discord status",
                     "Shows on your Discord profile that you're playing, and which level, while Discord is running "
                     "on this PC. Nothing is sent anywhere else.",
                     &s.discord});
        l.push_back({"discord", "app_id", Type::String, "Discord application",
                     "Another Discord application id to show instead of the game's own; empty uses the game's.",
                     nullptr, nullptr, &s.discord_app_id});
    }
    // [keyboard]: on by default, it changes nothing for a controller
    l.push_back({"keyboard", "enabled", Type::Bool, "Keyboard and mouse",
                 "Play with the keyboard and mouse as well as a controller. The keys work like the controller's "
                 "buttons; the game's hints still show the controller's.",
                 &s.keyboard});
    l.push_back({"keyboard", "player", Type::Choice, "Keyboard player",
                 "Which player the keyboard and mouse play as. Player 2 lets one person use the keyboard in co-op "
                 "while the other uses a controller.",
                 nullptr, &s.keyboard_player, nullptr, 0, 0, {"1", "2"}, nullptr, nullptr, {"Player 1", "Player 2"}});  // stores 1 or 2
    l.push_back(Needs("mouse_aim", {"keyboard", "mouse_aim", Type::Bool, "Mouse aiming",
                 "While the ranged attack is held, moving the mouse aims, as the left stick does on a controller.",
                 &s.mouse_aim}));
    l.push_back(Needs("mouse_aim", Unit("%", {"keyboard", "mouse_sensitivity", Type::Int, "Mouse sensitivity",
                 "How far a mouse movement turns the aim, in % (100 is the default).", nullptr, &s.mouse_sensitivity,
                 nullptr, 10, 400})));
    l.push_back(Needs("mouse_aim", {"keyboard", "mouse_invert_y", Type::Bool, "Invert mouse aiming",
                 "Reverses up and down for aiming with the mouse while the ranged attack is held: moving the mouse forward "
                 "aims down. The controller and the camera have their own invert settings in the game's Options > Camera.",
                 &s.mouse_invert_y}));
    // a derived feature: the game has said when its menus are up (GameInfo::in_menus), which is all this works from
    l.push_back(Needs("in_menus", {"keyboard", "mouse_menus", Type::Bool, "Mouse in the menus",
                 "In the game's menus the mouse wheel moves up and down, a left click chooses and a right click goes "
                 "back.",
                 &s.mouse_menus}));
    for (uint32_t i = 0; i < keys::kCount; i++) {
        const char* label = keys::kLabels[i];
        if (i >= keys::kA && i <= keys::kRightTrigger && size_t(i - keys::kA) < kGame.button_actions.size() &&
            kGame.button_actions[i - keys::kA])
            label = kGame.button_actions[i - keys::kA];
        l.push_back({"keyboard", keys::kSettingKeys[i], Type::String, label,
                     "The keys that do this, comma separated (\"Mouse1, Enter\"); empty for none.", nullptr, nullptr,
                     &s.keys[i]});
    }
    return l;
}

const std::vector<const char*>& KnownFeatures() {
    static const std::vector<const char*> k = {"widescreen", "screen_hud", "scene_marks", "shadow_fade", "far_shadows", "mouse_aim", "system_link", "high_frame_rate"};
    return k;
}

bool Supports(const char* feature) {
    if (std::strcmp(feature, "in_menus") == 0) return kGame.in_menus != nullptr;
    if (std::strcmp(feature, "guide") == 0) return guide::Current() != nullptr;
    return Listed(kGame.features, feature);
}
bool Hidden(const cfg::Desc& d) { return d.feature && !Supports(d.feature); }
bool Unchecked(const cfg::Desc& d) { return d.needs_check && !Listed(kGame.checked, (std::string(d.section) + "." + d.key).c_str()); }

void ApplyGameSettings(Settings& s) {
    for (const cfg::Desc& d : HostSettings(s))
        if (d.flag && (Hidden(d) || Unchecked(d))) *d.flag = false;
}

namespace {
std::string Key(const cfg::Desc& d) { return std::string(d.section) + "." + d.key; }
bool HasKey(const std::vector<cfg::Desc>& l, const char* key) {
    return std::any_of(l.begin(), l.end(), [&](const cfg::Desc& d) { return Key(d) == key; });
}
}  // namespace

// the host's settings the game supports, then the game's; the defaults are the values here before Load
std::vector<cfg::Desc> SettingsList() {
    std::vector<cfg::Desc> l;
    for (cfg::Desc& d : HostSettings(Get()))
        if (!Hidden(d)) l.push_back(std::move(d));
    // the game's own settings go with the graphics ones, before textures; one that asks (Desc::after) goes right after the setting it names
    auto at = std::find_if(l.begin(), l.end(), [](const cfg::Desc& d) { return std::string(d.section) == "textures"; });
    std::vector<const cfg::Desc*> anchored;
    for (const cfg::Desc& o : kGame.options) {
        if (o.after && HasKey(l, o.after)) anchored.push_back(&o);
        else at = l.insert(at, o) + 1;
    }
    std::map<std::string, size_t> placed;  // by anchor: how many options already sit after it, so that they keep their order
    for (const cfg::Desc* o : anchored) {
        auto anchor = std::find_if(l.begin(), l.end(), [&](const cfg::Desc& d) { return Key(d) == o->after; });
        if (anchor == l.end()) l.push_back(*o);  // an anchor that is another option, listed later
        else l.insert(anchor + std::ptrdiff_t(1 + placed[o->after]++), *o);
    }
    return l;
}

namespace {
// the menu's settings, by platform (the renderer and host of each act on different ones); the game's own are GameInfo::live_settings
const char* const kLiveMac[] = {
    "display.show_fps", "display.vsync", "display.high_frame_rate", "display.render_percent", "graphics.anti_aliasing",
    "graphics.smaa", "graphics.anisotropic_filtering", "graphics.lod_bias", "graphics.console_textures", "graphics.generate_mips", "graphics.sharpening",
    "graphics.smooth_2d", "graphics.colour_look", "graphics.look_strength", "graphics.ambient_occlusion", "graphics.ao_strength", "graphics.far_shadows", "graphics.soft_shadows", "graphics.brightness", "graphics.widescreen", "graphics.hud_edges",
    "textures.replace", "textures.dump", "audio.volume", "audio.speakers", "input.vibration", "input.stick_deadzone", "input.trigger_threshold", "touch.controls", "touch.size", "touch.opacity", "window.pause_unfocused",
    "window.mute_unfocused", "window.background_input", "keyboard.mouse_aim", "keyboard.mouse_sensitivity",
    "keyboard.mouse_invert_y", "keyboard.enabled", "keyboard.player", "achievements.notify", "audio.menu_sounds", "menu.guide_text_size"};
const char* const kLiveWindows[] = {
    "display.show_fps", "display.vsync", "display.render_percent", "graphics.upscaler", "graphics.upscaler_quality", "graphics.anti_aliasing",
    "graphics.anisotropic_filtering", "graphics.lod_bias", "graphics.console_textures", "graphics.generate_mips", "graphics.sharpening", "graphics.smooth_2d",
    "graphics.colour_look", "graphics.look_strength", "graphics.ambient_occlusion", "graphics.ao_strength", "graphics.far_shadows", "graphics.soft_shadows", "graphics.brightness", "graphics.widescreen", "graphics.hud_edges", "graphics.movie_display",
    "graphics.movie_sharpening", "graphics.cutscene_audio_delay", "audio.volume", "audio.speakers", "input.vibration", "input.stick_deadzone",
    "input.trigger_threshold", "window.pause_unfocused", "window.mute_unfocused", "window.background_input", "keyboard.mouse_aim", "keyboard.mouse_sensitivity", "keyboard.mouse_invert_y", "keyboard.mouse_menus", "keyboard.enabled",
    "keyboard.player", "achievements.notify", "discord.enabled", "audio.menu_sounds", "menu.guide_text_size"};
}  // namespace

bool IsLiveOn(bool windows, const cfg::Desc& d) {
    const std::string k = std::string(d.section) + "." + d.key;
    if (windows) {
        for (const char* l : kLiveWindows)
            if (k == l) return true;
    } else {
        for (const char* l : kLiveMac)
            if (k == l) return true;
    }
    for (const char* l : kGame.live_settings)
        if (k == l) return true;
    return false;
}

bool IsLive(const cfg::Desc& d) {
#ifdef _WIN32
    return IsLiveOn(true, d);
#else
    return IsLiveOn(false, d);
#endif
}

// which page a setting goes on: 0 picture, 1 controls, 2 game
int PageOf(const cfg::Desc& d) {
    std::string s = d.section;
    if (s == "display" || s == "graphics" || s == "textures") return 0;
    if (s == "input" || s == "keyboard" || s == "controls" || s == "window" || s == "touch") return 1;
    if (s == "achievements" || s == "discord") return 2;
    return 2;
}

}  // namespace app
