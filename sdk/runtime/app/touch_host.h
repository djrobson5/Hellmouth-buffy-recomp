#pragma once
// The on-screen touch controls' owner (core/touch.h has the rules): one touch::Controls, locked, fed by the host's events, read by input::Poll for player 1's
// pad and by the renderer's ImGui frame for drawing. No SDL here: a host turns its events into these calls, so the same file builds everywhere.
#include <cstdint>

#include "core/input.h"
#include "core/settings_file.h"
#include "core/touch.h"

namespace touchhost {

// host, window thread, before the first finger: the device has a touch screen; force shows them without one (a test, XBE_TOUCH_FORCE)
void SetDevice(bool touch_screen, bool force);
void SetScreen(float width, float height);  // the window's size in pixels, at the start and whenever it changes
void Finger(int64_t id, touch::Phase phase, float x, float y);  // window pixels, y down
void PadUsed();                              // a controller's button, or a stick past its dead zone
void ReleaseAll();                           // every finger lets go: the window lost the focus, the app went to the background (any thread)
void SetMenuOpen(bool open);
bool TakeMenuRequest();                      // the menu button was tapped: the host opens the menu
void Sync();                                 // host loop: [touch] settings changed in the menu take effect
// the touch controls are on (a touch screen or forced, not set to off, and the renderer has a UI to draw them with: app::g_ui_ready): SDL's touch to mouse conversion must be off, and player 1 has a pad
bool Active();
// the controls can be active on this run at all: on Android, or with XBE_TOUCH_FORCE=1. Where they never can (a Mac or PC), the menu and --describe-settings
// leave [touch] out (Unavailable says so of a setting); the settings list and the file have it everywhere
bool Possible();
bool Unavailable(const cfg::Desc& d);
void Merge(int port, input::Pad& pad);       // input::Poll: the fingers onto player 1's pad
void Draw();                                 // the renderer's ImGui frame (DrawOverlay), UiLock held: the shapes, nothing while they are hidden

}  // namespace touchhost
