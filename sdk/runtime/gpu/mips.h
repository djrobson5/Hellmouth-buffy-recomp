#pragma once
// Mip chains made on the CPU for a texture the game ships with one level (Settings: [graphics] generate_mips).
// Shared by the Vulkan and Direct3D 12 renderers, and free of anything else of the runtime so a check can build it alone.
#include <cstdint>
#include <vector>

namespace gpu {

// Textures smaller than this on either side keep their one level: the HUD's and the fonts' strips are 32 texels on one side
constexpr uint32_t kMipMinSide = 64;

// the levels of a w x h texture down to 1 x 1, level 0 included
uint32_t MipLevelCount(uint32_t w, uint32_t h);

// Level 0 (4 bytes a texel with alpha in the fourth, as BGRA8 or RGBA8, rows tightly packed) into the levels below it:
// out[0] is level 1, and the last is 1 x 1. Each level is a 2 x 2 box of the one above (the last row or column repeated
// where a side is odd or is already 1).
//   Colour is weighted by alpha (plus a small floor, 8 of 255), so the black or grey behind a cut-out's transparent texels
//   does not seep into its edge. Only a texture whose alpha varies is weighted; an opaque one is a plain mean.
//   Alpha coverage: for a texture whose alpha varies, each level's alpha is scaled up (never down, at most 4x, and
//   clamped to 255) until as large a share of its texels as level 0's is above kMipAlphaRef, so an alpha tested cut-out (a
//   fence, leaves) does not thin out and vanish with distance. A level 0 with every texel on one side of kMipAlphaRef is
//   left alone: the mean stays on that side too.
void BuildMipChain(const uint8_t* level0, uint32_t w, uint32_t h, std::vector<std::vector<uint8_t>>& out);

// what the renderers count while they use chains, logged by LogMipStats (texture.cpp) every 600 presents while it changes
struct MipStats {
    uint64_t made = 0, remade = 0, levels = 0;  // chains made for a new texture, made again for changed bytes or palette, levels in them
    uint64_t full = 0, full_filtered = 0, flat = 0;  // draws that bound one: through its whole chain (with the mip filter on), through level 0 alone
    uint64_t logged_at = 0;
    double ms = 0, ms_max = 0;  // spent making chains, the longest one
};

// the alpha the coverage is kept at: the game's alpha tests use references of 0 to 0x7F; the highest is the one a thin
// cut-out loses its texels at first
constexpr uint32_t kMipAlphaRef = 0x80;

}  // namespace gpu
