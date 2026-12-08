// The end of the main 3D scene, for the renderer's passes over the finished picture (ambient occlusion, gpu::Backend::SceneDone).
//
// The game draws a frame as: its sectors and objects (TGameRender::RenderAllSectors, with the shadows and the transparent passes
// inside it), then the screen filters and the HUD and letterbox (TGO_PostRender), all on one back buffer and one depth buffer. The
// return of RenderAllSectors is where the 3D ends. It is reached from RenderSectorView, which calls itself for what is seen through
// a portal, so only the outermost return marks the end. The HUD's own small 3D view (CustomViewport_Render) never goes through it.
#include <bit>

#include "core/log.h"
#include "game/widescreen.h"
#include "gpu/backend.h"
#include "kernel/kernel.h"
#include "xdk/d3d8.h"
#include "xdk/hle.h"

namespace {

// UTRendState / D3DXMATRIX mCamera2Screen: the projection View_InternalSetup builds (D3DXMatrixPerspectiveOffCenterLH from the
// clip state's near and far, after the widescreen hook has widened the field of view) and passes to CD3DMatrixState::SetProjectionMatrix,
// so the matrix the vertex programs' depth came from. UTClipState::clipState +0xB0 and +0xB4 are the near and far it was built from.
constexpr uint32_t kCamera2Screen = 0x00835D68, kClipNear = 0x007F4268, kClipFar = 0x007F426C;

float F(uint32_t va) { return std::bit_cast<float>(kernel::R32(va)); }

// the main view's camera as the game has it now; false when what is in memory isn't a perspective projection
bool ReadProjection(gpu::SceneProjection& p) {
    p.m11 = F(kCamera2Screen + 4 * 0);
    p.m22 = F(kCamera2Screen + 4 * 5);
    p.m31 = F(kCamera2Screen + 4 * 8);
    p.m32 = F(kCamera2Screen + 4 * 9);
    p.m33 = F(kCamera2Screen + 4 * 10);
    p.m43 = F(kCamera2Screen + 4 * 14);
    // m33 = f / (f - n) and m43 = -n f / (f - n), so n = -m43 / m33 and f = n m33 / (m33 - 1)
    if (!(p.m11 > 0 && p.m22 > 0 && p.m33 > 1.0f && p.m43 < 0)) return false;
    p.z_near = -p.m43 / p.m33;
    p.z_far = p.z_near * p.m33 / (p.m33 - 1.0f);
    return p.z_near > 0 && p.z_far > p.z_near;
}

int g_sector_depth = 0;
uint64_t g_marks = 0, g_skipped = 0;

}  // namespace

// TGameRender::RenderAllSectors (thiscall): the main scene's last draw is behind it when the outermost one returns
X86_EXTERN_FUNC(__imp__sub_0008F4B0);
X86_FUNC(sub_0008F4B0) {
    struct Depth {
        Depth() { g_sector_depth++; }
        ~Depth() { g_sector_depth--; }
    } depth;
    __imp__sub_0008F4B0(ctx, base);
    if (g_sector_depth != 1 || !InLevel() || g_custom_viewport || gpu::g_movie) return;
    gpu::SceneProjection p;
    if (!ReadProjection(p)) {
        if (!g_skipped++) LOGW("scene: no perspective projection at the end of the scene, no mark");
        return;
    }
    if (!g_marks++)
        LOGI("scene: first end of the main scene, projection m11 %.4f m22 %.4f m31 %.4f m32 %.4f, near %.4f far %.1f (the clip state's: %.4f %.1f)",
             p.m11, p.m22, p.m31, p.m32, p.z_near, p.z_far, F(kClipNear), F(kClipFar));
    d3d::SceneDone(p);
}
