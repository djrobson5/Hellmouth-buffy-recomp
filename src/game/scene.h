// The main 3D view's camera, for the game's hooks that tell the renderer about it (scene.cpp, shadows.cpp).
#pragma once
#include "gpu/backend.h"

// the main view's camera as the game has it now (mCamera2Screen, which View_InternalSetup builds); false when what is in memory isn't a
// perspective projection
bool ReadScenePerspective(gpu::SceneProjection& p);
