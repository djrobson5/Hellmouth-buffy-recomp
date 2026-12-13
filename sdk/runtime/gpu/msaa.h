// Anti-aliasing (MSAA, [graphics] anti_aliasing) for the Vulkan renderer: the rules that need no Vulkan call, so that
// tools/checks/check_msaa.sh can run them with no window or GPU, and the one pass shader the multisampled twin needs. Direct3D 12 does the
// same by its own calls (d3d12.cpp PickSamples); the design is the same in both, and the Vulkan side of it is described at gpu/vk.cpp WantMs.
#pragma once
#include <cstdint>

namespace gpu::msaa {

// A sample count a multisampled target may have, as the setting gives it: 0 off, then 2, 4 or 8. A count is the number of samples and
// also its bit in Vulkan's VkSampleCountFlags (1, 2, 4, 8, 16, ...), so a set of counts is a mask of them.

// The count to draw with: the setting `want`, lowered to the highest of 8, 4 and 2 that `supported` holds and that is not above it (the
// card may not take 8, MoltenVK on some Apple GPUs does not); 1 (anti-aliasing off) when there is none, or the setting asks for none.
inline constexpr uint32_t Pick(uint32_t want, uint32_t supported) {
    if (want < 2) return 1;
    for (uint32_t n = want > 8 ? 8 : want; n >= 2; n--) {
        const bool power_of_two = (n & (n - 1)) == 0;
        if (power_of_two && (supported & n)) return n;
    }
    return 1;
}

// The counts a card takes for the frame's targets: the ones every list given has. Each list is a mask of counts, from the device's limits
// (framebuffer colour, depth and stencil sample counts) and from what it says of the formats and usages the targets are made with
// (vkGetPhysicalDeviceImageFormatProperties). Counts of 1 and past 8 are not offered: 1 is the plain target, and nothing above 8 is asked for.
inline constexpr uint32_t Supported(uint32_t colour_limit, uint32_t depth_limit, uint32_t stencil_limit, uint32_t colour_format, uint32_t depth_format) {
    return colour_limit & depth_limit & stencil_limit & colour_format & depth_format & (2u | 4u | 8u);
}

// A multisampled colour target drawn into by a pass that reads the plain one (what carries pixels the CPU, a copy or a pass wrote into
// the plain target over to the twin: gpu/vk.cpp ReadyMs): every sample of the pixel takes the plain target's pixel. The pixel shader runs
// once a pixel, the full screen triangle covers every sample of it, and the output goes to all of them. HLSL, as the other passes are;
// Direct3D 12's pass is this text (gpu/common.cpp kMsUpHlsl).
inline constexpr const char* kUpHlsl = R"(
Texture2D<float4> img : register(t0);
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 t = float2((id << 1) & 2, id & 2);
    return float4(t * float2(2, -2) + float2(-1, 1), 0, 1);
}
float4 psmain(float4 p : SV_Position) : SV_Target { return img.Load(int3(p.xy, 0)); }
)";

}  // namespace gpu::msaa
