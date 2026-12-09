#pragma once
#include <mutex>

#include "gpu/backend.h"
#include "gpu/state.h"

namespace d3d {

gpu::State& State();
std::recursive_mutex& Lock();
// Blocks until the next vertical blank has run (its count, event and the title's callback), or max_ms. For titles
// that wait for a blank by calling Sleep(0) in a loop: the thread sleeps instead of spinning a core.
void WaitVBlank(int max_ms);
// the transforms a title stored in the device itself (inlined SetTransform), into the renderer: what the
// library's state flush would load (a title's own override of that flush calls it)
void TakeDeviceTransforms();
// a game's mark that its main 3D scene is drawn (Backend::SceneDone): what it pushed itself comes first, then the backend is told
// in order with the draws. For a game's own hook, from the thread that draws.
void SceneDone(const gpu::SceneProjection& p);
// a game's mark that it begins (alpha 1 to 255) or ends (0) the drawing of its shadow fade (Backend::ShadowFade): the draws the title pushed
// itself come first, so the quad is drawn between the two. For a game's own hook, from the thread that draws.
void ShadowFade(uint32_t alpha, const gpu::SceneProjection& p);
// a game's mark of how its HUD is placed (gpu::State::screen_hud), carried with the draws after it: they read it however far behind
// the game's thread the renderer is. 0 puts the state back. For a game's own hook, from the thread that draws.
void SetScreenHud(uint32_t mode);

}  // namespace d3d
