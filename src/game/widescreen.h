// What widescreen.cpp knows about the frame being drawn, for the game's other hooks (scene.cpp).
#pragma once

// TGameManagerImplementation::MapSet has run: a level is on (each level, and the front end, is its own process)
bool InLevel();
// inside TGORender::CustomViewport_Render: the HUD's small 3D view of an item, not the scene
extern bool g_custom_viewport;
