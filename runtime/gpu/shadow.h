#pragma once
// Soft shadow edges (Vulkan, gpu/vk.cpp VkBackend::SoftShadowFade): the passes' HLSL, and the numbers the look is made of.
//
// The game draws a character's shadow with the stencil buffer: the shadow volumes of every caster add to it (z pass), and then one
// full screen quad of black at about a third of an alpha darkens every pixel where the stencil is not 0, and sets it back to 0. The
// edge of that is as hard as the stencil: one pixel is shadow and the next is not, and it steps along a slope. With "Soft shadow
// edges" the quad is not drawn. Three full screen passes take its place, so that the shadow is as dark as before inside and its edge
// goes from shadow to light over a few pixels:
//   maskmain   1 where the stencil is not 0, into an R8 image (the stencil test does the work; the stencil is set back to 0 here)
//   blurmain   the mask blurred along x, weighted by how near in depth the pixels are (so that it stops at an edge of the scene)
//   applymain  the mask blurred along y, turned into a grey (1 - alpha * mask) that is multiplied into the colour target, as the
//              quad's blend (source alpha over black) does: dst * (1 - alpha) where the mask is 1
// The depth is the scene's depth when the quad is drawn: the world (the characters come after the shadows), which is what the
// shadows fall on. Depth values are read through the projection as in gpu/ao.h.
#include <cstdint>

#include "gpu/state.h"

namespace gpu::shadow {

// The reach of the blur on each side of the edge, in pixels of a 480 line picture. It is scaled with the picture's height, so that
// the same share of the picture is blurred at any render scale. 0 is a hard edge as before; 2 is an edge that goes from dark to
// light over about 4 to 5 pixels of 480 lines. The one number to change to make the edge softer or sharper.
inline constexpr float kEdgeWidth = 2.0f;
// the most taps on each side of a pixel: a wider reach (larger pictures) takes wider steps, and not more taps
inline constexpr int kMaxTaps = 8;
// A neighbour counts less the further its depth is from the pixel's: exp(-|dz| / (kDepthRelative * z + kDepthAbsolute)), in game
// units. A floor seen at a slant changes depth by several units from one pixel to the next at a distance; a wall in front of it by
// many more.
inline constexpr float kDepthRelative = 0.05f;
inline constexpr float kDepthAbsolute = 4.0f;

inline constexpr const char* kHlsl = R"(
cbuffer B : register(b1) {
    float4 dep;   // m33, m43, width, height (pixels)
    float4 opt;   // alpha 0..1 (the quad's), reach in pixels, step in pixels, taps on each side
    float4 dir;   // the blur's direction x, y (one of them 0), depth tolerance relative, absolute
};
Texture2D<float> zbuf : register(t0);
Texture2D<float> prev : register(t1);
struct O { float4 p : SV_Position; float2 uv : TEXCOORD0; };
O vs(uint id : SV_VertexID) {
    O o;
    o.uv = float2((id << 1) & 2, id & 2);
    o.p = float4(o.uv * float2(2, -2) + float2(-1, 1), 0, 1);
    return o;
}
float Depth(int2 q) {
    q = clamp(q, int2(0, 0), int2(dep.z, dep.w) - 1);
    return zbuf.Load(int3(q, 0));
}
float LinZ(float d) { return dep.y / (d - dep.x); }

// drawn where the stencil test passes (stencil not 0)
float maskmain(O i) : SV_Target { return 1.0; }

float Blurred(int2 p) {
    float zc = LinZ(Depth(p));
    float tol = dir.z * zc + dir.w;
    int taps = int(opt.w);
    float sum = 0, wsum = 0;
    for (int k = -taps; k <= taps; k++) {
        float off = float(k) * opt.z;
        int2 q = clamp(p + int2(round(dir.xy * off)), int2(0, 0), int2(dep.z, dep.w) - 1);
        float w = max(1.0 - abs(off) / (opt.y + opt.z), 0.0) * exp(-abs(LinZ(Depth(q)) - zc) / tol);
        sum += prev.Load(int3(q, 0)) * w;
        wsum += w;
    }
    return sum / wsum;
}
float blurmain(O i) : SV_Target { return Blurred(int2(i.p.xy)); }

// multiplied into the picture (the blend is dst * this)
float4 applymain(O i) : SV_Target {
    float v = 1.0 - opt.x * Blurred(int2(i.p.xy));
    return float4(v, v, v, 1);
}
)";

// Whether a draw is the game's fade quad, by what it is drawn with (checked by the backend while the game has said it begins its fade, and
// by the headless harness's null backend, which counts them): four vertices (a quad list), the stencil test "0 less than the stencil"
// that replaces the stencil with 0 where it passes, source alpha over (inverse source alpha). The depth function and write masks are not
// checked: the begin and end marks around Context_ShadowFade already confine the test to the fade's own draws.
// D3DCMP_LESS 0x201, D3DSTENCILOP_REPLACE 0x1E01, D3DBLEND_SRCALPHA 0x302, D3DBLEND_INVSRCALPHA 0x303.
inline bool IsFadeQuad(const State& s, uint32_t count) {
    const auto simple = [&](uint32_t method) { return s.simple[method >> 2]; };
    return count == 4 && s.rs[kRsStencilEnable] != 0 && simple(kMStencilFunc) == 0x201 && (simple(kMStencilRef) & 0xFF) == 0 &&
           simple(kMStencilPass) == 0x1E01 && simple(kMBlendEnable) != 0 && simple(kMSrcBlend) == 0x302 && simple(kMDestBlend) == 0x303;
}

// what the passes are given, for one fade: the picture's height sets the reach (kEdgeWidth at 480 lines), the taps and their step
struct Blur {
    float reach = 0;  // pixels, each side
    float step = 1;   // pixels between taps
    int taps = 0;     // each side
};
inline Blur BlurFor(uint32_t height_pixels) {
    Blur b;
    b.reach = kEdgeWidth * float(height_pixels) / 480.0f;
    if (b.reach <= float(kMaxTaps)) {
        b.step = 1.0f;
        b.taps = int(b.reach + 0.999f);
    } else {
        b.step = b.reach / float(kMaxTaps);
        b.taps = kMaxTaps;
    }
    return b;
}

}  // namespace gpu::shadow
