#pragma once
// A game whose menu picture and window icon are its own XBE's dashboard icon (GameInfo::picture_from_xbe_icon): the first time the file the menu
// names (GameInfo::menu_picture.file, in the data folder) is not there, it is made from the XBE's $$XTIMAGE section. Called with the game's XBE
// once it is read and before the window is made (the Dock's icon is taken from the file there) and before the menu looks for the file, which it
// does once. A section that is not there or not readable, or a folder that cannot be written, is one log line and no picture; nothing ends the run.
#include <filesystem>
#include <string>
#include <vector>

#include "app/app.h"
#include "core/log.h"
#include "xbe/dashboard_icon.h"

namespace app {

inline void EnsureMenuPicture(const std::vector<uint8_t>& xbe) {
    if (!kGame.picture_from_xbe_icon || !kGame.menu_picture.file) return;
    const std::filesystem::path png = DataDir() / kGame.menu_picture.file;
    std::error_code error;
    if (std::filesystem::exists(png, error)) return;
    std::string why;
    if (xbe::WriteDashboardIcon(xbe, png, why)) LOGR("menu picture: %s made from the XBE's dashboard icon", png.string().c_str());
    else LOGW("menu picture: none (%s)", why.c_str());
}

}  // namespace app
