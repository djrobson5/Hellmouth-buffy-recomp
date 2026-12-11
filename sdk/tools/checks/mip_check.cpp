// The mip chains made for textures the game ships with one level (runtime/gpu/mips.cpp, and WantsGeneratedMips in texture.cpp),
// run on this machine with no Vulkan, window or game: the sizes of a chain (square, non-square, down to 1 x 1), the box mean, the colour
// kept clear of transparent texels, the alpha coverage kept for a cut-out, an opaque or uniform texture left alone, a P8 texture decoded
// through two palettes giving two chains, which textures qualify, and what a chain costs. Prints PASS or FAIL for each check.
// tools/checks/check_mips.sh builds and runs it.
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <random>
#include <vector>

#include "gpu/mips.h"
#include "gpu/texture.h"

// texture.cpp reads guest memory for some formats and logs; these checks only decode from a buffer and keep what is logged
#include <cstdarg>
#include <string>

#include "core/log.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
namespace kernel {
uint8_t* g_base = nullptr;
}
namespace mem {
uint32_t VirtualFromPhysical(uint32_t pa) { return pa; }
}  // namespace mem
static std::vector<std::string> g_log;
void logx::Write(logx::Level, const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    std::vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    g_log.push_back(buf);
}

using namespace gpu;
using Chain = std::vector<std::vector<uint8_t>>;

namespace {

int g_fail = 0, g_pass = 0;
void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    (ok ? g_pass : g_fail)++;
}

using Image = std::vector<uint8_t>;

Image Make(uint32_t w, uint32_t h, auto&& texel) {
    Image im(size_t(w) * h * 4);
    for (uint32_t y = 0; y < h; y++)
        for (uint32_t x = 0; x < w; x++) {
            uint8_t* o = &im[(size_t(y) * w + x) * 4];
            texel(x, y, o);
        }
    return im;
}

// texels at or above the alpha the coverage is kept at, as a share of the level
double Share(const Image& level) {
    size_t n = level.size() / 4, c = 0;
    for (size_t i = 0; i < n; i++) c += level[i * 4 + 3] >= kMipAlphaRef;
    return double(c) / double(n);
}

bool ChainShape(uint32_t w, uint32_t h, const Chain& chain) {
    if (chain.size() + 1 != MipLevelCount(w, h)) return false;
    for (size_t l = 0; l < chain.size(); l++) {
        uint32_t lw = std::max(w >> (l + 1), 1u), lh = std::max(h >> (l + 1), 1u);
        if (chain[l].size() != size_t(lw) * lh * 4) return false;
    }
    return chain.empty() ? (w == 1 && h == 1) : chain.back().size() == 4;
}

// Morton order, as the console stores a swizzled texture: x and y bits alternate from the lowest until a side is used up
uint32_t Swizzle(uint32_t x, uint32_t y, uint32_t w, uint32_t h) {
    uint32_t lx = 0, ly = 0, r = 0, bit = 1;
    while ((1u << lx) < w) lx++;
    while ((1u << ly) < h) ly++;
    for (uint32_t i = 0; i < std::max(lx, ly); i++) {
        if (i < lx) {
            if (x >> i & 1) r |= bit;
            bit <<= 1;
        }
        if (i < ly) {
            if (y >> i & 1) r |= bit;
            bit <<= 1;
        }
    }
    return r;
}

TextureDesc Desc(uint32_t format, uint32_t w, uint32_t h, uint32_t levels = 1) {
    TextureDesc d;
    d.format = format;
    d.width = w;
    d.height = h;
    d.levels = levels;
    return d;
}

}  // namespace

int main() {
    // ---- sizes
    {
        const uint32_t sizes[][2] = {{256, 256}, {64, 64}, {256, 64}, {64, 256}, {128, 64}, {1, 1}, {2, 1}, {1, 8}, {100, 70}, {7, 5}};
        bool ok = true;
        for (auto& s : sizes) {
            Image im = Make(s[0], s[1], [](uint32_t x, uint32_t y, uint8_t* o) { o[0] = uint8_t(x), o[1] = uint8_t(y), o[2] = 7, o[3] = 255; });
            Chain chain;
            BuildMipChain(im.data(), s[0], s[1], chain);
            bool shape = ChainShape(s[0], s[1], chain);
            if (!shape) std::printf("      %ux%u: wrong chain (%zu levels)\n", s[0], s[1], chain.size());
            ok = ok && shape;
        }
        Check(ok, "a chain has a level for every halving down to 1 x 1, square and not, with the right size each (10 sizes, odd ones included)");
        Check(MipLevelCount(256, 256) == 9 && MipLevelCount(64, 64) == 7 && MipLevelCount(256, 64) == 9 && MipLevelCount(1, 1) == 1 &&
                  MipLevelCount(2, 1) == 2,
              "level counts: 256x256 is 9, 64x64 is 7, 256x64 is 9, 1x1 is 1, 2x1 is 2");
        Image one = {10, 20, 30, 255};
        Chain chain;
        BuildMipChain(one.data(), 1, 1, chain);
        Check(chain.empty(), "a 1 x 1 texture has no level below it");
        Chain none;
        BuildMipChain(nullptr, 4, 4, none);
        Check(none.empty(), "no pixels, no chain");
    }
    // ---- the box mean
    {
        Image sq = Make(64, 64, [](uint32_t x, uint32_t y, uint8_t* o) { o[0] = o[1] = o[2] = ((x ^ y) & 1) ? 255 : 0, o[3] = 255; });
        Chain chain;
        BuildMipChain(sq.data(), 64, 64, chain);
        bool half = true;
        for (size_t i = 0; i < chain[0].size(); i++) half = half && (chain[0][i] == 128 || (i % 4 == 3 && chain[0][i] == 255));
        Check(half && chain.back()[0] == 128, "a black and white checkerboard goes to 50% grey at level 1 and stays there to 1 x 1");
        Image flat = Make(64, 32, [](uint32_t, uint32_t, uint8_t* o) { o[0] = 200, o[1] = 100, o[2] = 50, o[3] = 255; });
        BuildMipChain(flat.data(), 64, 32, chain);
        bool same = true;
        for (auto& l : chain)
            for (size_t i = 0; i < l.size(); i += 4) same = same && l[i] == 200 && l[i + 1] == 100 && l[i + 2] == 50 && l[i + 3] == 255;
        Check(same, "a flat opaque texture is the same colour at every level (non-square 64x32)");
        // a ramp: level 1's texel is the mean of its four
        Image ramp = Make(64, 64, [](uint32_t x, uint32_t, uint8_t* o) { o[0] = uint8_t(x * 4), o[1] = 0, o[2] = 0, o[3] = 255; });
        BuildMipChain(ramp.data(), 64, 64, chain);
        Check(chain[0][(0) * 4] == 2 && chain[0][(1) * 4] == 10 && chain[0][(31) * 4] == 250, "a ramp's level 1 holds the means of 2 x 2 (2, 10, ... 250)");
    }
    // ---- alpha
    {
        // opaque white texels in a sea of transparent black: the colour at the edge must stay white
        Image dots = Make(64, 64, [](uint32_t x, uint32_t y, uint8_t* o) {
            const bool dot = (x % 2 == 0) && (y % 2 == 0);
            o[0] = o[1] = o[2] = dot ? 255 : 0;
            o[3] = dot ? 255 : 0;
        });
        Chain chain;
        BuildMipChain(dots.data(), 64, 64, chain);
        Check(chain[0][0] > 225 && chain[0][2] > 225, "colour is weighted by alpha: a white texel among three transparent black ones stays white (not grey)");
        // a fence: opaque stripes one texel wide, every 8, in a 256x256 texture
        Image fence = Make(256, 256, [](uint32_t x, uint32_t, uint8_t* o) {
            o[0] = o[1] = o[2] = 90;
            o[3] = (x % 8 == 3) ? 255 : 0;
        });
        BuildMipChain(fence.data(), 256, 256, chain);
        const double want = Share(fence);
        bool kept = true;
        double worst = 1;
        for (size_t l = 0; l < chain.size(); l++) {
            const double share = Share(chain[l]);
            if (chain[l].size() > 4) worst = std::min(worst, share);
            kept = kept && share + 1e-9 >= std::min(want, 1.0 / double(chain[l].size() / 4));
        }
        std::printf("      fence: level 0 share %.4f, lowest share over the chain %.4f\n", want, worst);
        Check(kept, "a cut-out fence (1 texel in 8 opaque) keeps at least its share of texels above the alpha reference at every level");
        // without the correction it would have thinned out to nothing: a stripe's plain mean is 255/4 at level 2 and 255/8 at level 3
        Check(Share(chain[2]) > 0 && Share(chain[3]) > 0 && Share(chain[4]) > 0,
              "levels 3 to 5 of the fence still have texels over the reference (a plain mean would have none)");
        // half the texels transparent in a pattern: coverage is held, and the scale is never a cut below the mean
        Image blobs = Make(128, 128, [](uint32_t x, uint32_t y, uint8_t* o) {
            o[0] = 30, o[1] = 60, o[2] = 90;
            o[3] = ((x / 4 + y / 4) % 3 == 0) ? 255 : 0;
        });
        BuildMipChain(blobs.data(), 128, 128, chain);
        bool kept2 = true;
        for (auto& l : chain) kept2 = kept2 && Share(l) + 1e-9 >= std::min(Share(blobs), 1.0 / double(l.size() / 4));
        Check(kept2, "a blocky cut-out (1 block in 3 opaque) keeps its share at every level");
        // a texture on one side of the reference everywhere is left to the plain mean
        Image faint = Make(64, 64, [](uint32_t x, uint32_t y, uint8_t* o) { o[0] = o[1] = o[2] = 40, o[3] = uint8_t(10 + ((x + y) & 15)); });
        BuildMipChain(faint.data(), 64, 64, chain);
        uint32_t amax = 0;
        for (auto& l : chain)
            for (size_t i = 3; i < l.size(); i += 4) amax = std::max<uint32_t>(amax, l[i]);
        Check(amax < kMipAlphaRef, "a translucent texture wholly under the reference is not boosted (alpha stays under it at every level)");
        Image solid = Make(64, 64, [](uint32_t x, uint32_t y, uint8_t* o) { o[0] = uint8_t(x), o[1] = uint8_t(y), o[2] = 0, o[3] = 200; });
        BuildMipChain(solid.data(), 64, 64, chain);
        bool unchanged = true;
        for (auto& l : chain)
            for (size_t i = 3; i < l.size(); i += 4) unchanged = unchanged && l[i] == 200;
        Check(unchanged, "a uniform alpha (200) is carried down unchanged");
        Image opaque = Make(64, 64, [](uint32_t, uint32_t, uint8_t* o) { o[0] = o[1] = o[2] = 1, o[3] = 255; });
        BuildMipChain(opaque.data(), 64, 64, chain);
        bool all255 = true;
        for (auto& l : chain)
            for (size_t i = 3; i < l.size(); i += 4) all255 = all255 && l[i] == 255;
        Check(all255, "an opaque texture stays opaque at every level");
    }
    // ---- a palette change gives a new chain
    {
        const uint32_t W = 64, H = 64;
        Image idx(W * H);  // swizzled P8: indices 0..3 in blocks
        for (uint32_t y = 0; y < H; y++)
            for (uint32_t x = 0; x < W; x++) idx[Swizzle(x, y, W, H)] = uint8_t(((x / 8) + (y / 8)) % 4);
        uint32_t pal_a[256] = {}, pal_b[256] = {};
        pal_a[0] = 0xFF000000u, pal_a[1] = 0xFFFF0000u, pal_a[2] = 0xFF00FF00u, pal_a[3] = 0xFF0000FFu;
        pal_b[0] = 0xFFFFFFFFu, pal_b[1] = 0xFF808080u, pal_b[2] = 0xFF101010u, pal_b[3] = 0xFFFFFF00u;
        TextureDesc d = Desc(0x0B, W, H);
        Image a, b;
        uint32_t pitch = 0;
        DecodeLevel(d, 0, 0, idx.data(), pal_a, a, pitch);
        DecodeLevel(d, 0, 0, idx.data(), pal_b, b, pitch);
        Check(a.size() == W * H * 4 && pitch == W * 4 && std::memcmp(&a[0], &pal_a[0], 4) == 0, "a P8 texture decodes through its palette, level 0, rows packed");
        Chain ca, cb, ca2;
        BuildMipChain(a.data(), W, H, ca);
        BuildMipChain(b.data(), W, H, cb);
        BuildMipChain(a.data(), W, H, ca2);
        Check(ca != cb && ca[0] != cb[0] && ca.back() != cb.back(), "the same indices through another palette give another chain, at every level checked (1, last)");
        Check(ca == ca2, "the chain depends on the colours alone: the same ones again make the same chain");
        // 8x8 blocks of a flat colour stay that colour down to 8x8: level 3 (8x8) texel (0,0) is palette entry 0 as the generator sees it
        const uint32_t c0 = pal_a[(0 + 0) % 4];
        uint32_t level3_first;
        std::memcpy(&level3_first, &ca[2][0], 4);
        Check(level3_first == c0, "inside a flat block the chain keeps the palette colour (level 3, the block's own 8 x 8 texel)");
    }
    // ---- which textures qualify
    {
        auto want = [](uint32_t fmt, uint32_t w, uint32_t h, uint32_t levels = 1, bool cube = false, bool linear = false, uint32_t depth = 1) {
            TextureDesc d = Desc(fmt, w, h, levels);
            d.cube = cube;
            d.linear = linear;
            d.depth = depth;
            return WantsGeneratedMips(d);
        };
        Check(want(0x0B, 256, 256) && want(0x06, 64, 64) && want(0x07, 128, 256) && want(0x05, 64, 128) && want(0x04, 256, 64),
              "P8, A8R8G8B8, X8R8G8B8, R5G6B5 and A4R4G4B4 of 64 or more a side, one level, qualify");
        Check(!want(0x0B, 256, 256, 3), "a texture that has levels keeps them");
        Check(!want(0x0B, 256, 32) && !want(0x0B, 32, 256) && !want(0x0F, 256, 32) && !want(0x0B, 63, 64),
              "a side under 64 does not qualify (the HUD's 256x32 and 128x32 strips)");
        Check(!want(0x0F, 256, 256) && !want(0x0C, 256, 256) && !want(0x0E, 256, 256), "DXT textures are left as they are");
        Check(!want(0x19, 256, 256) && !want(0x1F, 256, 256), "alpha-only textures (the fonts the game draws into) do not qualify");
        Check(!want(0x0B, 256, 256, 1, true) && !want(0x0B, 256, 256, 1, false, true) && !want(0x06, 64, 64, 1, false, false, 8),
              "cube, linear and volume textures do not qualify");
        Check(!want(0x24, 256, 256) && !want(0x28, 256, 256) && !want(0x2A, 256, 256), "YUY2, V8U8 and depth textures do not qualify");
    }
    // ---- the log line
    {
        MipStats m;
        LogMipStats("test", m, 100);
        Check(g_log.empty() && m.logged_at == 0, "no line before 600 presents have gone");
        LogMipStats("test", m, 600);
        Check(g_log.empty() && m.logged_at == 600, "no line when nothing was counted, and the clock restarts");
        m.made = 3, m.remade = 1, m.levels = 32, m.full = 10, m.full_filtered = 9, m.flat = 2, m.ms = 0.5, m.ms_max = 0.2;
        LogMipStats("test", m, 1200);
        Check(g_log.size() == 1 && g_log[0].find("3 made, 1 remade") != std::string::npos && g_log[0].find("10 in 3D (9 with the mip filter on), 2 in 2D") != std::string::npos &&
                  m.made == 0 && m.full == 0 && m.logged_at == 1200,
              "a line with the counts when something was counted, then the counters start again");
        if (g_log.size() == 1) std::printf("      %s\n", g_log[0].c_str());
    }
    // ---- cost
    {
        std::mt19937 rng(7);
        Image opaque = Make(256, 256, [&](uint32_t, uint32_t, uint8_t* o) { o[0] = uint8_t(rng()), o[1] = uint8_t(rng()), o[2] = uint8_t(rng()), o[3] = 255; });
        Image cut = Make(256, 256, [&](uint32_t x, uint32_t y, uint8_t* o) {
            o[0] = uint8_t(rng()), o[1] = uint8_t(rng()), o[2] = uint8_t(rng());
            o[3] = ((x / 5 + y / 7) % 4 == 0) ? 255 : 0;
        });
        Chain chain;
        auto time = [&](const Image& im) {
            const int n = 300;
            BuildMipChain(im.data(), 256, 256, chain);  // warm
            auto t0 = std::chrono::steady_clock::now();
            for (int i = 0; i < n; i++) BuildMipChain(im.data(), 256, 256, chain);
            return std::chrono::duration<double, std::micro>(std::chrono::steady_clock::now() - t0).count() / n;
        };
        const double t_opaque = time(opaque), t_cut = time(cut);
        std::printf("INFO  a 256x256 chain (8 levels): opaque %.0f us, with alpha (weighted colour and coverage) %.0f us\n", t_opaque, t_cut);
        Check(t_opaque < 2000 && t_cut < 3000, "a 256x256 chain takes under 2 ms (3 ms with alpha) on this machine");
    }
    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
