#include "gpu/mips.h"

#include <algorithm>

namespace gpu {

namespace {

constexpr uint32_t kAlphaFloor = 8;  // added to each texel's alpha as its colour's weight
constexpr uint32_t kMaxBoost = 4;    // the most alpha is scaled up by in one level

// texels with alpha at or above the reference
size_t Covered(const uint8_t* px, size_t count) {
    size_t n = 0;
    for (size_t i = 0; i < count; i++) n += px[i * 4 + 3] >= kMipAlphaRef;
    return n;
}

// one level down from src (w x h); weighted: colours by alpha
std::vector<uint8_t> Halve(const std::vector<uint8_t>& src, uint32_t w, uint32_t h, uint32_t& nw, uint32_t& nh, bool weighted) {
    nw = std::max(w / 2, 1u);
    nh = std::max(h / 2, 1u);
    std::vector<uint8_t> dst(size_t(nw) * nh * 4);
    for (uint32_t y = 0; y < nh; y++) {
        const uint32_t y0 = std::min(y * 2, h - 1), y1 = std::min(y * 2 + 1, h - 1);
        for (uint32_t x = 0; x < nw; x++) {
            const uint32_t x0 = std::min(x * 2, w - 1), x1 = std::min(x * 2 + 1, w - 1);
            const uint8_t* p[4] = {&src[(size_t(y0) * w + x0) * 4], &src[(size_t(y0) * w + x1) * 4],
                                   &src[(size_t(y1) * w + x0) * 4], &src[(size_t(y1) * w + x1) * 4]};
            uint8_t* o = &dst[(size_t(y) * nw + x) * 4];
            uint32_t a = 0;
            for (int i = 0; i < 4; i++) a += p[i][3];
            o[3] = uint8_t((a + 2) / 4);
            if (weighted) {
                uint32_t wt[4], total = 0;
                for (int i = 0; i < 4; i++) total += wt[i] = p[i][3] + kAlphaFloor;
                for (int c = 0; c < 3; c++) {
                    uint32_t sum = 0;
                    for (int i = 0; i < 4; i++) sum += p[i][c] * wt[i];
                    o[c] = uint8_t((sum + total / 2) / total);
                }
            } else {
                for (int c = 0; c < 3; c++) o[c] = uint8_t((p[0][c] + p[1][c] + p[2][c] + p[3][c] + 2) / 4);
            }
        }
    }
    return dst;
}

// Scales the level's alpha up until `target` of its `count` texels are at or above the reference: by the least that gets
// there, which takes the alpha the target-th brightest texel has to the reference. When fewer texels than that carry any
// alpha, the most it is scaled by.
void KeepCoverage(std::vector<uint8_t>& level, size_t count, size_t target) {
    size_t hist[256] = {};
    for (size_t i = 0; i < count; i++) hist[level[i * 4 + 3]]++;
    size_t above = 0;
    uint32_t t = 1;
    for (uint32_t a = 255; a > 0; a--) {
        above += hist[a];
        if (above >= target) {
            t = a;
            break;
        }
    }
    if (t >= kMipAlphaRef) return;  // the share is there already
    const uint32_t scale = std::min((kMipAlphaRef * 256 + t - 1) / t, kMaxBoost * 256);  // 8.8 fixed point, rounded up
    for (size_t i = 0; i < count; i++) level[i * 4 + 3] = uint8_t(std::min((level[i * 4 + 3] * scale + 128) >> 8, 255u));
}

}  // namespace

uint32_t MipLevelCount(uint32_t w, uint32_t h) {
    uint32_t n = 1;
    while (w > 1 || h > 1) {
        w = std::max(w / 2, 1u);
        h = std::max(h / 2, 1u);
        n++;
    }
    return n;
}

void BuildMipChain(const uint8_t* level0, uint32_t w, uint32_t h, std::vector<std::vector<uint8_t>>& out) {
    out.clear();
    if (!level0 || !w || !h) return;
    const size_t n0 = size_t(w) * h;
    uint8_t amin = 255, amax = 0;
    for (size_t i = 0; i < n0; i++) {
        amin = std::min(amin, level0[i * 4 + 3]);
        amax = std::max(amax, level0[i * 4 + 3]);
    }
    const bool varies = amin != amax;
    const size_t covered0 = varies ? Covered(level0, n0) : 0;
    // all of level 0 on one side of the reference: the mean stays there, nothing to keep
    const bool keep = varies && covered0 != 0 && covered0 != n0;
    std::vector<uint8_t> prev(level0, level0 + n0 * 4);
    for (uint32_t lw = w, lh = h; lw > 1 || lh > 1;) {
        uint32_t nw, nh;
        std::vector<uint8_t> next = Halve(prev, lw, lh, nw, nh, varies);
        if (keep) {
            const size_t count = size_t(nw) * nh;
            // the same share of texels as level 0, rounded up so a lone texel of a thin cut-out is not rounded away
            KeepCoverage(next, count, size_t((double(covered0) * double(count) + double(n0) - 1.0) / double(n0)));
        }
        prev = next;
        out.push_back(std::move(next));
        lw = nw;
        lh = nh;
    }
}

}  // namespace gpu
