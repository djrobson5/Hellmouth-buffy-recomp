#pragma once
// Ambient occlusion over the finished 3D scene (Vulkan, gpu/vk.cpp VkBackend::SceneDone): the passes' HLSL, and the numbers the
// look is made of. "Contact shading": a short radius, so it darkens where surfaces meet (wall bases, under props, at a character's
// feet) and does not shade whole rooms.
//
// Three full screen passes on the depth buffer the scene drew, all at the render target's size:
//   aomain    a ring of taps around each pixel; the occlusion A (0 none, 1 most) into an R8 image
//   blurmain  A blurred along x, weighted by how near in depth the pixels are (so it stops at edges)
//   applymain A blurred along y, turned into a grey that is multiplied into the colour target (a blend, so the picture is not read)
// The positions are rebuilt from the depth buffer and gpu::SceneProjection: Direct3D's depth is d = m33 + m43 / z for a point z in
// front of the camera, so z = m43 / (d - m33), and the view x and y follow from the pixel's place in the picture.
#include <cstdint>

namespace gpu::ao {

// the world radius, in the game's units. A unit is about an inch: Buffy's model is 65 units from her feet to the top of her head
// (the vertex positions of her skinned meshes, bind pose), so 12 units is about 30 cm, a fifth of her height: a wall's foot is
// shaded about as far up as her knee, and a crease between two crates a hand wide. Wider gives the soft room shading of modern
// ambient occlusion, which is not the look chosen for this game.
inline constexpr float kRadius = 12.0f;
// the occlusion at its strongest (a tight crease, strength 100) darkens by this share; the menu's strength is the share of that
inline constexpr float kMaxDarken = 0.7f;
// AO fades out from the camera's distance in units: the screen radius is a few pixels there, and the depth buffer's steps are
// as wide as the radius
inline constexpr float kFadeStart = 1500.0f;

// strength 0 to 1, the debug view (0 off, 1 the term at full strength, 2 as it is applied)
inline constexpr const char* kHlsl = R"(
cbuffer B : register(b1) {
    float4 cam;   // m11, m22, m31, m32
    float4 dep;   // m33, m43, width, height (pixels)
    float4 opt;   // radius, strength 0..1, debug, distance fade start
    float4 blur;  // the blur's step in pixels: x, y (one of them 0), max darkening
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
// the view space position of the pixel q (a pixel's centre), with z in front of the camera: x right, y up
float3 ViewPos(int2 q, float z) {
    float2 ndc = float2((q.x + 0.5) / dep.z * 2 - 1, 1 - (q.y + 0.5) / dep.w * 2);
    return float3((ndc.x - cam.z) * z / cam.x, (ndc.y - cam.w) * z / cam.y, z);
}
bool Sky(float d) { return d >= 0.99999; }

float aomain(O i) : SV_Target {
    int2 p = int2(i.p.xy);
    float d = Depth(p);
    if (Sky(d)) return 0;
    float zc = LinZ(d);
    float fade = 1 - smoothstep(opt.w, opt.w * 2, zc);
    // the radius on screen, in pixels (cam.x * width / 2 pixels at z 1); few pixels: too coarse to shade, fades out; many (close):
    // held to a share of the picture's height, which only weakens the shading
    float rpx = opt.x * cam.x * dep.z * 0.5 / zc;
    fade *= smoothstep(0.0025, 0.006, rpx / dep.w);
    rpx = min(rpx, 0.07 * dep.w);
    if (fade <= 0) return 0;
    float3 P = ViewPos(p, zc);
    // the surface's normal from the nearer neighbour in depth on each axis, so that it holds along an edge; pointing at the camera
    int2 l = p + int2(-1, 0), r = p + int2(1, 0), u = p + int2(0, -1), b = p + int2(0, 1);
    float zl = LinZ(Depth(l)), zr = LinZ(Depth(r)), zu = LinZ(Depth(u)), zb = LinZ(Depth(b));
    float3 dx = abs(zl - zc) < abs(zr - zc) ? P - ViewPos(l, zl) : ViewPos(r, zr) - P;
    float3 dy = abs(zu - zc) < abs(zb - zc) ? P - ViewPos(u, zu) : ViewPos(b, zb) - P;
    float3 N = cross(dx, dy);
    float nl = length(N);
    if (nl < 1e-6) return 0;
    N /= nl;
    if (dot(N, P) > 0) N = -N;
    // a 4 x 4 ordered pattern turns the ring from pixel to pixel; the blur takes it out
    uint2 c = uint2(p) & 3;
    uint cell = ((c.x ^ c.y) & 1) * 8 + (c.y & 1) * 4 + (((c.x >> 1) ^ (c.y >> 1)) & 1) * 2 + ((c.y >> 1) & 1);
    float turn = float(cell) * (6.2831853 / 16.0);
    float jitter = float((cell * 5) & 15) / 16.0;
    float R = opt.x;
    float occ = 0;
    for (int k = 0; k < 12; k++) {
        float a = float(k) * 2.3999632 + turn;
        float rr = sqrt((float(k) + 0.5 + jitter * 0.5) / 12.0) * rpx;
        int2 q = p + int2(round(float2(cos(a), sin(a)) * rr));
        float ds = Depth(q);
        if (Sky(ds)) continue;
        float3 v = ViewPos(q, LinZ(ds)) - P;
        float d2 = dot(v, v);
        // above the surface's plane, by more than the depth buffer's own steps and the normal's error; nearer than the radius
        float up = max(dot(N, v) - 0.003 * zc, 0) * rsqrt(d2 + 1e-4);
        occ += saturate((up - 0.1) / 0.9) * saturate(1 - d2 / (R * R));
    }
    return saturate(occ / 12.0 * 2.0) * fade;
}

float Blurred(int2 p) {
    float zc = LinZ(Depth(p));
    float sum = 0, wsum = 0;
    for (int k = -3; k <= 3; k++) {
        int2 q = clamp(p + int2(round(blur.xy * float(k))), int2(0, 0), int2(dep.z, dep.w) - 1);
        float w = float(4 - abs(k)) * exp(-abs(LinZ(Depth(q)) - zc) / (0.02 * zc + 2));
        sum += prev.Load(int3(q, 0)) * w;
        wsum += w;
    }
    return sum / wsum;
}
float blurmain(O i) : SV_Target { return Blurred(int2(i.p.xy)); }

// multiplied into the picture (the blend is dst * this), or with debug > 0 the grey itself over it
float4 applymain(O i) : SV_Target {
    float A = Blurred(int2(i.p.xy));
    float v = opt.z == 1 ? 1 - A : 1 - blur.z * opt.y * A;
    return float4(v, v, v, 1);
}
)";

}  // namespace gpu::ao
