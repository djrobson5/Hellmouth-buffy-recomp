// the host outside Windows, through SDL: window, events, files beside the exe; app/main.cpp's part. All of SDL's events
// are taken here on the first thread, which macOS asks of a window, and which is also what brings the controllers' state
// up to date. The menu is overlay.cpp's, given its window side by ui_events.cpp. No splash. A level restart hands over
// from one process's window to the next one's, as on Windows (StartHandover).
#ifdef __ANDROID__
// the app's entry is SDL_main, which SDLActivity runs from libmain.so: main below is renamed by this header
#include <SDL3/SDL_main.h>
#include <jni.h>
#include <signal.h>
#else
#include <mach-o/dyld.h>
#include <crt_externs.h>
#endif
#include <fcntl.h>
#include <pwd.h>
#include <sys/file.h>
#include <unistd.h>

#include <algorithm>
#include <atomic>
#include <cmath>
#include <chrono>
#include <condition_variable>
#include <csignal>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include <poll.h>

#include "app/app.h"
#include "app/menu_picture.h"
#include "app/supervisor_args.h"
#include "app/touch_host.h"
#include "core/input.h"
#include "core/keys.h"
#include "core/log.h"
#ifdef XBE_GAME_CODE_DLL
#include "app/game_build.h"
#include "app/game_code_recipe.h"
#include "cpu/dispatch.h"
#endif
#include "gpu/backend.h"
#include "gpu/texture_pack.h"
#include "harness.h"
#include "host.h"
#include "image_symbols.h"
#include "kernel/kernel.h"
#include "kernel/keeper.h"

#ifdef __ANDROID__
extern "C" char** environ;
#endif

namespace app {

namespace {

SDL_Window* g_window = nullptr;
void* g_metal_layer = nullptr;

std::string Narrow(const std::wstring& s) { return std::filesystem::path(s).string(); }

// the program's arguments, the executable's path and the environment: the C library's on macOS; on Android main's own (SDL_main is given
// the Intent's arguments, and argv[0] is not a path), where the process's executable is the system's app_process
#ifdef __ANDROID__
int g_argc = 0;
char** g_argv = nullptr;
int ArgCount() { return g_argc; }
char** ArgValues() { return g_argv; }
char** Environment() { return environ; }
bool SelfPath(char* out, uint32_t* size) {
    const ssize_t n = readlink("/proc/self/exe", out, *size - 1);
    if (n <= 0) return false;
    out[n] = 0;
    return true;
}
#else
int ArgCount() { return *_NSGetArgc(); }
char** ArgValues() { return *_NSGetArgv(); }
char** Environment() { return *_NSGetEnviron(); }
bool SelfPath(char* out, uint32_t* size) { return _NSGetExecutablePath(out, size) == 0; }
#endif

// A level restart replaces this process while its window is in a full-screen Space. macOS is still closing that Space when
// the new process asks for full screen, and drops the request: SDL says it went through and no event ever comes. So it's
// asked again until the window gets there, which took about a second. Once it has, leaving full screen is the player's.
uint64_t g_full_screen_until = 0, g_full_screen_next = 0;

// window thread
void RetryFullScreen() {
    if (!g_full_screen_until) return;
    const uint64_t now = SDL_GetTicks();
    const bool there = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0;
    if (there || now >= g_full_screen_until) {
        if (!there) LOGW("window: full screen wasn't entered");
        g_full_screen_until = 0;
    } else if (now >= g_full_screen_next) {
        g_full_screen_next = now + 500;
        SDL_SetWindowFullscreen(g_window, true);
    }
}

// The window's place and size in points while it isn't in full screen, for the next instance after a level restart
// (BUFFY_WINDOW): it opens just where this one is, over it. Window thread writes, the title's reads.
std::atomic<int> g_place[4] = {};
constexpr const char* kPlaceEnv = "BUFFY_WINDOW";

// window thread
void KeepPlace() {
    if (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) return;
    int x = 0, y = 0, w = 0, h = 0;
    SDL_GetWindowPosition(g_window, &x, &y);
    SDL_GetWindowSize(g_window, &w, &h);
    g_place[0] = x, g_place[1] = y, g_place[2] = w, g_place[3] = h;
}

// The handover's new side: the window is there but can't be seen until the game has shown its first frames
// (FinishHandover, from D3DDevice_Swap); then it can, comes forward, and the old instance is told it may go.
std::string g_handover_fifo;
std::atomic<bool> g_handing{false}, g_reveal{false};
uint64_t g_handover_until = 0;

// window thread
void Reveal() {
    host::WindowSeen(g_window, true);
    SDL_RaiseWindow(g_window);
    host::Activate();
    const char byte = 1;
    const int fd = open(g_handover_fifo.c_str(), O_WRONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0 || write(fd, &byte, 1) != 1) LOGW("handover: the previous instance wasn't there to tell");
    if (fd >= 0) close(fd);
    LOGI("handover: the window shows, the previous instance goes");
}

// Full screen entered or left by the player (the green button, Control-Command-F) rather than by the setting. The
// environment carries it over the level restarts, as the window it was done to doesn't outlive the process. It's never
// saved: the next session starts as the setting says.
constexpr const char* kFullScreenEnv = "BUFFY_FULL_SCREEN";

// the window to the settings, or to full screen or not when `full` is 0 or 1; window thread
void ApplyNow(int full = -1) {
    const Settings& s = Get();
    if (full < 0) full = s.display_mode != DisplayMode::Windowed;
    if (!full) {
        g_full_screen_until = 0;
        SDL_SetWindowFullscreen(g_window, false);
        g_full_screen_size = 0;  // the window's size from the settings, not the screen's it is leaving
        Mode out = Output();
        SDL_SetWindowSize(g_window, int(out.width), int(out.height));
        SDL_SetWindowPosition(g_window, SDL_WINDOWPOS_CENTERED, SDL_WINDOWPOS_CENTERED);
    } else {
        // macOS's own full screen, at the desktop's mode: [display] width and height don't switch modes here
        SDL_SetWindowFullscreen(g_window, true);
        g_full_screen_next = SDL_GetTicks() + 1000;  // a request that's working takes about 0.6 s
        g_full_screen_until = g_full_screen_next + 5000;
    }
}

}  // namespace

std::filesystem::path ExeDir() {
    static const std::filesystem::path dir = [] {
#ifdef __ANDROID__
        // an app has no folder of its executable to read or write: the app's own files folder stands in for it
        const char* files = SDL_GetAndroidExternalStoragePath();
        return std::filesystem::path(files ? files : "/data/local/tmp");
#else
        char p[4096];
        uint32_t size = sizeof p;
        return _NSGetExecutablePath(p, &size) == 0 ? std::filesystem::weakly_canonical(p).parent_path()
                                                   : std::filesystem::current_path();
#endif
    }();
    return dir;
}

namespace {

// running from inside a Mac app (sdk/host/bundle.sh): nothing is written beside the executable, and the player is asked
// for the disc image
bool InApp() {
    static const bool in = [] {
        const std::filesystem::path contents = ExeDir().parent_path();
        return ExeDir().filename() == "MacOS" && contents.filename() == "Contents" &&
               contents.parent_path().extension() == ".app";
    }();
    return in;
}

// the app's settings, hard disk and logs, in a folder named by GameInfo::name so that each game keeps its own
std::filesystem::path AppData() {
    const char* home = std::getenv("HOME");
    if (!home || !*home)
        if (const passwd* user = getpwuid(getuid())) home = user->pw_dir;
    return std::filesystem::path(home ? home : "/tmp") / "Library" / "Application Support" / kGame.name;
}

CommandLine g_args;
bool g_print_title_id = false;  // --title-id, which only bundle.sh asks for
bool g_print_paths = false;     // --print-paths: where everything is and goes, one "name: path" a line, and exit (nothing is made)
#ifdef XBE_GAME_CODE_DLL
std::filesystem::path g_game_code;  // --game-code <dylib>: the recompiled game code, instead of <data>/build/<library>
bool g_check_game_code = false;     // --check-game-code: load it, say what it holds, and exit (no window, no game files)
#endif
bool g_print_titles = false;    // --titles, the same: the app's display name and its short name, a line each

// A crash closes the log with "Exit (signal N)", the way every other end closes it: a launcher reading the log can then
// tell it from a force quit, which can write nothing. Only async-signal-safe calls in here.
int g_crash_log = -1;

#ifndef __ANDROID__
void OnCrash(int sig) {
    char line[32] = "Exit (signal ";
    size_t n = std::strlen(line);
    if (sig >= 10) line[n++] = char('0' + sig / 10);
    line[n++] = char('0' + sig % 10);
    line[n++] = ')';
    line[n++] = '\n';
    (void)!write(g_crash_log, line, n);
    std::signal(sig, SIG_DFL);
    std::raise(sig);
}
#endif

#ifdef __ANDROID__
// Android's own handler (debuggerd's, which writes the tombstone and the backtrace to logcat) must still see the crash: it is put back
// and the signal taken again (a fault runs the same instruction once more; abort() raises it again)
struct sigaction g_previous[NSIG];

void OnCrashAndroid(int sig, siginfo_t*, void*) {
    char line[32] = "Exit (signal ";
    size_t n = std::strlen(line);
    if (sig >= 10) line[n++] = char('0' + sig / 10);
    line[n++] = char('0' + sig % 10);
    line[n++] = ')';
    line[n++] = '\n';
    (void)!write(g_crash_log, line, n);
    sigaction(sig, &g_previous[sig], nullptr);
}
#endif

void CloseLogOnCrash() {
    g_crash_log = open(logx::Path().c_str(), O_WRONLY | O_APPEND | O_CLOEXEC);
    if (g_crash_log < 0) return;
#ifdef __ANDROID__
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) {
        struct sigaction action {};
        action.sa_sigaction = OnCrashAndroid;
        action.sa_flags = SA_SIGINFO | SA_NODEFER;
        sigemptyset(&action.sa_mask);
        sigaction(sig, &action, &g_previous[sig]);
    }
#else
    for (int sig : {SIGSEGV, SIGBUS, SIGILL, SIGFPE, SIGABRT}) std::signal(sig, OnCrash);
#endif
}

// The Dock's icon is SDL's window icon on this platform. It is the picture the in-game menu shows (GameInfo::menu_picture: its file in the data
// folder, and the part of it the menu shows): the first start makes it from the player's disc, or a game that asks for it (picture_from_xbe_icon)
// has it made from its XBE's dashboard icon before this. It is used in an app too (the app's own icon, from bundle.sh, is what the Dock shows
// until the window is up). A build outside an app has nothing for macOS to take an icon from, and the Dock would show a bare executable's:
// icon.png beside it, when there is one, as it is (it is already an app icon).
// A Mac app icon is a rounded square on Apple's grid (a shape of 824 in a 1024 canvas, corners of 185: tools/make_icon.py), with
// transparent space around it; macOS shows a window icon as it is given, so a full-square picture would sit in the Dock as a hard
// square, and a rounded square filling the canvas comes out about 1.25 times the other icons' size (measured on macOS 27.2). The picture's part (whole texels x0..x1, y0..y1) is scaled bilinearly into that shape, the corners with a pixel of soft edge.
std::vector<uint8_t> AppleIconShape(const gpu::pack::Image& image, int x0, int y0, int x1, int y1, int size) {
    std::vector<uint8_t> out(size_t(size) * size_t(size) * 4, 0);
    const float shape = float(size) * 824.0f / 1024.0f, corner = float(size) * 185.0f / 1024.0f, edge = (float(size) - shape) / 2;
    const int width = int(image.width);
    const uint8_t* src = image.levels[0].data();
    const float sw = float(x1 - x0), sh = float(y1 - y0);
    auto texel = [&](int x, int y, int c) {
        x = std::clamp(x, x0, x1 - 1), y = std::clamp(y, y0, y1 - 1);
        return float(src[(size_t(y) * size_t(width) + size_t(x)) * 4 + size_t(c)]);
    };
    for (int py = 0; py < size; py++)
        for (int px = 0; px < size; px++) {
            const float fx = float(px) + 0.5f - edge, fy = float(py) + 0.5f - edge;  // in the shape
            // distance outside the rounded square (negative inside), for a one-pixel soft edge
            const float qx = std::max(std::fabs(fx - shape / 2) - (shape / 2 - corner), 0.0f);
            const float qy = std::max(std::fabs(fy - shape / 2) - (shape / 2 - corner), 0.0f);
            const float outside = std::sqrt(qx * qx + qy * qy) - corner;
            const float flat_x = std::fabs(fx - shape / 2) - shape / 2, flat_y = std::fabs(fy - shape / 2) - shape / 2;
            const float d = (qx > 0 && qy > 0) ? outside : std::max(flat_x, flat_y);
            const float cover = std::clamp(0.5f - d, 0.0f, 1.0f);
            if (cover <= 0) continue;
            const float sx = float(x0) + fx / shape * sw - 0.5f, sy = float(y0) + fy / shape * sh - 0.5f;
            const int ix = int(std::floor(sx)), iy = int(std::floor(sy));
            const float ax = sx - float(ix), ay = sy - float(iy);
            uint8_t* o = &out[(size_t(py) * size_t(size) + size_t(px)) * 4];
            for (int c = 0; c < 4; c++) {
                const float v = (texel(ix, iy, c) * (1 - ax) + texel(ix + 1, iy, c) * ax) * (1 - ay) +
                                (texel(ix, iy + 1, c) * (1 - ax) + texel(ix + 1, iy + 1, c) * ax) * ay;
                o[c] = uint8_t(std::clamp(c == 3 ? v * cover : v, 0.0f, 255.0f) + 0.5f);
            }
        }
    return out;
}

void SetAppIcon(SDL_Window* window) {
    gpu::pack::Image image;
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
    bool read = false;
    if (kGame.menu_picture.file) {
        read = gpu::pack::ReadPng(DataDir() / kGame.menu_picture.file, image);
        if (read) u0 = kGame.menu_picture.u0, v0 = kGame.menu_picture.v0, u1 = kGame.menu_picture.u1, v1 = kGame.menu_picture.v1;
    }
    if (!read && !InApp() && gpu::pack::ReadPng(ExeDir() / "icon.png", image)) {
        // icon.png is the game's own app icon (assets/<name>.png), already on Apple's grid: shaped again it would come out at
        // 0.8 of that, smaller than the other icons in the Dock. It goes in as it is.
        if (SDL_Surface* surface = SDL_CreateSurfaceFrom(int(image.width), int(image.height), SDL_PIXELFORMAT_RGBA32, image.levels[0].data(),
                                                         int(image.width) * 4)) {
            SDL_SetWindowIcon(window, surface);
            SDL_DestroySurface(surface);
        }
        return;
    }
    if (!read) return;
    // the part of the picture the menu shows, as whole texels (all of it for 0, 0, 1, 1), in Apple's icon shape
    const int width = int(image.width), height = int(image.height);
    const int x0 = std::clamp(int(u0 * float(width) + 0.5f), 0, width - 1), x1 = std::clamp(int(u1 * float(width) + 0.5f), x0 + 1, width);
    const int y0 = std::clamp(int(v0 * float(height) + 0.5f), 0, height - 1), y1 = std::clamp(int(v1 * float(height) + 0.5f), y0 + 1, height);
    constexpr int kIconSize = 512;  // what the Dock draws at most on a Retina screen, at its largest magnification
    std::vector<uint8_t> icon = AppleIconShape(image, x0, y0, x1, y1, kIconSize);
    if (SDL_Surface* surface = SDL_CreateSurfaceFrom(kIconSize, kIconSize, SDL_PIXELFORMAT_RGBA32, icon.data(), kIconSize * 4)) {
        SDL_SetWindowIcon(window, surface);
        SDL_DestroySurface(surface);
    }
}

}  // namespace

// the same options as on Windows (app.h), "--game <path>" or "--game=<path>"; an argument without dashes is the game
const CommandLine& Args() {
    static const bool parsed = [] {
        CommandLine& c = g_args;
        int n = ArgCount();
        char** v = ArgValues();
        for (int i = 1; i < n; i++) {
            std::string a = v[i];
            bool has_value = false;
            std::string inline_value;
            if (a.rfind("--", 0) == 0)
                if (size_t eq = a.find('='); eq != std::string::npos) {
                    inline_value = a.substr(eq + 1);
                    a.resize(eq);
                    has_value = true;
                }
            auto next = [&]() -> std::filesystem::path {
                if (has_value) return std::filesystem::path(inline_value);
                return i + 1 < n ? std::filesystem::path(v[++i]) : std::filesystem::path();
            };
            if (a == "--game") c.game = next();
            else if (a == "--config") c.config = next();
            else if (a == "--textures") c.textures = next();
            else if (a == "--log") c.log = next();
            else if (a == "--saves") c.saves = next();
            else if (a == "--shader-cache") c.shader_cache = next();
            else if (a == "--screenshots") c.screenshots = next();
            else if (a == "--data") c.data = next();
            else if (a == "--instance") c.instance = std::max(0, std::min(8, std::atoi(next().c_str())));
            else if (a == "--no-dialogs") c.no_dialogs = true;
            else if (a == "--any-release") c.any_release = true;
            else if (a == "--version") c.version = true;
            else if (a == "--title-id") g_print_title_id = true;
            else if (a == "--print-paths") g_print_paths = true;
            else if (a == "--titles") g_print_titles = true;
            else if (a == "--describe-settings") c.describe = true;
            else if (a == "--prepare") c.prepare = true;
            else if (a == "--relaunched") c.relaunched = true;
            else if (a == "--clean-work") c.clean_work = true;
#ifdef XBE_GAME_CODE_DLL
            else if (a == "--game-code") g_game_code = next();
            else if (a == "--check-game-code") g_check_game_code = true;
#endif
            else if (a.rfind("--", 0) != 0 && a.rfind("-psn_", 0) != 0) c.game = a;
        }
        // the data folder, when the player or a launcher names one: --data, else RECOMPLAUNCHER_DATA. Then the layout is Windows's: every
        // path not named by an option of its own is under it (DataDir)
        if (c.data.empty())
            if (const char* env = std::getenv("RECOMPLAUNCHER_DATA"); env && *env) c.data = env;
#ifdef __ANDROID__
        // An app's data folder is its own external files folder (no permission is needed for it). The disc image is the player's choice in the
        // system's file picker (ChooseDisc), kept as a URI in <data>/disc_image.txt: --game still names one for a developer (a path the app can
        // read, such as one in that folder)
        if (c.data.empty())
            if (const char* files = SDL_GetAndroidExternalStoragePath(); files && *files) c.data = files;
        // a level load is another activity's start, which the arguments (--relaunched among them) go to by the Intent (host_android.cpp).
        // It is no dialog's place (no message box for a failure either, as yet); ChooseDisc asks for the disc all the same, with the picker
        c.no_dialogs = true;
#endif
        // a setup run for a launcher asks nobody anything
        if (c.prepare) c.no_dialogs = true;
        // a level restart is the environment's on this platform (kernel::Relaunch), the option is Windows's
        if (std::getenv("XBE_RELAUNCHED")) c.relaunched = true;
        // In an app with no data folder named, the app's own (~/Library/Application Support/Buffy), as the Mac app always had: its
        // settings, hard disk, logs. The files of that layout are not Windows's (logs/<log>.log, achievements.txt among the logs).
        if (InApp() && c.data.empty()) {
            const std::filesystem::path data = AppData();
            auto fill = [](std::filesystem::path& p, const std::filesystem::path& value) {
                if (p.empty()) p = value;
            };
            fill(c.config, data / kGame.settings);
            fill(c.textures, data / "textures");
            fill(c.log, data / "logs" / (std::string(kGame.log) + ".log"));
            fill(c.saves, data / "hdd");
            fill(c.shader_cache, data / "shadercache");
            fill(c.screenshots, data / "Screenshots");
        }
        std::error_code ec;
        for (auto* p : {&c.game, &c.config, &c.textures, &c.log, &c.saves, &c.shader_cache, &c.screenshots, &c.data})
            if (!p->empty()) *p = std::filesystem::absolute(*p, ec);
#ifdef XBE_GAME_CODE_DLL
        if (!g_game_code.empty()) g_game_code = std::filesystem::absolute(g_game_code, ec);
#endif
        return true;
    }();
    (void)parsed;
    return g_args;
}

int Instance() { return Args().instance; }

// Where the game writes what no option names: --data, else RECOMPLAUNCHER_DATA (the layout is then Windows's: settings.toml, hdd/E, logs/,
// achievements.txt, build/Buffy.dylib, cache/ ... directly under it); else, in an app, ~/Library/Application Support/Buffy (the layout the
// Mac app has always had, where Args() has set each option); else the folder of the executable.
std::filesystem::path DataDir() {
    static const std::filesystem::path dir = !Args().data.empty() ? Args().data : InApp() ? AppData() : ExeDir();
    return dir;
}
// Where the game's code is built and kept (<CodeDir>/build, <CodeDir>/cache/game-code: gamebuild::Layout::code): the data folder, except on Android,
// where a library can be loaded only from the app's internal files folder, while the data folder (the disc image, settings, saves, logs) is the
// external one.
std::filesystem::path CodeDir() {
    static const std::filesystem::path dir = [] {
#ifdef __ANDROID__
        if (const char* internal = SDL_GetAndroidInternalStoragePath(); internal && *internal) return std::filesystem::path(internal);
#endif
        return DataDir();
    }();
    return dir;
}
// What ships with the program and is only read: the compiler folder of the first start and the pictures an app carries. Beside the
// executable, or in an app, Contents/Resources (so that Contents/MacOS holds the one executable). sdk/host/bundle.sh does not put compiler/
// there yet (that is milestone M5, the release's packaging): an app made by it today has none, and the first start says so (Blocker).
std::filesystem::path AppFolder() {
    static const std::filesystem::path dir = [] {
#ifdef __ANDROID__
        // the compiler's data files, which the app unpacks from its assets (GameBase.java) into its internal files folder, with the tools in the
        // native library folder (first_start.cpp)
        if (const char* internal = SDL_GetAndroidInternalStoragePath(); internal && *internal) return std::filesystem::path(internal);
#endif
        return InApp() ? ExeDir().parent_path() / "Resources" : ExeDir();
    }();
    return dir;
}
std::filesystem::path TextureDir() { return Args().textures.empty() ? DataDir() / "textures" : Args().textures; }
std::filesystem::path LogFolder() { return Args().log.empty() ? DataDir() / "logs" : Args().log.parent_path(); }
std::filesystem::path SavesDir() {
    std::filesystem::path base = Args().saves.empty() ? DataDir() / "hdd" : Args().saves;
    if (Instance() > 1) base += std::to_string(Instance());
    return base;
}
std::filesystem::path ScreenshotDir() { return Args().screenshots.empty() ? DataDir() / "Screenshots" : Args().screenshots; }
std::filesystem::path ShaderCacheDir() { return Args().shader_cache.empty() ? DataDir() / "shadercache" : Args().shader_cache; }

#ifdef XBE_GAME_CODE_DLL
// The recompiled game code, a dylib built for this executable (the Mac first start builds it from the player's disc, sdk/host/build.sh
// --game-code-dylib from the generated sources): --game-code, else <data>/build/<IMAGE_LIBRARY's name>.dylib, where the build leaves it
// (DataDir: the data folder named, the app's, or the executable's own). It binds to this executable's
// own names when it is loaded, so it is loaded before the first call into the code. Fail is the caller's: the reason is the return.
static std::filesystem::path GameCodePath() {
    if (!g_game_code.empty()) return g_game_code;
    return CodeDir() / "build" / gamecode::Recipe(1).library;
}

// false with what to tell the player when the dylib will not do; code is the exit code Fail would use
static bool LoadGameCode(const std::filesystem::path& dylib, std::wstring& problem, int& code) {
    namespace fs = std::filesystem;
    std::error_code ec;
    const std::wstring name = dylib.filename().wstring();
    if (!fs::exists(dylib, ec)) {
        code = kExitNoGameCode;
        problem = name + L" was not found (" + dylib.wstring() + L"): the game's code is built from your disc at the first start.";
        return false;
    }
    const std::string stamp = gamecode::Stamp();
    dispatch::LoadResult r = dispatch::Load(dylib, stamp.c_str());
    const std::wstring detail = fs::path(r.detail).wstring();
    switch (r.status) {
        case dispatch::LoadStatus::Ok:
            LOGR("Game code: %s", dylib.string().c_str());
            return true;
        case dispatch::LoadStatus::Stale:
            LOGE("Game code: %s says \"%s\"; this executable needs \"%s\" %s", dylib.string().c_str(), r.dll_stamp, stamp.c_str(), r.detail.c_str());
            code = kExitStaleGameCode;
            problem = name + L" was built for another version of this program or of the game. Delete it and start the game to build it again.";
            return false;
        case dispatch::LoadStatus::NotLoaded:
            code = kExitNoGameCode;
            if (r.system_missing)  // not a stale dylib: building it again here would give the same one
                problem = name + L" would not load: " + detail + L". This version of the game needs a newer macOS.";
            else
                problem = name + L" would not load (" + detail + L"): it may be damaged. Delete it and start the game to build it again.";
            return false;
        case dispatch::LoadStatus::NoTables:
        case dispatch::LoadStatus::WrongExeName:
            break;
    }
    code = kExitNoGameCode;
    problem = name + L" is not the game's code: " + detail + L".";
    return false;
}
#endif

#ifdef XBE_GAME_CODE_DLL
// --check-game-code: what the first start's last step would find out, without the game: the dylib is loaded as a start loads it (bound
// to this executable, its stamp compared, its tables and the executable's slots filled) and what it holds is printed. Before the log,
// SDL and the game files: no window, no message box (Fail shows one), no disc. Exit 0 loaded, else the exit code of the start's failure
// (kExitNoGameCode 7, kExitStaleGameCode 8) with the reason on stderr. tools/check_game_code_dylib.sh runs it.
static int CheckGameCode() {
    const std::filesystem::path dylib = GameCodePath();
    std::wstring problem;
    int code = 0;
    const auto began = std::chrono::steady_clock::now();
    if (!LoadGameCode(dylib, problem, code)) {
        std::fprintf(stderr, "game code: not loaded: %s\n", Narrow(problem).c_str());
        return code;
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - began).count();
    const dispatch::Tables t = dispatch::Describe();
    std::printf("game code: %s\n", dylib.string().c_str());
    std::printf("stamp: %s\n", gamecode::Stamp().c_str());
    std::printf("functions: %zu\n", t.functions);
    std::printf("continuations: %zu\n", t.continuations);
    std::printf("externs: %zu of %zu filled\n", t.externs_filled, t.externs);
    std::printf("overrides: %zu defined here, none by the dylib\n", t.overrides);
    std::printf("code: %08X..%08X entry %08X\n", t.code_base, t.code_end, t.entry);
    std::printf("load: %.1f ms\n", ms);
    return kExitOk;
}
#endif

void Fail(int code, const std::wstring& message) {
    std::string text = Narrow(message);
    LOGE("Exit (%d): %s", code, text.c_str());
    logx::Flush();
    if (Args().prepare) {
        // as on Windows: the reason on stderr, and in compile.log, where a launcher looks for it too (this run's, not an earlier build's)
        std::fprintf(stderr, "error: %s\n", text.c_str());
        std::fflush(stderr);
        std::error_code ec;
        std::filesystem::create_directories(LogFolder(), ec);
        const std::filesystem::path log = LogFolder() / "compile.log";
        // compile.log is a build's, written over only while its lock is held (first_start.cpp's BuildLock, the same file): when the lock is
        // taken, a build in another copy has the log open and this line is added to its end. No lock file: no build has run here.
        int lock = open((CodeDir() / "cache" / "game-code.lock").c_str(), O_RDWR | O_CLOEXEC);
        const bool owned = lock < 0 || flock(lock, LOCK_EX | LOCK_NB) == 0;
        std::ofstream(log, std::ios::binary | (owned ? std::ios::trunc : std::ios::app)) << "FAILED: " << text << "\n";
        if (lock >= 0) close(lock);  // the lock goes with it
    }
    // SDL's message boxes are the first thread's, and guest threads fail too: this waits for it to show one. An Android app sets no_dialogs (it asks
    // nothing of its own), but a run that ends is still told: otherwise the player is left with a black screen and an app that is gone
#ifdef __ANDROID__
    if (true)
#else
    if (!Args().no_dialogs)
#endif
        SDL_RunOnMainThread(
            [](void* p) {
                static const std::string title = Narrow(kGame.short_title);
                SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), static_cast<const std::string*>(p)->c_str(), g_window);
            },
            &text, true);
    std::_Exit(code);
}

void* Window() { return g_window; }
#ifdef __ANDROID__
void* AndroidWindow() {
    return g_window ? SDL_GetPointerProperty(SDL_GetWindowProperties(g_window), SDL_PROP_WINDOW_ANDROID_WINDOW_POINTER, nullptr) : nullptr;
}

// Home, the recents screen or a call: Android pauses the activity and then takes the window away (SDL nulls the pointer above on the UI thread,
// at once), and gives a new one on return. SDL's own thread sees the pause first (EventWatch in this file) and sets this; the renderer
// (gpu/vk.cpp) stops presenting, and its thread waits in WaitForeground until there is a picture to draw to again.
namespace {
std::atomic<bool> g_background{false}, g_ending{false};
std::mutex g_background_lock;
std::condition_variable g_background_changed;
}  // namespace

bool InBackground() { return g_background.load(); }

void SetBackground(bool background) {
    {
        std::lock_guard lock(g_background_lock);
        g_background = background;
    }
    g_background_changed.notify_all();
}

void AppEnding() {
    {
        std::lock_guard lock(g_background_lock);
        g_ending = true;
    }
    g_background_changed.notify_all();
}

void* WaitForeground() {
    void* window = nullptr;
    std::unique_lock lock(g_background_lock);
    // the timeout is only a net under the notify (a wake that came between the check and the wait); the thread sleeps otherwise
    while (!g_background_changed.wait_for(lock, std::chrono::milliseconds(250), [&] {
        return g_ending.load() || kernel::g_relaunching.load() || (!g_background.load() && (window = AndroidWindow()) != nullptr);
    })) {
    }
    return g_ending.load() || kernel::g_relaunching.load() ? nullptr : window;
}
#endif
void* MetalLayer() { return g_metal_layer; }
void KeepScreenHeadroom() {
    const char* env = std::getenv("XBE_SCREEN_HEADROOM");  // 0 leaves the layer alone, to compare
    host::LayerKeepHeadroom(g_metal_layer, env && *env ? std::atof(env) : 1.2);
}
std::atomic<uint32_t> g_pixel_height{0};
std::atomic<uint32_t> g_pixel_width{0};
std::atomic<uint64_t> g_full_screen_size{0};

// g_full_screen_size from the window as it is now; window thread
void NoteFullScreen() {
    uint64_t size = 0;
    if (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) {
        int w = 0, h = 0;
        if (SDL_GetWindowSizeInPixels(g_window, &w, &h) && w > 0 && h > 0) size = uint64_t(uint32_t(w)) << 32 | uint32_t(h);
    }
    if (g_full_screen_size.exchange(size) != size && size)
        LOGR("window: full screen, %ux%u pixels: the picture takes the screen's shape", uint32_t(size >> 32), uint32_t(size));
}

std::recursive_mutex& UiLock() {
    static std::recursive_mutex m;
    return m;
}

void ApplyDisplay() {
    SDL_RunOnMainThread([](void*) { ApplyNow(); }, nullptr, false);
}

Mode Desktop() {
    static const Mode m = [] {
        const SDL_DisplayMode* d = SDL_GetDesktopDisplayMode(SDL_GetPrimaryDisplay());
        return d ? Mode{uint32_t(d->w), uint32_t(d->h)} : Mode{1280, 720};
    }();
    return m;
}
const std::vector<std::string>& ScreenNames() {
    static const std::vector<std::string> n{"main"};
    return n;
}
void* ScreenMonitor() { return nullptr; }

// no splash, and a restart opens a new window: nothing outlives the process that a handover could keep showing
bool OpenSplash() { return false; }
void SplashFirstFrame() {}
void CloseSplash() {}
void OpenGameWindow(bool) {}
bool StartHandover() {
    const char* fifo = std::getenv("XBE_HANDOVER_FIFO");
    if (!fifo) return false;
    g_handover_fifo = fifo;
    unsetenv("XBE_HANDOVER_FIFO");  // this instance's own restart makes one of its own
    g_handover_until = SDL_GetTicks() + 8000;  // a game that shows nothing for so long still gets its window
    g_handing = true;
    LOGI("handover: the previous instance waits for the first frames");
    return true;
}

bool HandingOver() { return g_handing; }

void FinishHandover() {
    if (g_handing.exchange(false)) g_reveal = true;
}

void HandoverStarting() {
    if (!g_place[2]) return;
    const std::string place = std::to_string(g_place[0]) + " " + std::to_string(g_place[1]) + " " +
                              std::to_string(g_place[2]) + " " + std::to_string(g_place[3]);
    setenv(kPlaceEnv, place.c_str(), 1);
}

namespace {
// The next instance is opened by Launch Services, with `/` as its folder: a relative path of this one's command line would mean something
// else there. The options that name a place (Args() takes them the same way) go on as absolute paths. A start with no data folder named
// stays that way: --data and RECOMPLAUNCHER_DATA are not added (they would switch an app to the Windows layout).
std::vector<std::string> AbsoluteArguments(int argc, char** argv) {
    static const char* const kPlaces[] = {"--game", "--config", "--textures", "--log", "--saves", "--shader-cache", "--screenshots", "--data", "--game-code"};
    auto absolute = [](const std::string& value) {
        std::error_code ec;
        std::filesystem::path path = std::filesystem::absolute(value, ec);
        return ec || value.empty() ? value : path.string();
    };
    std::vector<std::string> out;
    for (int i = 1; i < argc; i++) {
        std::string a = argv[i];
        if (a.rfind("--", 0) != 0) {
            // an argument without dashes is the game, unless the option before it took it as its value (Args())
            out.push_back(a.rfind("-psn_", 0) == 0 ? a : absolute(a));
            continue;
        }
        const size_t eq = a.find('=');
        const std::string name = a.substr(0, eq);
        bool place = false;
        for (const char* p : kPlaces) place = place || name == p;
        const bool takes_value = place || name == "--instance";
        if (eq != std::string::npos) {
            out.push_back(place ? name + "=" + absolute(a.substr(eq + 1)) : a);
        } else if (takes_value && i + 1 < argc) {
            out.push_back(a);
            out.push_back(place ? absolute(argv[++i]) : std::string(argv[++i]));
        } else {
            out.push_back(a);
        }
    }
    return out;
}
}  // namespace

int HandoverOpen(const std::string& exe) {
    // a relative RECOMPLAUNCHER_DATA, set by whoever started this one, goes on as an absolute path (and is not set when it was not)
    if (const char* data = std::getenv("RECOMPLAUNCHER_DATA"); data && *data && data[0] != '/') {
        std::error_code ec;
        const std::filesystem::path path = std::filesystem::absolute(data, ec);
        if (!ec) setenv("RECOMPLAUNCHER_DATA", path.c_str(), 1);
    }
    return host::OpenInstance(exe, AbsoluteArguments(ArgCount(), ArgValues()));
}

void HandoverFinished(int pid) {
    SDL_RunOnMainThread([](void* p) { host::ActivateOther(int(intptr_t(p))); }, reinterpret_cast<void*>(intptr_t(pid)), true);
}

void HandoverStarted(int pid) {
    SDL_RunOnMainThread([](void* p) { host::YieldActivation(int(intptr_t(p))); }, reinterpret_cast<void*>(intptr_t(pid)), false);
}

// the console's 60 frames a second unless [display] sets a cap; FPS=N in the environment instead, 0 for none. The
// preview has no display to wait for.
void Pace() {
    using clock = std::chrono::steady_clock;
    static clock::time_point next = clock::now();
    static const char* env = std::getenv("FPS");
    uint32_t cap = env ? uint32_t(std::atoi(env)) : g_high_frame_rate ? 120 : Get().fps_cap ? Get().fps_cap : 60;
    auto now = clock::now();
    if (!cap) {
        next = now;
        return;
    }
    auto period = std::chrono::nanoseconds(1000000000ull / cap);
    next += period;
    if (next < now - period) next = now;
    // macOS wakes a sleeping thread up to about 3.4 ms late, which the next frame then makes up, so a third of frames came
    // over 1 ms off. Sleep most of the way and wait out the rest.
    std::this_thread::sleep_until(next - std::chrono::milliseconds(3));
    while (clock::now() < next) {}
}

}  // namespace app

namespace {

// the virtual-key code keys::kKeys names a key by
uint32_t Vk(SDL_Scancode sc) {
    if (sc >= SDL_SCANCODE_A && sc <= SDL_SCANCODE_Z) return 'A' + (sc - SDL_SCANCODE_A);
    if (sc >= SDL_SCANCODE_1 && sc <= SDL_SCANCODE_9) return '1' + (sc - SDL_SCANCODE_1);
    if (sc >= SDL_SCANCODE_F1 && sc <= SDL_SCANCODE_F12) return 0x70 + (sc - SDL_SCANCODE_F1);
    if (sc >= SDL_SCANCODE_KP_1 && sc <= SDL_SCANCODE_KP_9) return 0x61 + (sc - SDL_SCANCODE_KP_1);
    switch (sc) {
        case SDL_SCANCODE_0: return '0';
        case SDL_SCANCODE_SPACE: return 0x20;
        case SDL_SCANCODE_RETURN: return 0x0D;
        case SDL_SCANCODE_ESCAPE: return 0x1B;
        case SDL_SCANCODE_TAB: return 0x09;
        case SDL_SCANCODE_BACKSPACE: return 0x08;
        case SDL_SCANCODE_CAPSLOCK: return 0x14;
        case SDL_SCANCODE_LSHIFT: return 0xA0;
        case SDL_SCANCODE_RSHIFT: return 0xA1;
        case SDL_SCANCODE_LCTRL: return 0xA2;
        case SDL_SCANCODE_RCTRL: return 0xA3;
        case SDL_SCANCODE_LALT: return 0xA4;
        case SDL_SCANCODE_RALT: return 0xA5;
        case SDL_SCANCODE_UP: return 0x26;
        case SDL_SCANCODE_DOWN: return 0x28;
        case SDL_SCANCODE_LEFT: return 0x25;
        case SDL_SCANCODE_RIGHT: return 0x27;
        case SDL_SCANCODE_INSERT: return 0x2D;
        case SDL_SCANCODE_DELETE: return 0x2E;
        case SDL_SCANCODE_HOME: return 0x24;
        case SDL_SCANCODE_END: return 0x23;
        case SDL_SCANCODE_PAGEUP: return 0x21;
        case SDL_SCANCODE_PAGEDOWN: return 0x22;
        case SDL_SCANCODE_KP_0: return 0x60;
        case SDL_SCANCODE_KP_MULTIPLY: return 0x6A;
        case SDL_SCANCODE_KP_PLUS: return 0x6B;
        case SDL_SCANCODE_KP_MINUS: return 0x6D;
        case SDL_SCANCODE_KP_PERIOD: return 0x6E;
        case SDL_SCANCODE_KP_DIVIDE: return 0x6F;
        case SDL_SCANCODE_MINUS: return 0xBD;
        case SDL_SCANCODE_EQUALS: return 0xBB;
        case SDL_SCANCODE_COMMA: return 0xBC;
        case SDL_SCANCODE_PERIOD: return 0xBE;
        case SDL_SCANCODE_SLASH: return 0xBF;
        case SDL_SCANCODE_SEMICOLON: return 0xBA;
        case SDL_SCANCODE_APOSTROPHE: return 0xDE;
        case SDL_SCANCODE_GRAVE: return 0xC0;
        // the port's own hotkeys: no key of the game's, but the menu names them when it refuses one (keys::kHotkeys)
        case SDL_SCANCODE_LEFTBRACKET: return 0xDB;
        case SDL_SCANCODE_BACKSLASH: return 0xDC;
        case SDL_SCANCODE_RIGHTBRACKET: return 0xDD;
        default: return 256;  // none
    }
}

uint32_t MouseVk(uint8_t button) {
    switch (button) {
        case SDL_BUTTON_LEFT: return 0x01;
        case SDL_BUTTON_RIGHT: return 0x02;
        case SDL_BUTTON_MIDDLE: return 0x04;
        case SDL_BUTTON_X1: return 0x05;
        case SDL_BUTTON_X2: return 0x06;
        default: return 256;
    }
}

// F6 or the menu. The environment carries it over the level restarts; the setting is changed so that the menu shows the same,
// and only the menu's closing saves it.
void SetHighFrameRate(bool high) {
    app::g_high_frame_rate = high;
    setenv("BUFFY_HIGH_FRAME_RATE", high ? "1" : "0", 1);
    for (const cfg::Desc& d : app::SettingsList())
        if (d.flag == &app::Get().high_frame_rate) *d.flag = high;
    LOGR("frame rate: %d", high ? 120 : 60);
}

// the menu changed widescreen: the window takes the picture's new shape at the same height, in the same place. Full screen
// stays as it is, with bars or without.
void FitWindowToShape(bool wide) {
    if (SDL_GetWindowFlags(app::g_window) & SDL_WINDOW_FULLSCREEN) return;
    int x = 0, y = 0, w = 0, h = 0;
    SDL_GetWindowPosition(app::g_window, &x, &y);
    SDL_GetWindowSize(app::g_window, &w, &h);
    const int width = wide ? h * 16 / 9 : h * 4 / 3;
    SDL_SetWindowSize(app::g_window, width, h);
    SDL_SetWindowPosition(app::g_window, x + (w - width) / 2, y);
}

// XBE_TOUCH_FORCE=1: the on-screen touch controls show on a Mac, with the left mouse button as one finger, to try them in a window. The mouse then reaches
// the game as nothing, as a touch does with the controls on.
bool g_touch_force = false;
constexpr int64_t kMouseFinger = 0x4D4F5553;  // an id no touch screen gives
bool g_mouse_finger_down = false;

// the window lost the focus, or the Android app is going to the background: no finger stays down on the controls or on the menu (the thread that
// pumps events reads this at its next event; the controls' own fingers are let go at once by whoever sets it)
std::atomic<bool> g_let_go_fingers{false};

// a stick or trigger pushed this far counts as a controller used: [input] stick_deadzone when the player set it larger, else a quarter of the travel
bool PadMoved(const SDL_GamepadAxisEvent& a) {
    const int dead = std::max(8000, int(app::Get().stick_deadzone) * 328);
    return std::abs(int(a.value)) > dead;
}

// each turn of the loop: what the menu and the settings say to the touch controls, and what they ask of the host
void TouchTick() {
    touchhost::Sync();  // [touch] changed in the menu
    // the menu button first, so that a menu it opens is known to the controls in this same turn
    if (touchhost::TakeMenuRequest()) app::OverlayToggle();
    touchhost::SetMenuOpen(app::OverlayOpen());
#ifdef __ANDROID__
    // with the controls on, a tap is never a mouse click (Mouse1 is A and Mouse2 is Y in the keys' defaults); the menu takes the finger itself (host::UiEvent)
    static int taps = -1;
    const int want = touchhost::Active() ? 0 : 1;
    if (want != taps) {
        taps = want;
        SDL_SetHint(SDL_HINT_TOUCH_MOUSE_EVENTS, want ? "1" : "0");
        SDL_SetHint(SDL_HINT_PEN_MOUSE_EVENTS, want ? "1" : "0");  // a pen's touch is no mouse click either
        if (!want) {
            // a tap that began as a mouse click never gets its release (SDL sends it only while taps are mouse clicks): let go of what it held
            for (uint32_t vk : {0x01u, 0x02u, 0x04u, 0x05u, 0x06u}) keys::Held(vk, false);
            SDL_Event up{};
            up.type = SDL_EVENT_MOUSE_BUTTON_UP;
            up.button.windowID = SDL_GetWindowID(app::g_window);
            up.button.button = SDL_BUTTON_LEFT;
            SDL_GetMouseState(&up.button.x, &up.button.y);
            host::UiEvent(up);
        }
        LOGR("touch: the screen's taps are %s", want ? "mouse clicks" : "the on-screen controls' (no mouse clicks)");
    }
#endif
}

void Event(const SDL_Event& e, bool& redraw) {
    if (g_let_go_fingers.exchange(false)) host::UiReleasePointer();
    // Android's Back gesture or button is the menu's Back while the menu is up (even while it waits for a key: the key it would bind is no key); closed, it is
    // handled as it was before the touch controls (nothing)
    if (e.type == SDL_EVENT_KEY_DOWN && e.key.scancode == SDL_SCANCODE_AC_BACK && !e.key.repeat && app::OverlayEscape()) return;
    // while the menu waits for a key to bind, it takes the press alone: not ImGui, not a hotkey (F6 and the rest are refused there
    // by name), not the game. Held still follows, so a key down as the menu closes is kept from the game.
    if (e.type == SDL_EVENT_KEY_DOWN && app::KeyCaptureDown(Vk(e.key.scancode), e.key.repeat)) {
        if (!e.key.repeat) keys::Held(Vk(e.key.scancode), true);
        return;
    }
    if (e.type == SDL_EVENT_MOUSE_BUTTON_DOWN && app::KeyCaptureDown(MouseVk(e.button.button), false)) {
        keys::Held(MouseVk(e.button.button), true);
        return;
    }
    host::UiEvent(e);
    switch (e.type) {
        case SDL_EVENT_QUIT:
            kernel::Shutdown(0);
            break;
        case SDL_EVENT_KEY_DOWN:
            if (e.key.repeat) break;
            if (e.key.scancode == SDL_SCANCODE_F6) {
                if (app::Supports("high_frame_rate")) SetHighFrameRate(!app::g_high_frame_rate);  // a game not made ready for 120 has no F6
                break;
            }
            if (e.key.scancode == SDL_SCANCODE_F7) {
                // for this session, as F6
                host::FpsOverlayShow(app::MetalLayer(), !host::FpsOverlayShown());
                setenv("BUFFY_FPS_OVERLAY", host::FpsOverlayShown() ? "1" : "0", 1);
                LOGR("frame rate overlay: %s", host::FpsOverlayShown() ? "on" : "off");
                break;
            }
            if (e.key.scancode == SDL_SCANCODE_F10) {
                app::OverlayToggle();
                break;
            }
            if (e.key.scancode == SDL_SCANCODE_BACKSLASH) {
                gpu::g_screenshot = true;
                break;
            }
            // F8: texture packs off and on, to compare (Windows's F7 pair isn't here: F7 is the frame rate on a Mac)
            if (e.key.scancode == SDL_SCANCODE_F8) {
                gpu::g_pack_off = !gpu::g_pack_off;
                LOGR("texture packs %s (F8)", gpu::g_pack_off ? "off" : "on");
                break;
            }
            // ': contact shading off and on, to compare (\ is the screenshot)
            if (e.key.scancode == SDL_SCANCODE_APOSTROPHE && app::Get().ambient_occlusion) {
                gpu::g_ao_off = !gpu::g_ao_off;
                LOGR("contact shading %s (')", gpu::g_ao_off ? "off" : "on");
                break;
            }
            // ]: the next colour look; [: sharpening off and on, to compare
            if (e.key.scancode == SDL_SCANCODE_RIGHTBRACKET) {
                static const char* const kNames[] = {"original", "film", "vivid", "dark fantasy"};
                const uint32_t n = (gpu::g_colour_look + 1) % gpu::kColourLooks;
                gpu::g_colour_look = n;
                LOGR("colour look %s (])", kNames[n]);
                break;
            }
            if (e.key.scancode == SDL_SCANCODE_LEFTBRACKET && app::Get().sharpening) {
                gpu::g_sharpen_off = !gpu::g_sharpen_off;
                LOGR("sharpening %s ([)", gpu::g_sharpen_off ? "off" : "on");
                break;
            }
            // before the menu sees it: closing keeps keys that are down from the game until they're let go
            keys::Held(Vk(e.key.scancode), true);
            if (e.key.scancode == SDL_SCANCODE_ESCAPE && app::OverlayEscape()) break;
            keys::Latch(Vk(e.key.scancode));
            break;
        case SDL_EVENT_KEY_UP:
            keys::Held(Vk(e.key.scancode), false);
            break;
        case SDL_EVENT_MOUSE_BUTTON_DOWN:
            if (g_touch_force) {  // the left button is a finger, the others nothing: no click reaches the game
                if (e.button.button == SDL_BUTTON_LEFT) {
                    g_mouse_finger_down = true;
                    const float k = SDL_GetWindowPixelDensity(app::g_window);
                    touchhost::Finger(kMouseFinger, touch::Phase::Down, e.button.x * k, e.button.y * k);
                }
                break;
            }
            keys::Held(MouseVk(e.button.button), true);
            keys::Latch(MouseVk(e.button.button));
            break;
        case SDL_EVENT_MOUSE_BUTTON_UP:
            if (g_touch_force) {
                if (e.button.button == SDL_BUTTON_LEFT && g_mouse_finger_down) {
                    g_mouse_finger_down = false;
                    const float k = SDL_GetWindowPixelDensity(app::g_window);
                    touchhost::Finger(kMouseFinger, touch::Phase::Up, e.button.x * k, e.button.y * k);
                }
                break;
            }
            keys::Held(MouseVk(e.button.button), false);
            break;
        case SDL_EVENT_MOUSE_MOTION:
        {
            if (g_touch_force) {
                if (g_mouse_finger_down) {
                    const float k = SDL_GetWindowPixelDensity(app::g_window);
                    touchhost::Finger(kMouseFinger, touch::Phase::Move, e.motion.x * k, e.motion.y * k);
                }
                break;
            }
            // SDL gives fractions of a count: kept for the next event, or a slow trackpad reads as no movement at all
            static float rest_x = 0, rest_y = 0;
            rest_x += e.motion.xrel;
            rest_y += e.motion.yrel;
            int32_t dx = int32_t(rest_x), dy = int32_t(rest_y);
            rest_x -= float(dx);
            rest_y -= float(dy);
            keys::MouseMoved(dx, dy);
            break;
        }
        case SDL_EVENT_MOUSE_WHEEL:
            keys::Wheel(e.wheel.integer_y);
            break;
        case SDL_EVENT_WINDOW_MOUSE_ENTER:
            keys::PointerOver(true);
            break;
        case SDL_EVENT_WINDOW_MOUSE_LEAVE:
            keys::PointerOver(false);
            break;
        case SDL_EVENT_FINGER_DOWN:
        case SDL_EVENT_FINGER_MOTION:
        case SDL_EVENT_FINGER_UP:
        case SDL_EVENT_FINGER_CANCELED: {
            if (!host::DirectTouch(e.tfinger.touchID)) break;
            const touch::Phase phase = e.type == SDL_EVENT_FINGER_DOWN ? touch::Phase::Down : e.type == SDL_EVENT_FINGER_MOTION ? touch::Phase::Move : touch::Phase::Up;
            // a finger that was taken away lifts where no button is, so that it presses nothing
            const bool cancelled = e.type == SDL_EVENT_FINGER_CANCELED;
            touchhost::Finger(int64_t(e.tfinger.fingerID), phase, cancelled ? -1e9f : e.tfinger.x * float(app::g_pixel_width.load()),
                              cancelled ? -1e9f : e.tfinger.y * float(app::g_pixel_height.load()));
            break;
        }
        case SDL_EVENT_GAMEPAD_BUTTON_DOWN:
            touchhost::PadUsed();  // a controller is in use: the on-screen controls go until the screen is touched
            break;
        case SDL_EVENT_GAMEPAD_AXIS_MOTION:
            if (PadMoved(e.gaxis)) touchhost::PadUsed();
            break;
        case SDL_EVENT_WINDOW_FOCUS_GAINED:
            app::SetFocus(true);
            break;
        case SDL_EVENT_WINDOW_FOCUS_LOST:
            app::SetFocus(false);
            touchhost::ReleaseAll();  // (the menu's finger is let go by UiEvent)
            break;
        case SDL_EVENT_WINDOW_ENTER_FULLSCREEN:
        case SDL_EVENT_WINDOW_LEAVE_FULLSCREEN:
            setenv(app::kFullScreenEnv, e.type == SDL_EVENT_WINDOW_ENTER_FULLSCREEN ? "1" : "0", 1);
            app::NoteFullScreen();
            break;
        case SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED:
            app::g_pixel_width = uint32_t(e.window.data1);
            app::g_pixel_height = uint32_t(e.window.data2);
            touchhost::SetScreen(float(e.window.data1), float(e.window.data2));
            app::NoteFullScreen();
            redraw = true;
            break;
        case SDL_EVENT_WINDOW_RESIZED:
        case SDL_EVENT_WINDOW_MOVED:
            app::KeepPlace();
            redraw = true;
            break;
        case SDL_EVENT_WINDOW_EXPOSED:
            redraw = true;
            break;
        case SDL_EVENT_GAMEPAD_ADDED:
            input::PadEvent(true, e.gdevice.which);
            touchhost::PadUsed();  // a controller is there (also one built into the device, and those plugged in at the start): the controls wait for a touch
            break;
        case SDL_EVENT_GAMEPAD_REMOVED:
            input::PadEvent(false, e.gdevice.which);
            break;
        default:
            break;
    }
}

// The disc image the player chose (in an app, or with a data folder named): only a path that FindGame has accepted is kept, so a
// wrong choice is asked about again next time instead of failing at every start. The file is also how a level restart finds it, as
// the arguments it carries over are the ones the app started with. <data>/disc_image.txt, as on Windows.
std::filesystem::path KeptGameFile() { return app::DataDir() / "disc_image.txt"; }

std::filesystem::path ReadKeptGame() {
    std::string path;
    std::ifstream f(KeptGameFile());
    std::getline(f, path);
    return path;
}

// the kept path no longer works (moved, deleted, another release): it is asked about again
void ForgetKeptGame() {
    std::error_code ec;
    std::filesystem::remove(KeptGameFile(), ec);
}

void KeepGame(const std::filesystem::path& path) {
    std::ofstream f(KeptGameFile());
    f << path.string() << '\n';
    if (!f) LOGW("disc image: could not write %s", KeptGameFile().string().c_str());
}

// asks the player, empty if they cancel. SDL calls back from its panel on this thread, or after it, as events are taken.
std::filesystem::path PickGame() {
    struct Pick {
        std::atomic<bool> done{false};
        std::string path;
    };
    static Pick pick;
    pick.path.clear();  // (Android asks again after a refused choice: the last one's answer is not this one's)
    pick.done = false;
#ifdef __ANDROID__
    // The picker lists the files whose type the provider reports as the filter's, and for an .iso that is often application/octet-stream (or one that
    // the extension doesn't map to): "iso" would grey the player's file out. Any file can be chosen, and FindGameFrom refuses what is no disc image.
    static const SDL_DialogFileFilter filter{"Xbox disc image", "*"};
#else
    static const SDL_DialogFileFilter filter{"Xbox disc image", "iso"};
#endif
    SDL_PropertiesID props = SDL_CreateProperties();
    SDL_SetPointerProperty(props, SDL_PROP_FILE_DIALOG_FILTERS_POINTER, const_cast<SDL_DialogFileFilter*>(&filter));
    SDL_SetNumberProperty(props, SDL_PROP_FILE_DIALOG_NFILTERS_NUMBER, 1);
    static const std::string prompt = "Choose your " + std::filesystem::path(app::kGame.title).string() + " disc image";
    SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_TITLE_STRING, prompt.c_str());
    SDL_SetStringProperty(props, SDL_PROP_FILE_DIALOG_ACCEPT_STRING, "Play");
    SDL_ShowFileDialogWithProperties(
        SDL_FILEDIALOG_OPENFILE,
        [](void*, const char* const* files, int) {
            if (files && files[0]) pick.path = files[0];
            else if (!files) LOGW("disc image: the file panel failed: %s", SDL_GetError());
            pick.done = true;
        },
        nullptr, props);
    SDL_DestroyProperties(props);
    while (!pick.done) {
        SDL_Event e;
        if (SDL_WaitEventTimeout(&e, 50) && e.type == SDL_EVENT_QUIT) break;
    }
    return pick.path;
}

#ifdef __ANDROID__
// A disc image the player chose in the system's file picker is a content:// URI, which the app reads in place (the file is 7.8 GB, never copied): the
// activity (GameBase.openDisc) opens it through the content resolver, under the permission it took when the file was chosen and keeps (every level
// load is a new process, and so is the next launch), and gives the descriptor, which this one checks can be read at a position. That is what a file
// in a cloud drive can't be (a pipe, or no size): it is refused with a plain message, and the player is asked again. app::g_open_picked_file.
int OpenPickedDisc(const std::string& uri, std::wstring& problem) {
    problem = L"That file can't be read from where it is. Put the disc image on this device's storage (not a cloud drive) and choose it again.";
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) {
        LOGE("disc image: no Java activity to open %s with", uri.c_str());
        return -1;
    }
    // the class is the activity's own (a native thread's FindClass doesn't see the app's classes)
    jclass cls = env->GetObjectClass(activity);
    jmethodID open = env->GetMethodID(cls, "openDisc", "(Ljava/lang/String;)I");
    jint fd = -1;
    if (open) {
        jstring text = env->NewStringUTF(uri.c_str());  // (a URI is ASCII: its other characters are %-escaped)
        fd = env->CallIntMethod(activity, open, text);
        env->DeleteLocalRef(text);
    } else {
        LOGE("disc image: the activity has no openDisc method");
    }
    if (env->ExceptionCheck()) {
        LOGE("disc image: openDisc threw a Java exception");
        env->ExceptionDescribe();  // to logcat
        env->ExceptionClear();
        fd = -1;
    }
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
    if (fd < 0) {
        LOGW("disc image: %s could not be opened (the Hellmouth lines of logcat before this say why)", uri.c_str());
        return -1;
    }
    const off_t size = lseek(fd, 0, SEEK_END);
    if (size <= 0) {
        LOGW("disc image: %s cannot be read at a position (size %lld, errno %d): not a file on this device", uri.c_str(), static_cast<long long>(size), errno);
        close(fd);
        return -1;
    }
    fcntl(fd, F_SETFD, FD_CLOEXEC);  // the first start's compilers are this process's children: they don't need the disc
    LOGR("disc image: %s, %lld bytes, read where it is", uri.c_str(), static_cast<long long>(size));
    return fd;
}

// A picked file that won't be used gives its permission back (GameBase.forgetDisc): an app may keep only so many (128), and a refused or stale one
// would stay in the list for good.
void ReleasePickedDisc(const std::string& uri) {
    if (!app::IsPickedUri(uri)) return;
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID forget = env->GetMethodID(cls, "forgetDisc", "(Ljava/lang/String;)V")) {
        jstring text = env->NewStringUTF(uri.c_str());
        if (text) {
            env->CallVoidMethod(activity, forget, text);
            env->DeleteLocalRef(text);
        } else {
            env->ExceptionClear();  // (NewStringUTF returns null, with an OutOfMemoryError pending, when it can't make the string)
        }
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
}

// The file the player picked is checked and kept: the permissions of every other file an earlier pick gave are given back (GameBase.forgetOtherDiscs).
// The same file can come back under another URI (raw: or msf:), so old grants would otherwise pile up toward the 128 an app may keep.
void KeepOnlyPickedDisc(const std::string& uri) {
    if (!app::IsPickedUri(uri)) return;
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) return;
    jclass cls = env->GetObjectClass(activity);
    if (jmethodID others = env->GetMethodID(cls, "forgetOtherDiscs", "(Ljava/lang/String;)V")) {
        jstring text = env->NewStringUTF(uri.c_str());
        if (text) {
            env->CallVoidMethod(activity, others, text);
            env->DeleteLocalRef(text);
        } else {
            env->ExceptionClear();  // (null, with an OutOfMemoryError pending: nothing is released)
        }
    } else {
        env->ExceptionClear();  // (GetMethodID leaves a NoSuchMethodError pending)
        LOGW("disc image: the activity has no forgetOtherDiscs method");
    }
    if (env->ExceptionCheck()) env->ExceptionClear();
    env->DeleteLocalRef(cls);
    env->DeleteLocalRef(activity);
}

// The picker closed with no file (on a handheld, B is Back): the game can't start without the disc, so the player is asked whether to choose it
// or to quit, rather than the app vanishing. True: show the picker again.
bool AskChooseAgain() {
    static const std::string title = std::filesystem::path(app::kGame.short_title).string();
    static const std::string text = "To play, choose your " + std::filesystem::path(app::kGame.title).string() +
                                    " disc image (an .iso file on this device). It is read where it is, never copied.";
    const SDL_MessageBoxButtonData buttons[] = {
        {SDL_MESSAGEBOX_BUTTON_ESCAPEKEY_DEFAULT, 0, "Quit"},
        {SDL_MESSAGEBOX_BUTTON_RETURNKEY_DEFAULT, 1, "Choose the disc image"},
    };
    const SDL_MessageBoxData box{SDL_MESSAGEBOX_INFORMATION, nullptr, title.c_str(), text.c_str(), 2, buttons, nullptr};
    int pressed = 0;
    if (!SDL_ShowMessageBox(&box, &pressed)) return false;
    LOGR("disc image: no file chosen, the player %s", pressed == 1 ? "chooses again" : "quits");
    return pressed == 1;
}

// the player is told why the file they chose can't be used (a message box: the activity is in front, no window of the game's yet)
void RefuseChoice(const std::wstring& problem) {
    static const std::string title = std::filesystem::path(app::kGame.short_title).string();
    const std::string text = std::filesystem::path(problem).string();
    LOGW("disc image: refused, the player is told: %s", text.c_str());
    SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, title.c_str(), text.c_str(), nullptr);
}
#endif

// The game for a start: --game; else, in an app or with a data folder named, the disc image kept from the last start, else the player is
// asked with a file panel; else (a bare executable on its own) it is not there. Where nobody can be asked (--no-dialogs, --prepare, a level
// restart) a game that is not found ends the run (kExitNoGame). False when the player cancels the panel; a game that FindGame refuses
// ends the run there (kExitNoGame, kExitWrongRelease). On Android the file panel is the system's picker, and a start asks with it all the same
// (Args sets no_dialogs there, for the message boxes a failure would show): what is kept is the URI it gives, and a choice that can't be used is told
// and asked again, not the end of the run.
bool ChooseDisc(app::GameFiles& game) {
    using namespace app;
#ifdef __ANDROID__
    const bool ask = !Args().prepare && !Args().relaunched;
#else
    const bool ask = !Args().no_dialogs && !Args().prepare && !Args().relaunched;
#endif
    const bool keep_game = Args().game.empty() && (InApp() || !Args().data.empty());
    if (keep_game) {
        // the kept path is forgotten only when the game is not found there (as on Windows, game_choice.cpp): a start that ends for another
        // reason first (a failed build) leaves it for the next one
        if (std::filesystem::path kept = ReadKeptGame(); !kept.empty()) {
            GameSearch search;
            if (FindGameFrom(kept, game, search)) {
                LOGR("Game: %s, as chosen before", kept.string().c_str());
                g_args.game = kept;
                return true;
            }
            LOGW("disc image: %s no longer works: %ls", kept.string().c_str(), search.problem.c_str());
            ForgetKeptGame();
#ifdef __ANDROID__
            if (ask) ReleasePickedDisc(kept.string());  // the player chooses again now (a level's restart keeps it: it fails, and the next start asks)
#endif
            if (!ask) Fail(search.code ? search.code : kExitNoGame, search.problem.empty() ? std::wstring(kGame.missing) : search.problem);
        }
#ifdef __ANDROID__
        while (ask) {
            LOGR("disc image: asking the player, with the system's file picker");
            std::filesystem::path chosen = PickGame();
            if (chosen.empty()) {
                if (AskChooseAgain()) continue;
                break;
            }
            LOGR("disc image: chosen %s", chosen.string().c_str());
            GameSearch search;
            if (FindGameFrom(chosen, game, search)) {
                g_args.game = chosen;
                KeepGame(chosen);
                KeepOnlyPickedDisc(chosen.string());
                LOGR("Game: %s, kept for the next start", chosen.string().c_str());
                return true;
            }
            ReleasePickedDisc(chosen.string());
            RefuseChoice(search.problem.empty() ? std::wstring(kGame.missing) : search.problem);
        }
#else
        if (ask) g_args.game = PickGame();
#endif
        if (g_args.game.empty() && ask) {
            LOGR("Exit: no disc image chosen");
            logx::Flush();
            return false;
        }
    }
    if (Args().game.empty()) Fail(kExitNoGame, kGame.missing);
    if (!FindGame(game)) Fail(kExitNoGame, kGame.missing);  // (FindGame has ended the run for every reason it has)
    if (keep_game) KeepGame(Args().game);
    return true;
}

// the log's name: one a session, a level restart carries on its predecessor's
std::string LogName() {
    std::string log = app::kGame.log;
    if (app::Instance() > 1) log += "-" + std::to_string(app::Instance());
    if (!app::Args().log.empty()) log = app::Args().log.stem().string();
    return log;
}

// --print-paths: where the program is, reads and writes, one "name: path" a line; nothing is made and nothing started (a launcher's
// developer reads it, and tools/mac/sim_first_start_mac.sh checks the two layouts against it)
int PrintPaths() {
    using namespace app;
    auto line = [](const char* name, const std::filesystem::path& path) { std::printf("%s: %s\n", name, path.string().c_str()); };
    line("executable folder", ExeDir());
    line("app folder", AppFolder());
    line("data", DataDir());
    line("settings", SettingsFile());
    line("hard disk", SavesDir());
    line("logs", LogFolder());
    line("log", LogFolder() / (LogName() + (logx::kVerbose ? "_NNN.log" : ".log")));  // a debug build numbers its logs (logx::Init)
    line("achievements", ach::SavedFile());
    line("textures", TextureDir());
    line("screenshots", ScreenshotDir());
    line("shader cache", ShaderCacheDir());
    line("disc image", KeptGameFile());
#ifdef XBE_GAME_CODE_DLL
    gamebuild::Layout layout{AppFolder(), DataDir(), LogFolder()};
    layout.code = CodeDir();
    line("compiler", layout.Compiler());
    line("game code", GameCodePath());
    line("build work", layout.Work());
    line("build log", layout.Log());
    line("pictures", DataDir() / "achievements");
    if (kGame.menu_picture.file) line("icon", DataDir() / kGame.menu_picture.file);
    line("pictures marker", layout.PicturesMarker());
#else
    // (a build with the game's code in it makes no pictures at a first start: only a game that makes its picture from its XBE has one to name)
    if (kGame.picture_from_xbe_icon && kGame.menu_picture.file) line("icon", DataDir() / kGame.menu_picture.file);
#endif
    return kExitOk;
}

}  // namespace

namespace {

bool g_unmanaged = false;  // Keep found HELLMOUTH_SUPERVISED and no keeper behind it: the log says so, once it exists

// A start by RecompLauncher (RECOMPLAUNCHER=1, not one of the one-shot modes: app/supervisor_args.h) is run as the keeper's child
// (kernel/keeper.h), which is what RecompLauncher's Stop ends, however many processes the game has gone through by then: the code is the
// game's, this process only waits. The game's own process finds the keeper's pipes in the environment instead (Attach), and nothing here
// is done for it. A relaunched instance without a keeper, as one started by Launch Services is, has none either.
// Before anything else is set up: no SDL (so no window or Dock icon), no log of the game's, no settings. nullopt: this process is the game.
std::optional<int> Keep() {
#ifdef __ANDROID__
    return std::nullopt;  // no launcher's keeper on a phone: the game is the app's process
#else
    using namespace app;
    const bool marked = std::getenv(keeper::kEnv) != nullptr;
    if (keeper::Attach()) return std::nullopt;
    if (marked) {  // started as a keeper's game process, with nothing to attach to: it runs on its own, and says so
        g_unmanaged = true;
        static const char text[] = "keeper: the environment names no pipes of a keeper that are open here: running without one\n";
        (void)!write(2, text, sizeof text - 1);
    }
    if (std::getenv("XBE_RELAUNCHED")) return std::nullopt;
    const char* launcher = std::getenv("RECOMPLAUNCHER");
    int argc = ArgCount();
    char** argv = ArgValues();
    if (!ShouldSuperviseArgv(WidenArgv(argc, argv), launcher && std::strcmp(launcher, "1") == 0, marked)) return std::nullopt;
    char self[4096];
    uint32_t size = sizeof self;
    if (!SelfPath(self, &size)) return std::nullopt;
    // its own few lines, where the game keeps its logs (the game owns <log>.log; this is supervisor.log, as on Windows)
    std::error_code ec;
    const std::filesystem::path folder = LogFolder();
    std::filesystem::create_directories(folder, ec);
    const std::string name = Instance() > 1 ? "supervisor-" + std::to_string(Instance()) + ".log" : "supervisor.log";
    const std::string log = (folder / name).string();
    return keeper::Run(self, argv, Environment(), log.c_str());
#endif
}

#ifdef __ANDROID__
// SDL does not queue the app's lifecycle events: it calls the watchers with them, on the thread that pumps events (the one in main's loop) and
// as the activity is paused, before that thread blocks until the activity is resumed (SDL_HINT_ANDROID_BLOCK_ON_PAUSE, left at its default)
bool EventWatch(void*, SDL_Event* e) {
    switch (e->type) {
        case SDL_EVENT_WILL_ENTER_BACKGROUND:
            LOGR("android: the app goes to the background, the game waits");
            touchhost::ReleaseAll();  // this thread blocks until the app is back: a finger that is up by then must not stay down
            g_let_go_fingers = true;
            app::SetBackground(true);
            logx::Flush();  // the loop that flushes once a second is about to stop with the thread
            break;
        case SDL_EVENT_DID_ENTER_FOREGROUND:
            LOGR("android: the app is back in front");
            app::SetBackground(false);
            break;
        case SDL_EVENT_QUIT:
        case SDL_EVENT_TERMINATING:
            app::AppEnding();
            break;
        default:
            break;
    }
    return true;
}

// A level load on Android (kernel::Relaunch): a process can't exec itself here, so the activity of this process starts the other of the two
// (GameA in process :a, GameB in :b; GameBase.java) with this one's arguments and --relaunched as its Intent's extras, and this process
// ends. The next one is a fresh process: nothing of this one's environment goes with it, which is why the flag is an argument.
void RelaunchAndroid() {
    using namespace app;
    JNIEnv* env = static_cast<JNIEnv*>(SDL_GetAndroidJNIEnv());
    jobject activity = static_cast<jobject>(SDL_GetAndroidActivity());
    if (!env || !activity) {
        LOGE("relaunch: no Java activity to start the next instance from");
        return;
    }
    std::vector<std::string> args;
    bool flagged = false;
    for (int i = 1; i < ArgCount(); i++) {
        args.push_back(ArgValues()[i]);
        flagged = flagged || args.back() == "--relaunched";
    }
    if (!flagged) args.push_back("--relaunched");
    auto failed = [&](const char* what) {
        if (!env->ExceptionCheck()) return false;
        LOGE("relaunch: %s threw a Java exception", what);
        env->ExceptionDescribe();  // to logcat
        env->ExceptionClear();
        return true;
    };
    jclass string_class = env->FindClass("java/lang/String");
    jobjectArray array = env->NewObjectArray(jsize(args.size()), string_class, nullptr);
    for (size_t i = 0; i < args.size(); i++) env->SetObjectArrayElement(array, jsize(i), env->NewStringUTF(args[i].c_str()));
    // the class is the activity's own (a native thread's FindClass doesn't see the app's classes)
    jclass cls = env->GetObjectClass(activity);
    jmethodID relaunch = env->GetMethodID(cls, "relaunch", "([Ljava/lang/String;)V");
    if (failed("GetMethodID(relaunch)") || !relaunch) {
        LOGE("relaunch: the activity has no relaunch method");
        return;
    }
    LOGR("relaunch: the other activity starts with %zu arguments, this process ends", args.size());
    logx::Flush();
    env->CallVoidMethod(activity, relaunch, array);
    if (failed("relaunch")) return;
    // the old activity is finishing (the task is cleared): it gets a moment to pause and let go of the screen, then the process is gone
    std::this_thread::sleep_for(std::chrono::milliseconds(250));
    logx::Flush();
    std::_Exit(0);
}
#endif

}  // namespace

int main(int argc, char** argv) {
    using namespace app;
#ifdef __ANDROID__
    g_argc = argc;
    g_argv = argv;
    kernel::g_relaunch_host = RelaunchAndroid;
    app::g_open_picked_file = OpenPickedDisc;
#else
    (void)argc, (void)argv;
#endif
    if (const std::optional<int> kept = Keep()) return *kept;
    if (Args().version) {
        std::printf("%s\n", kGame.version);
        return kExitOk;
    }
#ifdef XBE_GAME_CODE_DLL
    if (g_check_game_code) return CheckGameCode();
#endif
    if (g_print_title_id) {  // for bundle.sh: the app's bundle ID is made from it
        std::printf("%08x\n", kGame.title_id);
        return kExitOk;
    }
    if (g_print_titles) {
        std::printf("%s\n%s\n", std::filesystem::path(kGame.title).string().c_str(), std::filesystem::path(kGame.short_title).string().c_str());
        return kExitOk;
    }
    if (Args().describe) {  // bundle.sh keeps this in the app for a launcher: only what this host acts on
        std::vector<cfg::Desc> list;
        for (const cfg::Desc& d : SettingsList())
            if (!LauncherFields(d).empty()) list.push_back(d);
        std::printf("%s", cfg::Describe(list, kGame.presets, LauncherFields).c_str());
        return kExitOk;
    }
    if (g_print_paths) return PrintPaths();
    // the data folder (--data, RECOMPLAUNCHER_DATA, the app's, else the executable's) holds what the game writes: made if it is not there
    std::error_code data_error;
    std::filesystem::create_directories(DataDir(), data_error);
    logx::Init(LogFolder().string(), LogName(), Args().relaunched);
    CloseLogOnCrash();
    if (g_unmanaged) LOGW("keeper: HELLMOUTH_SUPERVISED named no keeper's pipes: running without one");
    if (data_error) LOGE("data folder %s could not be made: %s", DataDir().string().c_str(), data_error.message().c_str());
    if (Args().prepare) {
        // a launcher's setup: the game's code built, nothing started, no settings read (a settings file that is wrong is no reason for it
        // to fail), no SDL and no window. Without the game's code in a dylib there is nothing to build: the game only has to be there.
        LOGR("%ls (%s), --prepare", kGame.title, IMAGE_XBE);
        GameFiles game;
        if (!ChooseDisc(game)) return kExitNoGame;
#ifdef XBE_GAME_CODE_DLL
        return PrepareOnly(game);
#else
        return kExitOk;
#endif
    }

    SDL_SetHint(SDL_HINT_APP_NAME, std::filesystem::path(kGame.title).string().c_str());
    // Full screen is a window over the whole screen, not a Space of its own: macOS's animation into a Space would play at
    // every level restart, as the new instance's window can't be in the old one's Space. Losing the focus to the next
    // instance mustn't minimize it either.
    SDL_SetHint(SDL_HINT_VIDEO_MAC_FULLSCREEN_SPACES, "0");
    SDL_SetHint(SDL_HINT_VIDEO_MINIMIZE_ON_FOCUS_LOSS, "0");
    if (!SDL_Init(SDL_INIT_VIDEO | SDL_INIT_AUDIO))
        Fail(kExitNoD3D12, L"The window couldn't be opened: " + std::filesystem::path(SDL_GetError()).wstring());
#ifdef __ANDROID__
    SDL_AddEventWatch(EventWatch, nullptr);
#endif
    int v = SDL_GetVersion();
    LOGR("SDL %d.%d.%d, %s", SDL_VERSIONNUM_MAJOR(v), SDL_VERSIONNUM_MINOR(v), SDL_VERSIONNUM_MICRO(v), SDL_GetCurrentVideoDriver());

    Load();
    const char* high_frame_rate = std::getenv("BUFFY_HIGH_FRAME_RATE");
    if (high_frame_rate && app::Supports("high_frame_rate")) SetHighFrameRate(high_frame_rate[0] == '1');
    else g_high_frame_rate = Get().high_frame_rate;
    ach::Start();
    if (kGame.init) kGame.init();
    GameFiles game;
    if (!ChooseDisc(game)) return kExitOk;
#ifdef XBE_GAME_CODE_DLL
    // the code is built from the player's disc at the first start (and again after an update), behind a progress window; --game-code names
    // a dylib of one's own (development) and builds nothing
    if (g_game_code.empty() && !PrepareGameCode(game)) return GameCodeBuildStopped() ? kExitOk : kExitNoGameCode;
    {
        std::wstring problem;
        int code = 0;
        if (!LoadGameCode(GameCodePath(), problem, code)) Fail(code, problem);
    }
#endif

    // the picture the menu and the Dock's icon use, from the XBE's own dashboard icon for a game that asks for it: before the window
    EnsureMenuPicture(game.xbe);

    std::string title = std::filesystem::path(kGame.title).string();
    if (Instance()) title += " [" + std::to_string(Instance()) + "]";
    Mode out = Output();
#ifdef __ANDROID__
    // the screen's whole: Vulkan alone (no EGL surface, which the renderer's would be refused as in use)
    const SDL_WindowFlags window_flags = SDL_WINDOW_VULKAN | SDL_WINDOW_FULLSCREEN | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#else
    const SDL_WindowFlags window_flags = SDL_WINDOW_RESIZABLE | SDL_WINDOW_METAL | SDL_WINDOW_HIGH_PIXEL_DENSITY;
#endif
    g_window = SDL_CreateWindow(title.c_str(), int(out.width), int(out.height), window_flags);
    if (!g_window) Fail(kExitNoD3D12, L"The window couldn't be opened: " + std::filesystem::path(SDL_GetError()).wstring());
#ifndef __ANDROID__
    SetAppIcon(g_window);
#endif
    const char* full_screen = std::getenv(kFullScreenEnv);
    if (full_screen) LOGR("window: full screen %s, as before the restart", full_screen[0] == '1' ? "on" : "off");
    // RecompLauncher's Big Picture mode (a controller, the couch) starts the game full screen whatever the setting says
    const char* launcher_mode = std::getenv("RECOMPLAUNCHER_MODE");
    const bool big_picture = launcher_mode && std::strcmp(launcher_mode, "bigpicture") == 0;
    if (!full_screen && big_picture) LOGR("window: full screen, as RecompLauncher is in Big Picture mode");
    ApplyNow(full_screen ? full_screen[0] == '1' : big_picture ? 1 : -1);
    int place[4] = {};
    if (const char* p = std::getenv(kPlaceEnv); p && std::sscanf(p, "%d %d %d %d", &place[0], &place[1], &place[2], &place[3]) == 4 &&
                                                place[2] > 0 && place[3] > 0) {
        // in full screen it's the place to come back to
        for (int i = 0; i < 4; i++) g_place[i] = place[i];
        if (!(SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN)) {
            SDL_SetWindowSize(g_window, place[2], place[3]);
            SDL_SetWindowPosition(g_window, place[0], place[1]);
        }
    }
    KeepPlace();
    host::TakeFullScreenControls(g_window, [] {
        const bool full = (SDL_GetWindowFlags(g_window) & SDL_WINDOW_FULLSCREEN) != 0;
        g_full_screen_until = 0;
        SDL_SetWindowFullscreen(g_window, !full);
    });
    const bool handover = StartHandover();
    if (handover) host::WindowSeen(g_window, false);
    SDL_ShowWindow(g_window);
    if (!handover) SDL_RaiseWindow(g_window);
    int pixel_w = 0, pixel_h = 0;
    SDL_GetWindowSizeInPixels(g_window, &pixel_w, &pixel_h);
    g_pixel_width = uint32_t(pixel_w);
    g_pixel_height = uint32_t(pixel_h);
    NoteFullScreen();
    LOGR("window: %dx%d, %dx%d pixels", int(out.width), int(out.height), pixel_w, pixel_h);
    // the on-screen touch controls: a phone's screen is a touch screen; a Mac's window shows them only for a test (XBE_TOUCH_FORCE=1)
    {
        const char* force = std::getenv("XBE_TOUCH_FORCE");
        g_touch_force = force && force[0] == '1';
#ifdef __ANDROID__
        const bool touch_screen = true;
#else
        const bool touch_screen = false;
#endif
        touchhost::SetDevice(touch_screen, g_touch_force);
        touchhost::SetScreen(float(pixel_w), float(pixel_h));
        TouchTick();  // taps are the controls' from here, not mouse clicks, before the game boots
        if (g_touch_force) LOGR("touch: the on-screen controls are forced on, the left mouse button is a finger (XBE_TOUCH_FORCE)");
    }
    // the Metal layer for Vulkan is made here as macOS wants it made on this thread. The picture from the CPU starts if
    // that renderer is the one chosen or Vulkan can't start, from the title's thread.
#ifndef __ANDROID__
    if (Get().renderer == 1)
        if (SDL_MetalView view = SDL_Metal_CreateView(g_window)) g_metal_layer = SDL_Metal_GetLayer(view);
#endif
    const char* fps_overlay = std::getenv("BUFFY_FPS_OVERLAY");
    if (fps_overlay ? fps_overlay[0] == '1' : Get().show_fps) host::FpsOverlayShow(g_metal_layer, true);
#ifdef __ANDROID__
    if (Get().renderer == 1) host::UiStart();  // the window's own surface is what the renderer draws on, there is no layer
#else
    if (g_metal_layer) host::UiStart();
#endif
    harness::g_show_start = [] {
        SDL_RunOnMainThread([](void*) { host::PreviewStart(g_window); }, nullptr, true);
    };

    input::Init();
    host::ScriptStart();
    if (kGame.window) kGame.window(g_window);
    ach::Connect();  // the game process only: not the keeper, --prepare or the first start's build, which return before here
    if (!kernel::Boot(std::move(game.xbe), IMAGE_XBE, game.dir.string(), SavesDir().string()))
        Fail(1, L"The game failed to start, see the log in the logs folder.");
#ifdef __ANDROID__
    LOGR("Game: booted from %s, the game is running", game.dir.string().c_str());
#endif

    // [display] show_fps: the counter in the corner, or in the window's title for the picture from the CPU, which has no
    // Metal layer to put it on. FPS_LOG in the environment logs them too.
    bool show_fps = Get().show_fps;
    bool widescreen = Get().widescreen;
    static const bool fps_log = std::getenv("FPS_LOG") != nullptr;
    uint64_t swaps = 0;
    uint64_t flushed = SDL_GetTicks();
    for (;;) {
        bool redraw = false;
        SDL_Event e;
        // a short wait: this is also what reads the controllers
        if (SDL_WaitEventTimeout(&e, 2)) {
            Event(e, redraw);
            while (SDL_PollEvent(&e)) Event(e, redraw);
        }
        host::ScriptTick();
        TouchTick();
        RetryFullScreen();
        if (g_handing && SDL_GetTicks() >= g_handover_until) {
            LOGW("handover: no frames yet, the window shows anyway");
            FinishHandover();
        }
        if (g_reveal.exchange(false)) Reveal();
        // the pointer is hidden over the game and shown with the menu, as WM_SETCURSOR does on Windows
        host::TakeKeys(g_window);
        host::HidePointer(g_window, !OverlayOpen());
        host::PreviewDraw(redraw);
        if (Get().show_fps != show_fps) {  // changed in the menu
            show_fps = Get().show_fps;
            host::FpsOverlayShow(g_metal_layer, show_fps);
            setenv("BUFFY_FPS_OVERLAY", show_fps ? "1" : "0", 1);
        }
        if (Get().high_frame_rate != g_high_frame_rate) SetHighFrameRate(Get().high_frame_rate);
        if (Get().widescreen != widescreen) {
            widescreen = Get().widescreen;
            FitWindowToShape(widescreen);
        }
        if (uint64_t now = SDL_GetTicks(); now - flushed >= 1000) {
            double fps = double(gpu::g_swaps.load() - swaps) * 1000.0 / double(now - flushed);
            swaps = gpu::g_swaps.load();
            flushed = now;
            if (Get().show_fps && !g_metal_layer) SDL_SetWindowTitle(g_window, (title + " (" + std::to_string(int(fps + 0.5)) + " fps)").c_str());
            host::FpsOverlayUpdate(fps);
            if (fps_log) LOGR("fps: %.1f", fps);
            logx::Flush();
        }
    }
}
