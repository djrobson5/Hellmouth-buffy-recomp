// The game in assets: its files, or a disc image (.iso) with this executable's xbe on it. The xbe must be the one
// this executable was recompiled from; another release's would run its own data under this code.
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
#include <cwctype>
#include <cstdio>
#include <cstring>
#include <fstream>

#include "app/app.h"
#include "core/log.h"
#include "image_symbols.h"
#include "kernel/crypto.h"
#include "kernel/disc.h"
#include "xbe/image_hash.h"

extern const char kImageSha1[];  // the xbe recompiled into this executable, written by CMake

namespace app {

namespace {

namespace fs = std::filesystem;

// assets beside the exe or in any folder above it (the build output)
fs::path FindAssets() {
    auto dir = ExeDir();
    std::error_code ec;
    for (int i = 0; i < 6; i++) {
        if (fs::is_directory(dir / "assets", ec)) {
            // assets/redirect.txt: one line naming the folder that holds the game, so a dump elsewhere is used in place
            std::ifstream r(dir / "assets" / "redirect.txt");
            std::string line;
            if (r && std::getline(r, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == ' ')) line.pop_back();
                if (!line.empty() && fs::is_directory(fs::path(line), ec)) return fs::path(line);
            }
            return dir / "assets";
        }
        if (!dir.has_parent_path() || dir.parent_path() == dir) break;
        dir = dir.parent_path();
    }
    return {};
}

bool ReadHostFile(const fs::path& path, std::vector<uint8_t>& out) {
    std::ifstream f(path, std::ios::binary);
    if (!f) return false;
    out.assign(std::istreambuf_iterator<char>(f), {});
    return true;
}

// certificate +8 of an xbe's header: its title id, 0 if it is no xbe
uint32_t TitleId(const std::vector<uint8_t>& x) {
    auto u32 = [&](size_t at) {
        uint32_t v = 0;
        if (at + 4 <= x.size()) std::memcpy(&v, x.data() + at, 4);
        return v;
    };
    if (x.size() < 0x180 || std::memcmp(x.data(), "XBEH", 4)) return 0;
    uint32_t base = u32(0x104), cert = u32(0x118);
    return cert > base ? u32(size_t(cert - base) + 8) : 0;
}

// the certificate's version, region and date and the image's build date: what tells two releases of a title apart
std::string Edition(const std::vector<uint8_t>& x) {
    auto u32 = [&](size_t at) {
        uint32_t v = 0;
        if (at + 4 <= x.size()) std::memcpy(&v, x.data() + at, 4);
        return v;
    };
    if (x.size() < 0x180 || std::memcmp(x.data(), "XBEH", 4)) return "";
    uint32_t base = u32(0x104), cert = u32(0x118);
    if (cert <= base) return "";
    size_t c = cert - base;
    char b[96];
    std::snprintf(b, sizeof b, "version %u, region %X, disc %u, built %08X, certified %08X", u32(c + 0xAC), u32(c + 0xA0),
                  u32(c + 0xA8), u32(0x114), u32(c + 4));
    return b;
}

std::wstring Wide(const std::string& s) { return std::wstring(s.begin(), s.end()); }

}  // namespace

OpenPickedFile g_open_picked_file = nullptr;

bool IsPickedUri(const fs::path& given) { return given.string().rfind("content://", 0) == 0; }

std::string Sha1(const std::vector<uint8_t>& data) {
    alignas(8) uint8_t ctx[128];
    uint8_t digest[20];
    crypto::ShaInit(ctx);
    crypto::ShaUpdate(ctx, data.data(), data.size());
    crypto::ShaFinal(ctx, digest);
    std::string hex;
    for (uint8_t b : digest) {
        hex += "0123456789abcdef"[b >> 4];
        hex += "0123456789abcdef"[b & 15];
    }
    return hex;
}

// the game where --game says (a folder with the xbe, or a disc image), else in assets
bool FindGame(GameFiles& game) {
    GameSearch search;
    if (FindGameFrom(Args().game, game, search)) return true;
    // the other release, which a player may start anyway on a build that carries its code, is asked about inside
    if (search.code) Fail(search.code, search.problem);
    return false;
}

// FindGame for one place (a folder, an image, or assets when given is empty): the same search, but a game that is not there is
// told in search and not made the end of the run, so that a caller can go on to another place
bool FindGameFrom(const fs::path& given, GameFiles& game, GameSearch& search) {
    std::error_code ec;
    fs::path folder;
    std::vector<fs::path> isos;
    auto refuse = [&](int code, const std::wstring& text) {
        search.code = code;
        search.problem = text;
        return false;
    };
    const bool picked = IsPickedUri(given);
    if (picked) {
        isos.push_back(given);  // not a path: opened through the host (g_open_picked_file) below
    } else if (!given.empty()) {
        if (fs::is_directory(given, ec)) folder = given;
        else if (fs::is_regular_file(given, ec)) isos.push_back(given);
        else return refuse(kExitNoGame, L"The game files couldn't be found: " + given.wstring() + L" does not exist.");
    } else {
        folder = FindAssets();
    }
    if (!folder.empty())
        for (auto& e : fs::directory_iterator(folder, ec)) {
            std::wstring ext = e.path().extension().wstring();
            std::transform(ext.begin(), ext.end(), ext.begin(), [](wchar_t c) { return wchar_t(std::towlower(c)); });
            if (ext == L".iso" && e.is_regular_file(ec)) isos.push_back(e.path());
        }
    std::sort(isos.begin(), isos.end());

    // the first copy with this xbe wins, the extracted files before any image; another release is kept to offer
    GameFiles other;
    std::unique_ptr<kernel::Disc> other_disc;
    fs::path other_name, foreign;  // another release of this game; another game altogether
    auto consider = [&](const fs::path& name, std::vector<uint8_t> xbe, std::unique_ptr<kernel::Disc> disc) {
        std::string sha = Sha1(xbe);
        bool match = sha == kImageSha1;
        uint32_t tid = TitleId(xbe);
        bool same_title = !kGame.title_id || tid == kGame.title_id;
        // another copy whose file differs from this build's only outside the code and data (the certificate or
        // signature: another printing, dump or resigning) runs the same
        // (IMAGE_SECTIONS_HASH, image_symbols.h: the executable's own, whether the code is in it or in a DLL)
        bool same_code = !match && same_title && IMAGE_SECTIONS_HASH && xbe::SectionsHash(xbe) == IMAGE_SECTIONS_HASH;
        if (same_code) {
            LOGR("Game: %s in %s: the same code and data as this build's, another certificate", IMAGE_XBE,
                 name.string().c_str());
            match = true;
        }
        LOGR("Game: %s in %s, title %08X, sha1 %s%s", IMAGE_XBE, name.string().c_str(), tid, sha.c_str(),
             match ? "" : same_title ? ", another release" : ", another game");
        LOGR("Game: %s", Edition(xbe).c_str());
        // (a picked file's parent is no folder: D: is the Disc, and the game's folder is a real one, the data folder)
        fs::path dir = IsPickedUri(name) ? DataDir() : fs::is_directory(name, ec) ? name : name.parent_path();
        if (match) {
            game = {dir, std::move(xbe)};
            kernel::MountDisc(std::move(disc));
            return true;
        }
        if (!same_title) {
            if (foreign.empty()) foreign = name;
        } else if (other_name.empty()) {
            other = {dir, std::move(xbe)};
            other_disc = std::move(disc);
            other_name = name;
        }
        return false;
    };

    // how a picked file is spoken of: its name is a URI, no use to a player
    auto called = [](const fs::path& name) { return IsPickedUri(name) ? std::wstring(L"The file you chose") : name.filename().wstring(); };
    std::wstring unreadable;  // why the picked file could not be opened, when it could not

    std::vector<uint8_t> xbe;
    if (!folder.empty() && ReadHostFile(folder / IMAGE_XBE, xbe) && consider(folder, std::move(xbe), nullptr)) return true;
    for (const fs::path& iso : isos) {
        auto disc = std::make_unique<kernel::Disc>();
        std::string error;
        if (IsPickedUri(iso)) {
#ifndef _WIN32
            int fd = g_open_picked_file ? g_open_picked_file(iso.string(), unreadable) : -1;
            if (fd < 0) {
                if (unreadable.empty()) unreadable = L"That file can't be read from where it is.";
                LOGW("game: %s: the host could not open it", iso.string().c_str());
                continue;
            }
            if (!disc->Open(fd, iso, error)) {
                LOGW("game: %s: %s", iso.string().c_str(), error.c_str());
                continue;
            }
#else
            continue;
#endif
        } else if (!disc->Open(iso, error)) {
            LOGW("game: %s: %s", iso.string().c_str(), error.c_str());
            continue;
        }
        if (!disc->Load(IMAGE_XBE, xbe)) {
            LOGW("game: %s has no %s", iso.string().c_str(), IMAGE_XBE);
            continue;
        }
        if (consider(iso, std::move(xbe), std::move(disc))) return true;
    }

    if (other_name.empty()) {
        if (picked) {
            // the picked file: unreadable where it is (a cloud drive's, or its permission is gone), the disc of another game, or not a disc image of this one
            const std::wstring title = kGame.title;
            if (!unreadable.empty()) return refuse(kExitNoGame, unreadable);
            if (!foreign.empty()) return refuse(kExitNoGame, L"That is the disc image of another game. Choose your " + title + L" disc image.");
            return refuse(kExitNoGame, L"That file is not a disc image of " + title + L". Choose your " + title + L" disc image (an .iso file).");
        }
        if (!foreign.empty())
            return refuse(kExitNoGame, L"The game files couldn't be found: " + foreign.wstring() + L" holds another game.");
        if (!given.empty())
            return refuse(kExitNoGame, L"The game files couldn't be found: " + given.wstring() + L" has no " + Wide(IMAGE_XBE) +
                                           L" and no disc image with one.");
        return refuse(kExitNoGame, kGame.missing);
    }
#ifdef XBE_GAME_CODE_DLL
    // the game's code is built from the copy that is run, at the first start, and has to be the release this program was made
    // for (its stamp says which): another release cannot be started by saying so
    return refuse(kExitWrongRelease, called(other_name) +
                                         L" is a different release of the game than this program was made for. Only the US "
                                         L"release is supported for now.");
#else
    std::wstring text = called(other_name) +
                        L" is a different release of the game than this build was made from (only the US release is "
                        L"supported for now), and will most likely crash.";
    if (Args().any_release) LOGW("game: another release, started anyway (--any-release)");
    else if (Args().no_dialogs) return refuse(kExitWrongRelease, text);
#ifndef _WIN32
    else return refuse(kExitWrongRelease, text);  // --any-release starts it anyway
#else
    else if (MessageBoxW(nullptr, (text + L"\n\nStart it anyway?").c_str(), kGame.short_title,
                    MB_ICONWARNING | MB_YESNO | MB_DEFBUTTON2) != IDYES) {
        LOGR("Exit (%d): another release, not started", kExitWrongRelease);
        logx::Flush();
        ExitProcess(kExitWrongRelease);
    }
#endif
#endif
    game = std::move(other);
    kernel::MountDisc(std::move(other_disc));
    return true;
}

}  // namespace app
