#pragma once
#include <atomic>
#include <cstdint>
#include <filesystem>
#include <functional>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include "core/keys.h"
#include "core/settings_file.h"
#include "core/touch.h"

namespace input {
struct Pad;
}

// achievements (app/achievements.cpp): a game lists them in GameInfo::achievements and earns them with Unlock
namespace ach {
struct Def {
    const char* id;     // kept in achievements.txt; never changed once released
    const char* title;
    const char* desc;
    uint32_t points = 0;  // what it is worth, as the game's list for RecompLauncher says (tools/recomp-achievements.json); 0: none, the menu shows no points
    // progress: the name of the counter (Count, Add) that counts towards it and the number it is earned at; the in-game menu's Achievements page shows
    // "82 / 100" on it until it is earned, and nothing else does (not the launchers, not achievements.txt). Null name or 0: none.
    const char* counter = nullptr;
    uint32_t target = 0;
};
void Start();                                 // at start: what's earned so far, and the list for the launcher
// Recomp Achievements (RecompLauncher's, third_party/rl-achievements; built in with XBE_RL_ACHIEVEMENTS, else these do nothing). Only
// when RecompLauncher started the game (RL_SESSION in the environment): in every other start none of this runs.
void Connect();                               // once, in the game's own process just before it boots (not the keeper, the supervisor or a tool mode)
void Frame();                                 // once per presented frame (the renderer's ImGui frame): reads what the launcher says
void Casual(const char* reason);              // unlocks from now are Casual for this session ("cheats", "debug"); any thread, once a reason
void SaveLoaded();                            // the player loaded a saved game
void Unlock(const char* id);                  // any thread; once. The first call for an id in a process also sends it to the launcher as an event
bool Has(const char* id);
uint64_t Count(const char* name);             // a running total the game keeps (saved with the achievements)
uint64_t Add(const char* name, uint64_t n);   // adds and returns the new total
void Flush();                                 // write what's not written yet (at exit and before a level restart)
std::filesystem::path SavedFile();            // achievements.txt: where what is earned is kept
void DrawNotes(float scale);                  // the renderer's ImGui frame: "Achievement earned" in the corner
bool TestNote();                              // the in-game menu's test note: queues a note that unlocks and sends nothing, shown whoever else shows notes. False: [achievements] notify is off (real notes will not show)
// the in-game menu's Achievements page: each of the game's achievements, in its order, with what is earned (when, as achievements.txt has it)
struct Entry {
    std::string id, title, desc, when;
    uint32_t points = 0;
    bool earned = false;
    uint64_t count = 0;   // its counter as it stands (not capped), when it has one and it is not earned
    uint32_t target = 0;  // what the counter counts to; 0: no progress to show
};
std::vector<Entry> Entries();
void* MenuIcon(const std::string& id);        // the achievement's <id>.png as g_ui_picture gives it; null if there is none or no way to draw it. The renderer's ImGui frame
// Virtues (opt-in, the launcher's Journey page): ATHELAS_VIRTUES=<dealt>,<taken>, percents the launcher works out
// from the deeds earned and sets for the game it starts. 100 each when it isn't set.
uint32_t VirtueDealt();                       // the damage the player's hits do, percent
uint32_t VirtueTaken();                       // the damage the player takes, percent
// Fate (opt-in, the Journey page): ATHELAS_FATE=1. The launcher makes enemies tougher through ATHELAS_VIRTUES; here
// every enemy counts twice towards the kill deeds, and Fate's own deeds are earned.
bool Fate();
// the deeds every game shares: the kill deeds (100 to 5,000) and Fate's two; a game adds them to its list
void SharedDeeds(std::vector<Def>& v);
// an enemy defeated by a player: the total, the count for the level being played ("kills@<id>"), the kill deeds
void Defeated();
// a level's run: Started with its deed id when it begins, Done when it's completed: a line in records.txt beside
// achievements.txt (when, level, seconds, enemies defeated, Fate), the counters completed@<id> and
// levels_completed, and on Fate fate@<id> and the deed fate_one; only for the level being played, once. FateDone:
// completed on Fate before.
void LevelStarted(const char* id);
void LevelDone(const char* id);
bool FateDone(const char* id);
// Fellowship (opt-in, ATHELAS_FELLOWSHIP=1): in co-op, while both players are fighting, their hits do 10% more
bool FellowshipOn();
}  // namespace ach

// Discord status (app/discord.cpp), started once the window is up
namespace discord {
void Start();
}

// the host side: window, settings
namespace app {

enum class DisplayMode : uint32_t { Fullscreen, Borderless, Windowed };

struct Settings {
    DisplayMode display_mode = DisplayMode::Borderless;
    std::string screen = "main";     // the screen the game opens on: "main", or a Windows display name, "DISPLAY2"
    uint32_t refresh = 0;            // fullscreen refresh rate in Hz; 0 the highest the screen has for the size
    uint32_t width = 0, height = 0;  // 0 is the desktop mode
    uint32_t render_percent = 100;   // of the output height
    uint32_t fps_cap = 0;            // frames a second the window shows at most, 0 no limit; set by the game's frame rate setting
    bool vsync = true;
    uint32_t aniso = 0;              // 0 as the game asks
    std::string join_ip;                   // co-op: a host past the LAN the system link search also asks
    bool widescreen = true;                // 16:9 picture on a wide display (a screen narrower than 3:2 keeps 4:3); false keeps the console's 4:3 with side bars
    bool hud_edges = true;                 // [graphics] hud_edges: with widescreen, the game's HUD pieces at the picture's left and right edges, not in the middle (what moves is the game's: src/game/hud_place.h)
    bool texture_dump = false;             // write each texture as it is first seen to textures/dump (texture packs)
    bool texture_replace = true;           // draw texture pack files from textures/replace in place of the game's
    float brightness = 1.0f;               // a curve over the picture as shown: 1 the game's own, more lifts the darks
    float lod_bias = 0.0f;                 // added to the game's mip level bias: below 0 picks sharper texture levels
    bool console_textures = false;         // 3D textures pick the detail level the console did at its own 480 lines
    bool generate_mips = true;             // a texture of one level (at least 64 texels a side) gets a mip chain made for it; 2D draws still read level 0 alone
    uint32_t sharpening = 0;               // 0 to 100: contrast adaptive sharpening over the picture as shown
    bool smaa = false;                     // SMAA over the frame (edges smoothed after drawing, on top of or instead of MSAA)
    bool smooth_2d = true;                 // unfiltered 2D pictures (menus, HUD) upscaled bicubic past 1.2x the console's lines
    bool high_frame_rate = false;          // [display] high_frame_rate: 120 frames a second rather than the console's 60
    bool show_fps = false;                 // [display] show_fps: the frames per second in the screen's top right corner
    uint32_t msaa = 0;                     // anti-aliasing samples: 0 off, 2, 4 or 8
    uint32_t upscaler = 0;                 // 0 off, 1 FSR (AMD, any card), 2 DLSS (NVIDIA RTX): drawn smaller, upscaled temporally
    uint32_t upscaler_quality = 1;         // 0 native (DLAA / FSR native AA), 1 quality, 2 balanced, 3 performance, 4 ultra performance
    bool hdr = false;                      // HDR output on an HDR screen (Windows HDR on), read at start
    uint32_t renderer = 0;                 // 0 Direct3D 12, 1 Vulkan (Direct3D 12 if it can't start), read at start; Vulkan is the default
    uint32_t colour_look = 0;              // 0 original, 1 film, 2 vivid, 3 dark fantasy
    uint32_t look_strength = 100;          // 0 to 100, how much of the look
    bool ambient_occlusion = false;        // contact shading in the 3D scene (Vulkan renderer only; gpu/ao.h)
    uint32_t ao_strength = 50;             // 0 to 100, how dark the shading is at its darkest
    bool soft_shadows = false;             // [graphics] soft_shadows: the shadows' edges blurred a little (Vulkan renderer only; gpu/shadow.h)
    bool far_shadows = false;              // [graphics] far_shadows: other characters' shadows are drawn up to 1000 units from the camera, not 350 (the game's: src/game/shadows.cpp)
    uint32_t speakers = 0;                 // [audio] speakers: 0 auto (5.1 when the output device has 6 or more channels), 1 stereo, 2 5.1, 3 spatial headphones (Mac only)
    uint32_t volume = 100;                 // [audio] volume: 0 to 200, the master volume in % (audio/volume.h): over 100 raises the sound, through a soft limiter
    bool menu_sounds = true;               // [audio] menu_sounds: the in-game menu's own sounds (audio/menu_sound.h), at a fixed quiet level
    uint32_t guide_text_size = 1;          // [menu] guide_text_size: the Guide page's text, 0 small, 1 medium, 2 large (only for a game that has a guide: core/guide.h)
    // [input], as ROTK Fix's controller options; 0 deadzone and threshold leave it to the game, as on the console
    uint32_t vibration = 100;              // 0 to 100, rumble strength
    uint32_t stick_deadzone = 0;           // 0 to 50, % of a stick's travel read as centred
    uint32_t trigger_threshold = 0;        // 0 to 90, % of a trigger's pull read as released
    // [touch]: the on-screen controls (core/touch.h), on a device with a touch screen
    uint32_t touch_controls = 0;           // [touch] controls: 0 auto (shown until a controller is used), 1 off
    uint32_t touch_size = 1;               // [touch] size: 0 small, 1 medium, 2 large
    uint32_t touch_opacity = 50;           // [touch] opacity: 10 to 100, % of solid
    // [controls]: for each Xbox button the game reads (A B X Y black white left trigger right trigger), the
    // controller button that presses it, as input::kSources; as on the Xbox by default
    uint32_t buttons[8] = {0, 1, 2, 3, 5, 4, 6, 7};
    uint32_t movie_display = 0;            // movies: 0 fit (the middle 16:9, the default), 1 stretch, 2 4:3 (the console's frame), 3 zoom (4:3 movies fill the width too)
    uint32_t movie_sharpening = 75;        // 0 to 100, sharpening at the movie's own pixel size (75 by default, the player's choice)
    uint32_t movie_delay = 0;              // ms the movie picture is held back, for late (Bluetooth) sound
    bool movie_subtitles = true;           // a movie's subtitles from subtitles\<movie>.srt beside the exe, when there
    // [keyboard]: keys and mouse buttons press the controller's buttons on one player's port (keys.h)
    bool keyboard = true;
    uint32_t keyboard_player = 1;          // 1 or 2
    std::string keys[keys::kCount];        // each action's keys, comma separated; keys::kDefaults and the game's
    bool mouse_aim = true;                 // [keyboard] mouse_aim: while the ranged attack is held, the mouse aims (the left stick)
    uint32_t mouse_sensitivity = 100;      // [keyboard] mouse_sensitivity, percent
    bool mouse_invert_y = false;           // [keyboard] mouse_invert_y: mouse aiming up and down reversed
    bool mouse_menus = true;               // [keyboard] mouse_menus: in the game's menus the wheel moves, right click goes back
    // [window]: when the game window loses the focus (another window in front, Alt-Tab)
    bool pause_unfocused = false;          // the game stops, picture and sound, until it has the focus again
    bool mute_unfocused = false;           // the sound goes quiet while it runs on
    bool background_input = true;          // [window] background_input: controllers still play while another window has the focus
    bool achievement_notes = true;         // [achievements] notify: a note in the corner when one is earned
    bool discord = false;                  // [discord] enabled: what the game is doing on the player's Discord profile
    std::string discord_app_id;            // [discord] app_id: another Discord application than the game's own
    bool one_core = false;                 // [system] one_core: the game's threads take turns on one core, as on the Xbox
};

Settings& Get();
std::string DefaultKeys(uint32_t action);  // an action's keys when the settings file does not say: keys::kDefaults, or the game's own (GameInfo::key_defaults)
void Load();  // a settings file that is not TOML ends the run (kExitBadSettings); a missing one is made with defaults
void Save();
// a note Save writes at the top of the settings file, as comment lines (a game whose settings live elsewhere says where)
void SetSettingsNote(const std::string& comment_lines);
void LogSettings();  // every setting, as the settings file has them
// every setting the file holds, the host's and the game's. A host setting whose feature the game doesn't list (GameInfo::features) is left
// out, so the menu, --describe-settings and the settings file never have it.
std::vector<cfg::Desc> SettingsList();
// Every host setting before the game's say, over `s`: the ones SettingsList filters carry cfg::Desc::feature or needs_check. Also what the
// two Get()s use to start the values (below).
std::vector<cfg::Desc> HostSettings(Settings& s);
// The settings' starting values, from GameInfo: a bool of a feature the game doesn't list is off, and so is one that needs a check and
// isn't in GameInfo::checked. Both Get()s (the window host's in settings.cpp, the harness's) call it on the new Settings, before the file
// is read: a hidden setting is never read, so it stays off whatever the file says; a checked-type one still takes the file's value.
void ApplyGameSettings(Settings& s);
bool Supports(const char* feature);  // the game lists it (GameInfo::features), or, for a derived one ("in_menus", "guide"), has what it names
bool Hidden(const cfg::Desc& d);     // the setting's feature is not supported
bool Unchecked(const cfg::Desc& d);  // the setting needs a check and the game's list doesn't have it
const std::vector<const char*>& KnownFeatures();  // the names GameInfo::features may hold
// the in-game menu's settings (the ones that take effect at once, not the game's own live_settings): the page they go on (0 picture,
// 1 controls, 2 game), and whether this platform's menu shows one. IsLiveOn asks for either platform (windows: true for Windows's list).
bool IsLive(const cfg::Desc& d);
bool IsLiveOn(bool windows, const cfg::Desc& d);
int PageOf(const cfg::Desc& d);
std::filesystem::path SettingsFile();   // --config, or GameInfo::settings in the data folder (DataDir)
#ifndef _WIN32
// a launcher's further --describe-settings fields for a setting; empty for one this host doesn't act on, left out of the list
std::string LauncherFields(const cfg::Desc& d);
#endif

// The command line, for a launcher (an option takes its value as "--game <path>" or "--game=<path>"):
//   --game <folder with the xbe, or a disc image>   --config <settings file>   --textures <folder>   --log <file>
//   --saves <folder>: the console's hard disk (save games, the game's cache)   --shader-cache <folder>
//   --screenshots <folder>: where \ saves a PNG of the picture
//   --data <folder> (or RECOMPLAUNCHER_DATA in the environment): one folder for everything the game writes, in place of the
//   one beside the exe (on a Mac, in an app, ~/Library/Application Support/Buffy): the settings, the hard disk, logs, screenshots,
//   the shader cache, the remembered disc image and the game's code the first start builds. Each of the options above still names its own place.
//   With all of them given nothing is written beside the exe, which may then be read-only.
//   --no-dialogs: failures end the run with their exit code and a line in the log, without a message box
//   --version, --describe-settings: one line, or the settings as JSON, on stdout; then exit 0
//   --prepare (Windows, and a Mac build with the game's code in a dylib): build the game's code (see PrepareGameCode) with no window and no questions, print "progress <0 to 1>
//   <what it is doing>" lines on stdout, and exit 0 when it is built; any other code, with the reason on stderr, when not.
//   The game is not started.
struct CommandLine {
    std::filesystem::path game, config, textures, log, saves, shader_cache, screenshots, data;
    bool no_dialogs = false, version = false, describe = false;
    bool any_release = false;  // --any-release: start another release of the game without asking (the launcher asked)
    bool prepare = false;      // --prepare: set up, don't play (no dialogs either)
    bool relaunched = false;   // --relaunched: the game restarting itself for a level: no splash, never builds, never asks
    bool clean_work = false;   // --clean-work, with --prepare: delete the build's work folder once the code is built
    int instance = 0;  // --instance N: a second copy on this PC for system link tests
};
const CommandLine& Args();
// exit codes a launcher turns into a message; a crash or anything else is another code
enum ExitCode : int {
    kExitOk = 0,
    kExitNoGame = 2,        // the game files are not where --game (or assets) says, or are another game
    kExitWrongRelease = 3,  // the game, but not the release this build was made from
    kExitNoD3D12 = 4,       // the graphics card or driver cannot run the renderer
    kExitBadSettings = 5,   // the settings file is not readable
    kExitGpuLost = 6,       // the graphics driver stopped or reset while playing (Windows' GPU timeout, a driver crash)
    kExitNoGameCode = 7,    // the recompiled game code (the DLL beside the executable) is missing or will not load
    kExitStaleGameCode = 8, // the DLL is there but was built for another version of this executable or of the game
    kExitBuildFailed = 9,   // --prepare: the game's code could not be built (the reason is on stderr and in logs\compile.log)
    kExitBootFailed = 10,   // the game's boot failed after everything else was in place (the reason is in the log)
    kExitNoPicture = 11,    // Windows: Vulkan never showed a picture; Direct3D 12 is saved for the next start (vulkan_check.cpp)
};
// logs the reason, shows it unless --no-dialogs, and ends the process with code
[[noreturn]] void Fail(int code, const std::wstring& message);
#ifdef _WIN32
// Vulkan that starts but never shows a picture (vulkan_check.cpp). VulkanFailedLastStart: before the renderer is made; true when the
// last Vulkan start never showed a picture, and Direct3D 12 is then saved and used. VulkanStarting: Vulkan's Init succeeded.
// VulkanCheckDone: its first frame was presented, or a Fail for another reason. VulkanExiting: the game ends or restarts for a level;
// before a first frame, after Vulkan's first 3 s, the marker stays (a black window closed). VulkanNoPicture: acquire or present has failed for 5 s with
// no frame ever presented; saves Direct3D 12 and ends the game with a message. VulkanTestNoPicture: XBE_VK_TEST_NO_PICTURE=1
// makes every acquire fail as a timeout would (=2 the same, never giving up, as a hang), to test the two nets.
bool VulkanFailedLastStart();
void VulkanStarting();
void VulkanCheckDone();
void VulkanExiting();
[[noreturn]] void VulkanNoPicture(const char* why);
bool VulkanTestNoPicture(bool& give_up);
#endif
std::filesystem::path TextureDir();  // --textures, or textures in the data folder: replace/ holds packs, dump/ dumps
std::filesystem::path SavesDir();        // --saves, or hdd in the data folder (hddN for --instance N above 1)
std::filesystem::path ShaderCacheDir();  // --shader-cache, or shadercache in the data folder
std::filesystem::path ScreenshotDir();   // --screenshots, or Screenshots in the data folder
std::filesystem::path LogFolder();       // --log's folder, or logs in the data folder; crash dumps and M captures go by it
// Where the game writes what is not named by an option above: --data, else RECOMPLAUNCHER_DATA, else the folder of the exe.
// What ships with the exe and is only read (the splash, subtitles, the achievement pictures, the compiler folder) stays beside it.
std::filesystem::path DataDir();
void LogSystem();    // the machine and the settings, at a run's start
uint64_t OneCoreMask();  // the fastest processor core, as an affinity mask (for [system] one_core)
void ApplyDisplay();  // any thread
struct Mode {
    uint32_t width, height;
};
Mode Desktop();  // the chosen screen's desktop mode
// the screens Windows has, "main" first then each display name ("DISPLAY1"...), as the screen setting takes them
const std::vector<std::string>& ScreenNames();
void* ScreenMonitor();  // HMONITOR of the screen setting's screen, the main one when that screen is not there
Mode Output();
float RenderScale(uint32_t guest_height);
// the output is 3:2 or wider: the console reports a widescreen TV and the frame is shown 16:9, else 4:3 as on a 4:3 TV
bool Widescreen();
// the shape the frame is shown at: 4:3 without widescreen, else the output's shape, at least 16:9 and at most
// g_max_frame_aspect (16:9 unless the game handles wider screens: its 3D, 2D and movies then follow FrameAspect)
float FrameAspect();
// set by a game: FrameAspect is 4:3 with side bars for now (its front end, its movies), though widescreen is on
extern std::atomic<bool> g_frame_43;
float WideAspect();  // FrameAspect without g_frame_43
// 120 frames a second now: from [display] high_frame_rate, and F6 while playing
extern std::atomic<bool> g_high_frame_rate;
extern float g_max_frame_aspect;

std::filesystem::path ExeDir();
#ifndef _WIN32
// What ships with the program and is only read (the compiler folder of the first start, the achievement pictures an app carries): beside
// the executable, or in an app (Buffy.app/Contents/MacOS/<exe>) its Contents/Resources. DataDir is where the game writes.
std::filesystem::path AppFolder();
// Where the game's code is built and kept (XBE_GAME_CODE_DLL; gamebuild::Layout::code): DataDir, except on Android (the app's internal files folder).
std::filesystem::path CodeDir();
#endif
// the game in assets (game_files.cpp): its folder and this executable's xbe, from the extracted files or a disc
// image (.iso), which it mounts as D:; false after telling the player what is missing
struct GameFiles {
    std::filesystem::path dir;
    std::vector<uint8_t> xbe;
};
bool FindGame(GameFiles& game);  // where --game says (a folder or an image), else in assets: fails the run when it is not there
// FindGame for one place, without ending the run: given empty looks in assets. False with what to tell the player in problem.
// With XBE_GAME_CODE_DLL another release of the game is never accepted: the code is built from this copy, and has to be the
// release this program was made for.
struct GameSearch {
    std::wstring problem;
    int code = 0;  // the exit code Fail would have used
};
bool FindGameFrom(const std::filesystem::path& given, GameFiles& game, GameSearch& search);
// A disc image chosen in a system file picker has no path, but a URI ("content://...", Android): FindGameFrom takes one as it takes a path, with the file
// read in place and never copied, and D: is the Disc (GameFiles::dir is then DataDir, a real folder). The host that has such a picker sets this to turn
// the URI into a descriptor open for reading, that can be read at a position, or -1 with problem told in words for the player. Unset, a URI is refused.
// (The runtime knows nothing of how it is done: it is built without JNI too, for the headless Android build.)
using OpenPickedFile = int (*)(const std::string& uri, std::wstring& problem);
extern OpenPickedFile g_open_picked_file;
bool IsPickedUri(const std::filesystem::path& given);
// The game for a Windows start: --game, else the disc image remembered in <data>\disc_image.txt, else what is in assets beside
// the exe, else a file picker asks the player and the choice is remembered. Where nobody can be asked (--no-dialogs, --prepare,
// --relaunched) a game that cannot be found ends the run as FindGame does. False when the player cancels the picker.
bool ChooseGame(GameFiles& game);
std::string Sha1(const std::vector<uint8_t>& data);  // lower case hex
// the recompiled code, when the executable carries none (XBE_GAME_CODE_DLL): <data>\build\<IMAGE_LIBRARY>, loaded by its full path
// before the first call into it. It is built on the player's PC from their own disc: when it is missing, or its stamp is not
// the one this executable expects, the first start compiles it behind a progress window (game_code.cpp, game_build.cpp). A
// relaunched process and --no-dialogs never build and end the run (kExitNoGameCode or kExitStaleGameCode) when
// it is not there. False after telling the player why the game cannot start.
bool PrepareGameCode(const GameFiles& game);
// the host's (first_start.cpp, Android): PrepareGameCode returned false because the player stopped the build, which is no failure of the run
bool GameCodeBuildStopped();
// --prepare: the same, with no window and no questions; the exit code of the run (kExitOk, or kExitBuildFailed with the reason on stderr)
int PrepareOnly(const GameFiles& game);
// a line on this process's stdout or stderr (the launcher's pipe, or the console it was typed in); UTF-8, a newline added
void PrintOut(const std::string& line);
void PrintErr(const std::string& line);
int Instance();  // Args().instance
void* Window();  // HWND
// Windows: the window's big and small icon from <data>\Buffy.ico, the one the first start made from the disc (window_icon.cpp); nothing if there is none
void SetWindowIcons(void* window);
// Windows: "<title>.lnk" beside the executable, made or brought up to date (target, folder, icon, a given --data); best effort, never fatal (shortcut.cpp).
// None for a restart for a level, a start with --no-dialogs, or one RecompLauncher made (RECOMPLAUNCHER=1 in the environment).
void UpdateShortcut();
#ifdef _WIN32
// Windows, the very first thing wWinMain does (supervisor.cpp). A normal play start by RecompLauncher (RECOMPLAUNCHER=1; not --prepare,
// --relaunched, --version or --describe-settings) runs the game as a child of this same executable inside a job object only this process
// holds, waits until the last process of the chain has gone (the game starts a new process at each level load), and ends with that one's
// exit code, so that RecompLauncher's Stop, which ends only the process it started, ends the whole game. Returns, and the game runs in
// this process, for any other start and when the job or the child cannot be made.
void Supervise();
#endif
void* MetalLayer();  // not Windows: the window's CAMetalLayer, null when the window has none (the renderer draws into it)
#ifdef __ANDROID__
void* AndroidWindow();  // Android: the window's ANativeWindow, which the renderer's surface is made from (null before the window is up)
bool InBackground();    // Android: the activity is paused (Home, recents): the window is going or gone
void SetBackground(bool background);  // host: SDL's thread, as the activity is paused and resumed
void AppEnding();                     // host: the app is being closed (wakes WaitForeground)
// the renderer's thread, with the game held (Paused): waits until the app is in front with a window, which is then returned; null if the app ends
void* WaitForeground();
#endif
void KeepScreenHeadroom();  // not Windows: after each swapchain is made (host::LayerKeepHeadroom says why)
extern std::atomic<uint32_t> g_pixel_height;  // not Windows: the window's height in the screen's own pixels, for the render scale
extern std::atomic<uint32_t> g_pixel_width;   // not Windows: its width, for the Native render resolution
// not Windows: the window's size in pixels while it is full screen (width << 32 | height), else 0. Output is then the screen's shape, as
// [display] width and height don't switch modes there.
extern std::atomic<uint64_t> g_full_screen_size;
// boot splash: GameInfo::splash .bmp or .png beside the exe, up before the game window
bool OpenSplash();        // window thread, at launch; false without one, and the game window opens at once
void SplashFirstFrame();  // the game's first Swap: waits out the splash's minimum, then opens the game window
void CloseSplash();       // window thread
void OpenGameWindow(bool apply = true);  // any thread but the window thread's; returns once the window is up
// relaunched: the previous instance keeps its window up until this one has shown its first frames (handover.cpp)
bool StartHandover();   // window thread, at launch; true: the game window starts hidden
bool HandingOver();
void FinishHandover();  // any thread but the window thread's: opens the game window, lets the old instance go
void PreviousProcessEnded();  // Windows, any thread: the previous instance has ended; the window thread checks the screen's mode
// a Mac's side of the old instance (kernel::Relaunch): the window's place and size go in the environment for the next one
// before it starts, and once it has, it may come forward. Any thread but the window thread's.
void HandoverStarting();
int HandoverOpen(const std::string& exe);  // the next instance as an app of its own: its pid, or -1 to start it as a process
void HandoverStarted(int pid);
void HandoverFinished(int pid);  // it has shown its window: it's brought forward

// held around ImGui: the window thread's messages and the renderer's frame
std::recursive_mutex& UiLock();

// what the game repo defines once
using Option = cfg::Desc;  // a game setting in the settings file, described for a launcher
struct GameInfo {
    const wchar_t* title;        // window and splash
    const wchar_t* short_title;  // message boxes
    const wchar_t* name;         // window classes, crash dumps, handover event
    const char* log;             // log prefix
    const char* settings;        // settings file beside the exe, unless --config names another
    const char* version;         // --version: one line, "<program> <version>"
    const wchar_t* splash;       // .bmp or .png beside the exe
    const wchar_t* missing;      // message when neither the game files nor a disc image are found
    uint32_t title_id;           // the xbe's title id: another one is another game (kExitNoGame), not another release
    std::vector<std::pair<const char*, const char*>> images;  // xbe file name, executable name
    std::vector<Option> options;
    std::vector<cfg::Preset> presets;  // --describe-settings: a launcher's preset menu
    // What the host's settings need of the game (app/settings_list.cpp). A host setting that works through the game's own code is shown, and
    // starts at its default, only when the game lists the feature; the others are left out and off. Features: widescreen (its own wide
    // picture), screen_hud (HUD pieces marked with d3d::SetScreenHud: graphics.hud_edges), scene_marks (the end of the 3D scene marked:
    // contact shading), shadow_fade (d3d::ShadowFade: soft shadow edges), far_shadows (its own shadow distance hook), mouse_aim (a held
    // button that aims with the left stick, as keyboard.cpp has it), system_link (XNet co-op: network.join_ip).
    std::vector<const char*> features;
    // The settings ("section.key") of the host that act on every game, which this game has checked: they keep the default the SDK gives. Any
    // other host setting of that kind (graphics.generate_mips, graphics.smooth_2d) is shown and starts off until it is listed.
    std::vector<const char*> checked;
    // [controls]: the game's name for what each Xbox button does (A B X Y black white left trigger right trigger),
    // the launcher's labels; empty ones show the button's name
    std::vector<const char*> button_actions;
    // the settings file's toml::table, for what options cannot hold
    void (*load)(const void* table);
    void (*save)(void* table);
    void (*init)();                // after the settings load, before the window and boot
    void (*loaded)();              // image in memory, before its entry runs
    void (*window)(void* hwnd);    // the game window is up, before boot
    // window thread, each message after ImGui's; true returns result instead of the host's handling
    bool (*message)(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);
    void (*ui)(double fps);        // each frame inside the ImGui frame, UiLock held
    void (*pad)(int port, input::Pad& pad);  // a polled pad before the game gets it
    void (*rumble)(int port, uint16_t& left, uint16_t& right);
    // the game's own stick handling, so that [input] stick_deadzone can go below it: a round dead zone and the push at
    // which its reading is full, as fractions of a stick's travel. 0 if not known: the setting can then only add to it.
    float stick_deadzone = 0;
    float stick_full = 1;
    // [controls] in the settings (the overlay, --describe-settings): off for a game that remaps its buttons another way
    bool remap_controls = true;
    // [keyboard]: the game's own default keys where they differ from keys::kDefaults ({keys::kBlack, "Tab"})
    std::vector<std::pair<uint32_t, const char*>> key_defaults;
    // the in-game menu: the game's settings (options) that take effect while playing, "section.key"; the host's
    // own are listed in overlay.cpp
    std::vector<const char*> live_settings;
    void (*save_settings)() = nullptr;                // the menu closed after a change: null saves the settings file
    void (*setting_changed)(const cfg::Desc&) = nullptr;  // the menu changed one, at once
    // the keyboard in the game's own menus: in_menus says when they are up (the front end, not a pause in a level);
    // there the keys bound to Start press B, so Esc goes back, and with menu_accept_start the keys bound to A press
    // Start (a game whose menus take Start to go on, "press start" among them); with menu_start_with_a they press
    // both (a game whose menus go on with A but whose title screen takes only Start)
    void (*file_opened)(const char* name) = nullptr;  // each file the game opens (any thread), to follow its state
    void (*file_read)(const char* name) = nullptr;    // each read from a file (any thread): a game's movie streaming
    // a file the game cannot play without (true): when it is missing the run ends with kExitNoGame, naming it, instead
    // of the game crashing on it (an incomplete copy of the game)
    bool (*required_file)(const char* name) = nullptr;
    bool (*in_menus)() = nullptr;
    bool menu_accept_start = false;
    bool menu_start_with_a = false;
    // with menu_start_with_a: when it says so only (a title screen), A's keys press Start too; elsewhere in the menus
    // they press A alone (The Two Towers' Yes/No pop-ups took the Start as their answer, #17)
    bool (*start_with_a_now)() = nullptr;
    // achievements: every one the game has, in the order the lists show them (empty: none)
    std::vector<ach::Def> achievements;
    // a line under each achievement's description on the in-game menu's Achievements page (null: none), such as who made the
    // list. Never in the corner note.
    const char* achievements_credit = nullptr;
    // the game's id in RecompLauncher's catalogue, for Recomp Achievements (null: not connected); the version is `version` after its last space
    const char* recomp_achievements_id = nullptr;
    // Discord status: the game's Discord application id (its name is what Discord shows as the game), and what the
    // game is doing for the status's two lines, asked every few seconds from another thread (empty: "In the menus")
    const char* discord_app_id = nullptr;
    std::string (*activity)() = nullptr;        // "Helm's Deep"
    std::string (*activity_state)() = nullptr;  // "As Gandalf", "Co-op"
    // The in-game menu's picture, beside its title: a PNG in the data folder, and the part of it to show (u0, v0, u1, v1, fractions of the file, to leave out a margin
    // a file may have; 0, 0, 1, 1 for all of it). No file: the menu's header has the title alone. Only with a renderer that draws
    // pictures (g_ui_picture).
    struct MenuPicture {
        const char* file = nullptr;
        float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    };
    MenuPicture menu_picture;
    // The menu's picture and the window's icon are the game's own, the XBE's dashboard icon ($$XTIMAGE, xbe/dashboard_icon.h): when the file
    // menu_picture names is not in the data folder, it is written there from the XBE at the start, before the window is made
    // (menu_picture.h). Needs menu_picture.file. A game with the picture made some other way (Hellmouth's first start) leaves it off.
    bool picture_from_xbe_icon = false;
    // The game's own threads take turns, one running game code at a time, as on the console's one processor (kernel::g_turns in
    // kernel/kernel.h). For a game whose threads share data in a way that only holds when no two of them run at once: Sudeki's
    // loader and main threads. XBE_TURNS=0 or 1 in the environment overrides it.
    bool take_turns = false;
    // The game's on-screen controls for a touch screen (core/touch.h): the buttons it reads, in any order, and the two sticks it reads (kLeftStick,
    // kRightStick; they float under the thumb and are not drawn until held). The SDK lays them out, draws them and turns the fingers into player 1's pad.
    // Empty: the full pad, with the D-pad.
    std::vector<touch::Control> onscreen_controls;
    // The top of the screen, as a fraction of its height, that the on-screen controls leave to the game's HUD (a health bar in a top corner): their
    // top row starts below it. 0: they keep only their own margin.
    float onscreen_top_clear = 0;
};
extern const GameInfo kGame;

// sleeps out the rest of the frame for the fps cap
void Pace();

// the in-game menu (overlay.cpp): F10 or both stick clicks open it, and the game stands still behind it
bool OverlayOpen();
extern std::atomic<bool> g_ui_ready;         // not Windows: the renderer draws ImGui, so the menu can open
// a PNG as a picture for ImGui, kept until the renderer goes: null if it can't be read. Only in the renderer's ImGui frame. The
// pointer itself is null before the renderer has started and after it has gone (both renderers have it).
extern void* (*g_ui_picture)(const std::filesystem::path& png);
void OverlayToggle();                        // not Windows, window thread: F10
bool OverlayEscape();                        // not Windows, window thread: true if the menu took the key
// window thread, before ImGui, the hotkeys and the game see it: a key or mouse button went down (by the codes of keys::kKeys; 256
// for a key the game has no code for). True while the menu waits for a key to bind (Keyboard and mouse): it takes the press
// alone, and a repeat of a key held down too. Only a press that starts after the wait began counts, so the click or the Enter
// that began the wait does not bind itself.
bool KeyCaptureDown(uint32_t vk, bool repeat);
#ifdef _WIN32
bool KeyCaptureMessage(uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);  // the window's messages into it, first of all
#endif
void OverlayPad(int port, input::Pad& pad);  // input::Poll: the menu's stick-click combination, and its masks
void DrawOverlay(double fps);                // the renderer's ImGui frame, UiLock held
bool OverlayMessage(void* hwnd, uint32_t msg, uintptr_t wp, intptr_t lp, intptr_t* result);  // window thread first
void SetFocus(bool focus);                   // window thread: WM_ACTIVATE
void OverlayInit();                          // after ImGui's context is made: the menu's font
float UiScale();                             // ImGui font scale for text about 18 pixels high at 720 lines
// subtitles (app/subtitles.cpp): a line at the bottom of the screen, over the game (a game's translations)
void Subtitle(const std::string& utf8, double seconds);  // any thread; the same line again keeps it showing
void ClearSubtitle();
void DrawSubtitles(float scale);                          // the renderer's ImGui frame (DrawOverlay)
// a movie starting (its name without folder or extension, "fmv_2"): its subtitles\<name>.srt, when there is one, shown
// as subtitles while the movie's frames come (gpu::g_movie), timed from its first frame; any thread
void MovieSubtitles(const std::string& name);
// the game stands still (the menu, or [window] pause_unfocused): the title's thread waits at its next Swap, the
// guest's clocks stop and the sound pauses
bool Paused();
bool Focused();  // the game window has the focus
bool Muted();  // the sound is silent (paused, or [window] mute_unfocused without the focus)
bool Held();   // the game is waiting in Hold now: its sound stands still too
// the title's thread at Swap, while Paused: the guest's clocks stop, present shows the last picture again with the
// menu over it, about 60 times a second, until the pause ends
void Hold(const std::function<void()>& present);

}  // namespace app
