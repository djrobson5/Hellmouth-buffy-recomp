// The in-game menu's fonts (menu_fonts.h).
#include "app/menu_fonts.h"

#include <cstdio>

#include "app/menu_font_exo2_400.h"
#include "app/menu_font_exo2_600.h"
#include "app/menu_font_exo2_700.h"
#include "app/menu_font_mono.h"

namespace app::menu {

namespace {

Fonts g_fonts;

// the glyphs the look draws from each (the rest of the menu's characters, ▲ ▼ ✓ ← →, neither has: they are drawn as shapes)
const ImWchar kExoRanges[] = {0x0020, 0x007E, 0x00A0, 0x017F, 0x2013, 0x2014, 0x2018, 0x201E, 0x2022, 0x2022, 0x2026, 0x2026,
                              0x2039, 0x203A, 0x20AC, 0x20AC, 0x2122, 0x2122, 0};
const ImWchar kMonoRanges[] = {0x0020, 0x007E, 0x00A0, 0x00FF, 0x2013, 0x2014, 0x2018, 0x201E, 0x2022, 0x2022, 0x2026, 0x2026,
                               0x2039, 0x203A, 0x20AC, 0x20AC, 0};

// The size the atlas draws each at: the look draws them from 11 to 26 CSS pixels at 1x and up to 3x that, mostly smaller than this, so
// they are sharp at about the size of a 1080 line window.
constexpr float kExoPixels = 36.0f;
constexpr float kMonoPixels = 28.0f;

ImFont* Add(ImGuiIO& io, const unsigned int* data, unsigned int size, float pixels, const ImWchar* ranges, const char* name) {
    ImFontConfig fc;
    fc.OversampleH = 2;
    fc.GlyphRanges = ranges;
    std::snprintf(fc.Name, sizeof fc.Name, "%s", name);
    return io.Fonts->AddFontFromMemoryCompressedTTF(data, int(size), pixels, &fc, ranges);
}

}  // namespace

bool LoadFonts(ImGuiIO& io) {
    if (g_fonts.exo400) return true;
    ImFont* keep = io.FontDefault;
    Fonts f;
    f.exo400 = Add(io, menu_font_exo2_400_compressed_data, menu_font_exo2_400_compressed_size, kExoPixels, kExoRanges, "Exo 2 400");
    f.exo600 = Add(io, menu_font_exo2_600_compressed_data, menu_font_exo2_600_compressed_size, kExoPixels, kExoRanges, "Exo 2 600");
    f.exo700 = Add(io, menu_font_exo2_700_compressed_data, menu_font_exo2_700_compressed_size, kExoPixels, kExoRanges, "Exo 2 700");
    f.mono = Add(io, menu_font_mono_compressed_data, menu_font_mono_compressed_size, kMonoPixels, kMonoRanges, "Share Tech Mono");
    io.FontDefault = keep;
    if (!f.exo400 || !f.exo600 || !f.exo700 || !f.mono) return false;
    g_fonts = f;
    return true;
}

const Fonts& GetFonts() { return g_fonts; }

}  // namespace app::menu
