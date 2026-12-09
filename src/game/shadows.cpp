// The game's shadows: [graphics] far_shadows (the distance up to which other characters cast one) and [graphics] soft_shadows (the
// renderer's own passes in place of the shadow fade quad).
//
// The game draws a character's stencil shadow only when TLoadBalancer::Should_DrawShadows (0x1EE3A0) says so: yes when the balancer's byte
// at +4 or +6 is set (the player's), else when its distance at +0x20 (the nearer of the camera and the player) is within 350 units. 350.0
// is a constant (0x663CFC) that 19 other places read, so the function is hooked rather than the constant patched. ICharacter::Tick
// (0x14A666) is its only caller and keeps the answer in the character's TShadowInfo (+5, as "no shadow"), so a change of the setting
// shows from the next tick of each character.
#include <algorithm>
#include <bit>

#include "app/app.h"
#include "core/log.h"
#include "game/scene.h"
#include "gpu/backend.h"
#include "kernel/kernel.h"
#include "xdk/d3d8.h"
#include "xdk/hle.h"

namespace {

// Should_DrawShadows says yes up to this distance in game units (about 25 metres; a unit is about an inch, Buffy is 65 tall) instead
// of the game's 350
constexpr float kFarShadowDistance = 1000.0f;

}  // namespace

// TLoadBalancer::Should_DrawShadows (thiscall, returns the bool in al)
X86_EXTERN_FUNC(__imp__sub_001EE3A0);
X86_FUNC(sub_001EE3A0) {
    const uint32_t balancer = ctx.ecx;
    __imp__sub_001EE3A0(ctx, base);
    if ((ctx.eax & 0xFF) || !app::Get().far_shadows) return;
    if (std::bit_cast<float>(kernel::R32(balancer + 0x20)) <= kFarShadowDistance) {
        ctx.eax = (ctx.eax & ~0xFFu) | 1;
        LOG_FIRST(1, "shadows: a character between 350 and %.0f units gets a shadow (far_shadows)", kFarShadowDistance);
    }
}

// The shadow fade. Context_ShadowFade (TIF_EngineAPI_Implement, 0x1A410, thiscall: bool enable, float alpha) draws, once for each group of
// casters of one strength, one black quad over the whole 640 x 480 frame, 2D, with its alpha at a byte of the colour (ftol(alpha * 255): 89 for
// the usual 0.35), blended as source alpha over, where the stencil buffer is not 0 (the volumes the casters' draws left), and sets the stencil
// back to 0 there. Nothing else in the game uses the stencil. With [graphics] soft_shadows on, the renderer is told in order with the draws
// when the fade begins (with the byte and the camera the shadows were drawn in) and when it ends, and may draw the quad as passes with a soft
// edge instead (gpu/shadow.h); a renderer that does not, draws the quad as the game asked. The game may leave the function without drawing
// (shadows off in its options), hence the second mark.
X86_EXTERN_FUNC(__imp__sub_0001A410);
X86_FUNC(sub_0001A410) {
    const bool enable = (kernel::R32(ctx.esp + 4) & 0xFF) != 0;
    const float alpha = std::bit_cast<float>(kernel::R32(ctx.esp + 8));
    const uint32_t byte = uint32_t(std::clamp(int(alpha * 255.0f), 0, 255));
    gpu::SceneProjection p;
    const bool told = enable && byte && app::Get().soft_shadows && ReadScenePerspective(p);
    if (told) d3d::ShadowFade(byte, p);
    __imp__sub_0001A410(ctx, base);
    if (told) d3d::ShadowFade(0, gpu::SceneProjection{});
}
