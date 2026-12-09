// The game's shadows: [graphics] far_shadows (the distance up to which other characters cast one).
//
// The game draws a character's stencil shadow only when TLoadBalancer::Should_DrawShadows (0x1EE3A0) says so: yes when the balancer's byte
// at +4 or +6 is set (the player's), else when its distance at +0x20 (the nearer of the camera and the player) is within 350 units. 350.0
// is a constant (0x663CFC) that 19 other places read, so the function is hooked rather than the constant patched. ICharacter::Tick
// (0x14A666) is its only caller and keeps the answer in the character's TShadowInfo (+5, as "no shadow"), so a change of the setting
// shows from the next tick of each character.
#include <bit>

#include "app/app.h"
#include "core/log.h"
#include "kernel/kernel.h"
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
