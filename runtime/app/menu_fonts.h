#pragma once
// The in-game menu's fonts: Exo 2 in the three weights the look draws (400, 600, 700) and Share Tech Mono, both under the SIL Open Font License
// (licenses/Exo2-OFL.txt, licenses/ShareTechMono-OFL.txt), added to ImGui's atlas beside the font the subtitles, the achievement notes and the
// frame rate counter keep (Liberation Sans, app/overlay_font.h).
#include <imgui.h>

namespace app::menu {

struct Fonts {
    ImFont* exo400 = nullptr;  // text
    ImFont* exo600 = nullptr;  // the focused row, the kickers
    ImFont* exo700 = nullptr;  // headings, tabs, buttons
    ImFont* mono = nullptr;    // values, key names, the foot
};

// ImGui sizes a font by the distance from its highest ascender to its lowest descender (hhea), not by its em as a style sheet does: ImGui's size
// for a CSS font-size is that size times these (Exo 2: (999 + 201) / 1000, Share Tech Mono: (885 + 242) / 1000).
constexpr float kExoLine = 1.2f;
constexpr float kMonoLine = 1.127f;

// The fonts into io.Fonts, once, after ImGui's context is made and before its first frame; the default font is left as it is. False when one
// would not load (the look then draws with the default font).
bool LoadFonts(ImGuiIO& io);
const Fonts& GetFonts();

}  // namespace app::menu
