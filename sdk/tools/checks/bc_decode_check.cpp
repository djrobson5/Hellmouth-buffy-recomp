// The CPU decode of BC1 to BC3 (pack::ToRgba in runtime/gpu/texture_pack.cpp), which the Vulkan renderer uploads a game's DXT textures
// through on a card that can't sample BC (VkBackend::decode_bc_), run on this machine with no Vulkan, window or game: BC1's four colour
// block, its three colour block (colour 0 <= colour 1, index 3 a transparent black) with the equal colours case, BC2's four bit alpha with
// colours that would be three colour in BC1 (BC2 and BC3 are always four), BC3's alpha in both its eight and its six value modes, a level
// under 4 texels a side taken from a DXT1 chain through gpu::DecodeLevel (8, 4, 2 and 1 texels: the texels are the block's top left ones),
// a 1 texel high and a 2 texel high level, the refusals (too few bytes, a format that is not BC) and BGRA8 swapped to RGBA.
// Prints PASS or FAIL for each check. tools/checks/check_bc_decode.sh builds and runs it. No picture of any game is in or made by this.
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <algorithm>
#include <cstring>
#include <string>
#include <vector>

#include "core/log.h"
#include "gpu/texture.h"
#include "gpu/texture_pack.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"

// texture.cpp reads guest memory for some formats and logs; these checks decode from a buffer and keep nothing that is logged
namespace kernel {
uint8_t* g_base = nullptr;
}
namespace mem {
uint32_t VirtualFromPhysical(uint32_t pa) { return pa; }
}  // namespace mem
void logx::Write(logx::Level, const char*, ...) {}

using namespace gpu;
using Bytes = std::vector<uint8_t>;

namespace {

int g_fail = 0, g_pass = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    (ok ? g_pass : g_fail)++;
}

struct Px {
    uint8_t r, g, b, a;
};
bool operator==(const Px& x, const Px& y) { return x.r == y.r && x.g == y.g && x.b == y.b && x.a == y.a; }

Px At(const Bytes& rgba, uint32_t w, uint32_t x, uint32_t y) {
    const uint8_t* p = &rgba[(size_t(y) * w + x) * 4];
    return {p[0], p[1], p[2], p[3]};
}
std::string Str(const Px& p) {
    char b[48];
    std::snprintf(b, sizeof(b), "(%u,%u,%u,%u)", p.r, p.g, p.b, p.a);
    return b;
}
// Check on a texel: names it with what it should be and what it is
void Texel(const Bytes& rgba, uint32_t w, uint32_t x, uint32_t y, Px want, const std::string& what) {
    Px got = At(rgba, w, x, y);
    Check(got == want, what + " texel (" + std::to_string(x) + "," + std::to_string(y) + ") is " + Str(got) + ", want " + Str(want));
}

void Colours(Bytes& b, uint16_t c0, uint16_t c1, const uint8_t idx[4]) {
    for (uint16_t c : {c0, c1}) b.insert(b.end(), {uint8_t(c), uint8_t(c >> 8)});
    b.insert(b.end(), idx, idx + 4);  // four rows of four 2 bit indices, the first texel in the low bits
}

constexpr uint16_t kRed = 0xF800, kGreen = 0x07E0, kBlue = 0x001F;
// rows 0 to 3: indices 0 1 2 3 / 3 2 1 0 / 2 2 2 2 / 3 3 3 3
const uint8_t kRows[4] = {0xE4, 0x1B, 0xAA, 0xFF};

void Bc1FourColour() {
    Bytes b;
    Colours(b, kRed, kBlue, kRows);
    Bytes rgba;
    Check(pack::ToRgba(pack::Format::BC1, 4, 4, b, rgba) && rgba.size() == 64, "BC1 4x4 decodes to 64 bytes");
    const Px red{255, 0, 0, 255}, blue{0, 0, 255, 255}, two_thirds{170, 0, 85, 255}, one_third{85, 0, 170, 255};
    Texel(rgba, 4, 0, 0, red, "BC1 four colour: index 0");
    Texel(rgba, 4, 1, 0, blue, "BC1 four colour: index 1");
    Texel(rgba, 4, 2, 0, two_thirds, "BC1 four colour: index 2 (two thirds colour 0)");
    Texel(rgba, 4, 3, 0, one_third, "BC1 four colour: index 3 (one third colour 0), opaque");
    Texel(rgba, 4, 0, 1, one_third, "BC1 four colour: row 1 starts at index 3");
    Texel(rgba, 4, 3, 1, red, "BC1 four colour: row 1 ends at index 0");
    Texel(rgba, 4, 1, 2, two_thirds, "BC1 four colour: row 2");
    Texel(rgba, 4, 2, 3, one_third, "BC1 four colour: row 3");
}

void Bc1ThreeColour() {
    Bytes b;
    Colours(b, kGreen, kRed, kRows);  // colour 0 < colour 1
    Bytes rgba;
    Check(pack::ToRgba(pack::Format::BC1, 4, 4, b, rgba), "BC1 three colour block decodes");
    Texel(rgba, 4, 0, 0, {0, 255, 0, 255}, "BC1 three colour: index 0");
    Texel(rgba, 4, 1, 0, {255, 0, 0, 255}, "BC1 three colour: index 1");
    Texel(rgba, 4, 2, 0, {127, 127, 0, 255}, "BC1 three colour: index 2 is the middle of the two");
    Texel(rgba, 4, 3, 0, {0, 0, 0, 0}, "BC1 three colour: index 3 is transparent black");
    Texel(rgba, 4, 2, 3, {0, 0, 0, 0}, "BC1 three colour: row 3 is all transparent black");
    Bytes e;
    Colours(e, kBlue, kBlue, kRows);  // equal colours: still the three colour mode
    Check(pack::ToRgba(pack::Format::BC1, 4, 4, e, rgba), "BC1 equal colours decodes");
    Texel(rgba, 4, 3, 0, {0, 0, 0, 0}, "BC1 colour 0 == colour 1: index 3 is transparent black");
    Texel(rgba, 4, 2, 0, {0, 0, 255, 255}, "BC1 colour 0 == colour 1: index 2 is that colour");
}

void Bc2() {
    Bytes b;
    for (int k = 0; k < 8; k++) b.push_back(uint8_t(2 * k | (2 * k + 1) << 4));  // texel i has alpha nibble i
    Colours(b, kGreen, kRed, kRows);  // colour 0 < colour 1: BC1 would make index 3 clear, BC2 never does
    Bytes rgba;
    Check(pack::ToRgba(pack::Format::BC2, 4, 4, b, rgba) && rgba.size() == 64, "BC2 4x4 decodes to 64 bytes");
    Texel(rgba, 4, 0, 0, {0, 255, 0, 0}, "BC2: texel 0, alpha 0");
    Texel(rgba, 4, 3, 0, {170, 85, 0, 3 * 17}, "BC2: index 3 is a colour (four colour mode), alpha 3 * 17");
    Texel(rgba, 4, 1, 0, {255, 0, 0, 17}, "BC2: texel 1, alpha 17");
    Texel(rgba, 4, 3, 3, {170, 85, 0, 255}, "BC2: texel 15, alpha 15 * 17");
    Texel(rgba, 4, 0, 2, {85, 170, 0, 8 * 17}, "BC2: texel 8, index 2 of colour 0, alpha 8 * 17");
}

void Bc3Alpha(uint8_t a0, uint8_t a1, const uint8_t want[8], const std::string& what) {
    Bytes b = {a0, a1};
    uint64_t bits = 0;
    for (int i = 0; i < 16; i++) bits |= uint64_t(i & 7) << (3 * i);
    for (int i = 0; i < 6; i++) b.push_back(uint8_t(bits >> (8 * i)));
    Colours(b, kRed, kBlue, kRows);
    Bytes rgba;
    bool ok = pack::ToRgba(pack::Format::BC3, 4, 4, b, rgba);
    Check(ok, "BC3 " + what + " decodes");
    if (!ok) return;
    bool all = true;
    std::string bad;
    for (int i = 0; i < 16; i++) {
        uint8_t got = rgba[size_t(i) * 4 + 3];
        if (got != want[i & 7]) {
            all = false;
            bad += " texel " + std::to_string(i) + " is " + std::to_string(got) + " want " + std::to_string(want[i & 7]) + ";";
        }
    }
    Check(all, "BC3 " + what + ": the eight alpha values by index" + bad);
    Texel(rgba, 4, 0, 0, {255, 0, 0, want[0]}, "BC3 " + what + ": colour from the colour block");
    Texel(rgba, 4, 3, 0, {85, 0, 170, want[3]}, "BC3 " + what + ": colour of index 3");
}

void Bc3() {
    const uint8_t eight[8] = {200, 100, 186, 171, 157, 143, 129, 114};  // a0 > a1: six values between them
    const uint8_t six[8] = {10, 210, 50, 90, 130, 170, 0, 255};         // a0 <= a1: four between, then 0 and 255
    Bc3Alpha(200, 100, eight, "eight alpha values");
    Bc3Alpha(10, 210, six, "six alpha values and 0, 255");
}

// a DXT1 chain of 8 x 8 (4 levels: 8, 4, 2, 1 texels) through DecodeLevel, whose last three levels are one block each
void SmallLevels() {
    // level 0: four solid blocks (colour 0 == colour 1, index 0); level 1: one solid block; levels 2 and 3: the red and blue block, so the
    // texels that show are the block's top left
    Bytes mem;
    const uint8_t solid[4] = {0, 0, 0, 0};
    for (int i = 0; i < 4; i++) Colours(mem, kGreen, kGreen, solid);
    Colours(mem, kBlue, kBlue, solid);
    Colours(mem, kRed, kBlue, kRows);
    Colours(mem, kRed, kBlue, kRows);
    TextureDesc d;
    d.format = 0x0C;
    d.width = d.height = 8;
    d.levels = 4;
    Check(TotalSize(d) == mem.size(), "DXT1 8x8 with 4 levels is 7 blocks of memory (" + std::to_string(TotalSize(d)) + ")");
    for (uint32_t l = 0; l < 4; l++) {
        Bytes px, rgba;
        uint32_t pitch = 0;
        DecodeLevel(d, l, 0, mem.data(), nullptr, px, pitch);
        const uint32_t w = std::max(8u >> l, 1u);
        const std::string name = "DXT1 level " + std::to_string(l) + " (" + std::to_string(w) + "x" + std::to_string(w) + ")";
        Check(pitch == ((w + 3) / 4) * 8, name + ": block row pitch " + std::to_string(pitch));
        bool ok = pack::ToRgba(pack::Format::BC1, w, w, px, rgba);
        Check(ok && rgba.size() == size_t(w) * w * 4, name + " decodes to w*h*4 bytes");
        if (!ok) continue;
        if (l == 0) {
            Texel(rgba, w, 0, 0, {0, 255, 0, 255}, name);
            Texel(rgba, w, 7, 7, {0, 255, 0, 255}, name);
        } else if (l == 1) {
            Texel(rgba, w, 3, 3, {0, 0, 255, 255}, name);
        } else if (l == 2) {  // texels (0,0) (1,0) (0,1) (1,1) of the block: indices 0 1 / 3 2
            Texel(rgba, w, 0, 0, {255, 0, 0, 255}, name);
            Texel(rgba, w, 1, 0, {0, 0, 255, 255}, name);
            Texel(rgba, w, 0, 1, {85, 0, 170, 255}, name);
            Texel(rgba, w, 1, 1, {170, 0, 85, 255}, name);
        } else {
            Texel(rgba, w, 0, 0, {255, 0, 0, 255}, name);
        }
    }
    // a 4 x 1 and an 8 x 2 level (the shapes of a chain of a 4 x 1 or 8 x 2 texture): one block row, the rows past the height left out
    Bytes b, rgba;
    Colours(b, kRed, kBlue, kRows);
    Check(pack::ToRgba(pack::Format::BC1, 4, 1, b, rgba) && rgba.size() == 16, "BC1 4x1 decodes to 16 bytes");
    Texel(rgba, 4, 3, 0, {85, 0, 170, 255}, "BC1 4x1");
    Colours(b, kBlue, kBlue, solid);  // a second block: 8 x 2
    Check(pack::ToRgba(pack::Format::BC1, 8, 2, b, rgba) && rgba.size() == 64, "BC1 8x2 decodes to 64 bytes");
    Texel(rgba, 8, 1, 1, {170, 0, 85, 255}, "BC1 8x2: the first block's row 1");
    Texel(rgba, 8, 5, 1, {0, 0, 255, 255}, "BC1 8x2: the second block's row 1");
}

void Refusals() {
    Bytes b(7, 0), rgba;
    Check(!pack::ToRgba(pack::Format::BC1, 4, 4, b, rgba), "BC1 with 7 bytes of 8 is refused");
    b.assign(15, 0);
    Check(!pack::ToRgba(pack::Format::BC3, 4, 4, b, rgba), "BC3 with 15 bytes of 16 is refused");
    b.assign(32, 0);
    Check(!pack::ToRgba(pack::Format::BC1, 8, 4, Bytes(15, 0), rgba), "BC1 8x4 with one block is refused");
    Check(!pack::ToRgba(pack::Format::BC7, 4, 4, b, rgba), "BC7 is not decoded");
    Check(!pack::ToRgba(pack::Format::Unknown, 4, 4, b, rgba), "an unknown format is not decoded");
    Bytes px = {1, 2, 3, 4};
    Check(pack::ToRgba(pack::Format::BGRA8, 1, 1, px, rgba) && rgba == Bytes({3, 2, 1, 4}), "BGRA8 is swapped to RGBA");
    Check(pack::ToRgba(pack::Format::RGBA8, 1, 1, px, rgba) && rgba == px, "RGBA8 is kept");
}

}  // namespace

int main() {
    Bc1FourColour();
    Bc1ThreeColour();
    Bc2();
    Bc3();
    SmallLevels();
    Refusals();
    std::printf("%d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
