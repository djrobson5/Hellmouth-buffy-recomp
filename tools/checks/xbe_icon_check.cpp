// The XBE's dashboard icon (runtime/xbe/dashboard_icon.h), run on this machine with no window, no game and no game data: small XPR0
// resources and XBEs made here, decoded, and the refusals. DXT1 with a four colour block and a three colour one with its clear index, in a
// picture that is not square (so the width and the height cannot be swapped without notice); DXT3's alpha; the section found in an XBE with
// other sections before it; the PNG written is the picture, no half file is left, and a folder that cannot be written is a refusal; and what is
// turned down with a reason, not read: a short buffer, another magic, a header size outside the section, a format that is not DXT, a cube or a
// 3D texture, pixels past the end of the section (including the size a damaged dimension field gives), no section, not an XBE.
// Prints PASS or FAIL for each check. tools/checks/check_xbe_icon.sh builds and runs it. No picture of any game is in or made by this.
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <string>
#include <vector>

#include "core/log.h"
#include "gpu/texture_pack.h"
#include "xbe/dashboard_icon.h"
#include "xbe/xbe.h"

// texture_pack.cpp is the only part of the runtime this needs; it does not log, and the runtime's logger is not linked
void logx::Write(logx::Level, const char*, ...) {}

namespace {

int g_fail = 0, g_pass = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    (ok ? g_pass : g_fail)++;
}

using Bytes = std::vector<uint8_t>;

void Put32(Bytes& b, size_t at, uint32_t v) { std::memcpy(&b[at], &v, 4); }

// an XPR0 resource: the header of `header` bytes (the pixels start there) and the pixels
Bytes Xpr(uint32_t format_dword, const Bytes& pixels, uint32_t header = 0x800) {
    Bytes b(header + pixels.size(), 0xAD);
    std::memcpy(b.data(), "XPR0", 4);
    Put32(b, 4, uint32_t(b.size()));
    Put32(b, 8, header);
    Put32(b, 0x18, format_dword);
    std::memcpy(&b[header], pixels.data(), pixels.size());
    return b;
}
// D3DPixelContainer's Format: 2D (bits 4 to 7), the D3DFORMAT, one level, log2 of the width and of the height
uint32_t Format(uint32_t d3d, uint32_t log_w, uint32_t log_h) { return 0x21 | 2 << 4 | d3d << 8 | 1u << 16 | log_w << 20 | log_h << 24; }

// 8 x 4 DXT1: a four colour block (red, blue, and their thirds) and a three colour one (green, red, their middle, clear)
//   block 0 rows of indices: 0 1 2 3 / 3 2 1 0 / 2 2 2 2 / 3 3 3 3      block 1 the same
Bytes Dxt1Pixels() {
    Bytes p;
    auto block = [&](uint16_t c0, uint16_t c1) {
        for (uint16_t c : {c0, c1}) p.insert(p.end(), {uint8_t(c), uint8_t(c >> 8)});
        p.insert(p.end(), {0xE4, 0x1B, 0xAA, 0xFF});
    };
    block(0xF800, 0x001F);  // c0 > c1: four colours
    block(0x07E0, 0xF800);  // c0 <= c1: three and the clear one
    return p;
}

bool Is(const xbe::IconPicture& pic, uint32_t x, uint32_t y, uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
    const uint8_t* p = &pic.rgba[(size_t(y) * pic.width + x) * 4];
    return p[0] == r && p[1] == g && p[2] == b && p[3] == a;
}

// an XBE with two sections, $$XTIMAGE the second, and the image in it
Bytes MakeXbe(const Bytes& section, const char* name = "$$XTIMAGE") {
    const uint32_t base = 0x10000, header = 0x1000;
    Bytes x(header + 0x400 + section.size(), 0);
    std::memcpy(x.data(), "XBEH", 4);
    Put32(x, 0x104, base);
    Put32(x, 0x108, header);
    Put32(x, 0x10C, uint32_t(x.size()));
    Put32(x, 0x11C, 2);
    Put32(x, 0x120, base + 0x200);
    Put32(x, 0x128, (base + header) ^ xbe::kRetailEntryKey);
    Put32(x, 0x158, (base + header) ^ xbe::kRetailThunkKey);
    std::strcpy(reinterpret_cast<char*>(&x[0x300]), ".text");
    std::strcpy(reinterpret_cast<char*>(&x[0x310]), name);
    const uint32_t raw[2] = {header, header + 0x400};
    const uint32_t size[2] = {0x400, uint32_t(section.size())};
    for (int i = 0; i < 2; i++) {
        size_t o = 0x200 + size_t(i) * 56;
        Put32(x, o, 0);
        Put32(x, o + 4, base + raw[i]);
        Put32(x, o + 8, size[i]);
        Put32(x, o + 12, raw[i]);
        Put32(x, o + 16, size[i]);
        Put32(x, o + 20, base + (i ? 0x310 : 0x300));
    }
    std::memcpy(&x[header + 0x400], section.data(), section.size());
    return x;
}

// refused: false from the decoder, with a reason, and nothing handed back
void Refused(const std::string& what, const Bytes& xpr, const char* word) {
    xbe::IconPicture pic;
    std::string why;
    bool ok = xbe::DecodeXpr0(xpr.data(), xpr.size(), pic, why);
    Check(!ok && why.find(word) != std::string::npos && pic.rgba.empty(), what + " is refused: " + why);
}

}  // namespace

int main() {
    namespace fs = std::filesystem;
    const Bytes dxt1 = Dxt1Pixels();
    const Bytes good = Xpr(Format(0x0C, 3, 2), dxt1);

    {
        xbe::IconPicture pic;
        std::string why;
        bool ok = xbe::DecodeXpr0(good.data(), good.size(), pic, why);
        Check(ok && pic.width == 8 && pic.height == 4 && pic.rgba.size() == 8 * 4 * 4, "an 8 x 4 DXT1 resource decodes to 8 wide and 4 high (" + why + ")");
        if (ok) {
            // block 0: red, blue, and the two thirds (170, 0, 85) and (85, 0, 170)
            Check(Is(pic, 0, 0, 255, 0, 0, 255) && Is(pic, 1, 0, 0, 0, 255, 255) && Is(pic, 2, 0, 170, 0, 85, 255) && Is(pic, 3, 0, 85, 0, 170, 255),
                  "four colour block, row 0: both ends and both thirds");
            Check(Is(pic, 0, 1, 85, 0, 170, 255) && Is(pic, 3, 1, 255, 0, 0, 255), "four colour block, row 1: the indices run the other way");
            Check(Is(pic, 0, 2, 170, 0, 85, 255) && Is(pic, 3, 2, 170, 0, 85, 255) && Is(pic, 1, 3, 85, 0, 170, 255),
                  "four colour block, rows 2 and 3: a whole row of one index");
            // block 1: green, red, the middle (127, 127, 0), and clear
            Check(Is(pic, 4, 0, 0, 255, 0, 255) && Is(pic, 5, 0, 255, 0, 0, 255) && Is(pic, 6, 0, 127, 127, 0, 255) && Is(pic, 7, 0, 0, 0, 0, 0),
                  "three colour block, row 0: both ends, the middle and the clear index");
            Check(Is(pic, 4, 3, 0, 0, 0, 0) && Is(pic, 7, 3, 0, 0, 0, 0) && Is(pic, 5, 2, 127, 127, 0, 255), "three colour block, rows 2 and 3");
        }
    }
    {  // DXT3: a red block with the alpha 0, 17, 34 ... 255 in texel order
        Bytes p;
        for (int i = 0; i < 8; i++) p.push_back(uint8_t((2 * i) | (2 * i + 1) << 4));
        p.insert(p.end(), {0x00, 0xF8, 0x00, 0xF8, 0, 0, 0, 0});
        Bytes x = Xpr(Format(0x0E, 2, 2), p);
        xbe::IconPicture pic;
        std::string why;
        bool ok = xbe::DecodeXpr0(x.data(), x.size(), pic, why);
        Check(ok && pic.width == 4 && pic.height == 4 && Is(pic, 0, 0, 255, 0, 0, 0) && Is(pic, 3, 0, 255, 0, 0, 51) && Is(pic, 3, 3, 255, 0, 0, 255) &&
                  Is(pic, 1, 2, 255, 0, 0, 153),
              "DXT3: red with the alpha of each texel");
    }
    {  // a header that is larger than 0x800 puts the pixels where it says
        Bytes x = Xpr(Format(0x0C, 3, 2), dxt1, 0x1000);
        xbe::IconPicture pic;
        std::string why;
        Check(xbe::DecodeXpr0(x.data(), x.size(), pic, why) && Is(pic, 0, 0, 255, 0, 0, 255), "the pixels start where the header size says");
    }

    Refused("a buffer shorter than the header", Bytes(good.begin(), good.begin() + 0x10), "XPR0");
    Refused("an empty buffer", Bytes(), "XPR0");
    {
        Bytes b = good;
        b[3] = '1';
        Refused("another magic", b, "XPR0");
    }
    {
        Bytes b = good;
        Put32(b, 8, uint32_t(b.size()) + 1);
        Refused("a header size past the end", b, "header size");
    }
    {
        Bytes b = good;
        Put32(b, 8, 4);
        Refused("a header size inside the first 0x20 bytes", b, "header size");
    }
    Refused("A8R8G8B8 (swizzled, not read)", Xpr(Format(0x06, 3, 2), Bytes(8 * 4 * 4)), "format 0x6");
    Refused("a linear format", Xpr(Format(0x12, 3, 2), Bytes(8 * 4 * 4)), "format 0x12");
    Refused("a cube texture", Xpr(Format(0x0C, 3, 2) | 4, dxt1), "2D");
    Refused("a 3D texture", Xpr((Format(0x0C, 3, 2) & ~0xF0u) | 3 << 4, dxt1), "2D");
    {
        Bytes b = good;
        b.pop_back();
        Refused("pixels one byte short", b, "do not fit");
    }
    Refused("the size 32768 x 32768 in a small section (nothing is allocated for it)", Xpr(Format(0x0C, 15, 15), dxt1), "do not fit");

    // the XBE: the section is found by its name, after another one
    const std::string png_name = "xbe_icon_check.png";
    const fs::path dir = fs::temp_directory_path() / ("xbe_icon_check_" + std::to_string(std::rand()));
    fs::create_directories(dir);
    {
        Bytes x = MakeXbe(good);
        xbe::IconPicture pic;
        std::string why;
        Check(xbe::DashboardIcon(x, pic, why) && pic.width == 8 && Is(pic, 6, 0, 127, 127, 0, 255), "the $$XTIMAGE section of an XBE is found and decoded");
        Check(!xbe::DashboardIcon(MakeXbe(good, "$$XSIMAGE"), pic, why) && why.find("no $$XTIMAGE") != std::string::npos, "an XBE with no $$XTIMAGE is refused: " + why);
        Bytes cut = x;
        cut.resize(cut.size() - 100);
        Check(!xbe::DashboardIcon(cut, pic, why) && why.find("outside the file") != std::string::npos, "a section cut off by the end of the file is refused: " + why);
        Check(!xbe::DashboardIcon(Bytes(0x400, 0), pic, why) && why.find("XBE") != std::string::npos, "something that is not an XBE is refused: " + why);

        const fs::path file = dir / "pictures" / png_name;  // the folder is made too
        why.clear();
        Check(xbe::WriteDashboardIcon(x, file, why) && fs::exists(file), "the icon is written as a PNG, in a folder made for it (" + why + ")");
        gpu::pack::Image back;
        Check(gpu::pack::ReadPng(file, back) && back.width == 8 && back.height == 4 && back.levels[0] == pic.rgba, "the PNG reads back as the same 8 x 4 pixels, alpha too");
        bool part = false;
        for (const auto& e : fs::directory_iterator(dir / "pictures")) part = part || e.path().extension() == ".part";
        Check(!part, "no .part file is left");

        std::FILE* blocker = std::fopen((dir / "blocker").string().c_str(), "w");
        if (blocker) std::fclose(blocker);
        Check(!xbe::WriteDashboardIcon(x, dir / "blocker" / png_name, why) && why.find("could not write") != std::string::npos,
              "a place that cannot be written is a refusal: " + why);
        Check(!xbe::WriteDashboardIcon(cut, dir / "never.png", why) && !fs::exists(dir / "never.png"), "a refused icon writes no file");
    }
    std::error_code ec;
    fs::remove_all(dir, ec);
    std::printf("%d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
