// headless host: <exe> <game folder> [--instance N], run from the folder that gets logs, hdd and cap
// the game folder may come from GAME_DIR instead
// With XBE_GAME_CODE_DLL the recompiled code is a shared library (Android's, sdk/harness/build_android.sh): --game-code <library> names it, and it is
// loaded before the image boots, as sdk/host/main.cpp's LoadGameCode does. With XBE_HARNESS_LIB this is the runtime's shared library (libmain.so) and
// the executable is a few lines that call xbe_harness_main, as the app's Java side runs the host from the same library.
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <string>
#include <thread>
#include <vector>

#include "app/app.h"
#include "app/menu_picture.h"
#ifdef XBE_GAME_CODE_DLL
#include "app/game_code_recipe.h"
#include "cpu/dispatch.h"
#endif
#include "kernel/disc.h"
#include "core/log.h"
#include "image_symbols.h"
#include "kernel/kernel.h"

#ifdef XBE_HARNESS_LIB
extern "C" __attribute__((visibility("default"))) int xbe_harness_main(int argc, char** argv) {
#else
int main(int argc, char** argv) {
#endif
    std::string game, game_code;
    for (int i = 1; i < argc; i++) {
        if (!std::strcmp(argv[i], "--instance") && i + 1 < argc) setenv("INSTANCE", argv[++i], 1);
        else if (!std::strcmp(argv[i], "--game-code") && i + 1 < argc) game_code = argv[++i];
        else game = argv[i];
    }
    // a relaunch into another image comes back without arguments
    if (game.empty() && std::getenv("GAME_DIR")) game = std::getenv("GAME_DIR");
    setenv("GAME_DIR", game.c_str(), 1);
    if (game.empty()) {
        std::fprintf(stderr, "usage: %s <game folder> [--instance N]\n", argv[0]);
        return 2;
    }
    logx::Init((app::ExeDir() / "logs").string(), app::kGame.log);
#ifdef XBE_GAME_CODE_DLL
    {
        if (game_code.empty()) {
            std::fprintf(stderr, "this build needs --game-code <library>\n");
            return 2;
        }
        const std::string stamp = gamecode::Stamp();
        const dispatch::LoadResult r = dispatch::Load(std::filesystem::absolute(game_code), stamp.c_str());
        if (r.status != dispatch::LoadStatus::Ok) {
            std::fprintf(stderr, "game code %s: status %d: %s (stamp it says \"%s\", wanted \"%s\")\n", game_code.c_str(), int(r.status), r.detail.c_str(),
                         r.dll_stamp, stamp.c_str());
            return 7;
        }
        LOGR("Game code: %s", game_code.c_str());
    }
#endif
    app::Load();
    if (app::kGame.init) app::kGame.init();
    if (app::kGame.window) app::kGame.window(nullptr);
    std::string hdd = app::Instance() > 1 ? "hdd" + std::to_string(app::Instance()) : "hdd";
    std::vector<uint8_t> xbe;
    // a disc image (.iso): mounted as the D: drive, the xbe read from it, as the port does
    if (game.size() > 4 && (game.compare(game.size() - 4, 4, ".iso") == 0 || game.compare(game.size() - 4, 4, ".ISO") == 0)) {
        auto disc = std::make_unique<kernel::Disc>();
        std::string error;
        if (!disc->Open(game, error) || !disc->Load(IMAGE_XBE, xbe)) {
            std::fprintf(stderr, "%s: %s\n", game.c_str(), error.empty() ? "no " IMAGE_XBE : error.c_str());
            return 2;
        }
        LOGI("harness: disc image %s", game.c_str());
        kernel::MountDisc(std::move(disc));
        game = std::filesystem::path(game).parent_path().string();
    } else {
        std::ifstream f(game + "/" + IMAGE_XBE, std::ios::binary);
        xbe.assign(std::istreambuf_iterator<char>(f), {});
    }
    app::EnsureMenuPicture(xbe);  // as the window host does before its window: the menu picture from the XBE, when the game asks for it
    if (!kernel::Boot(std::move(xbe), IMAGE_XBE, game, (app::ExeDir() / hdd).string())) return 1;
    for (;;) {
        std::this_thread::sleep_for(std::chrono::seconds(1));
        logx::Flush();
    }
}
