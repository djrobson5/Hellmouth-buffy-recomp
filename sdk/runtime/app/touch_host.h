#pragma once
// The on-screen touch controls' owner (core/touch.h has the rules): one touch::Controls, locked, fed by the host's events, read by input::Poll for player 1's
// pad and by the renderer's ImGui frame for drawing. No SDL here: a host turns its events into these calls, so the same file builds everywhere.
#include <cstdint>

#include "core/input.h"
#include "core/touch.h"

namespace touchhost {

// host, window thread, before the first finger: the device has a touch screen; force shows them without one (a test, XBE_TOUCH_FORCE)
void SetDevice(bool touch_screen, bool force);
void SetScreen(float width, float height);  // the window's size in pixels, at the start and whenever it changes
void Finger(int64_t id, touch::Phase phase, float x, float y);  // window pixels, y down
void PadUsed();                              // a controller's button, or a stick past its dead zone
void SetMenuOpen(bool open);
bool TakeMenuRequest();                      // the menu button was tapped: the host opens the menu
void Sync();                                 // host loop: [touch] settings changed in the menu take effect
// the touch controls are on (a touch screen or forced, and not set to off): SDL's touch to mouse conversion must be off, and player 1 has a pad
bool Active();
void Merge(int port, input::Pad& pad);       // input::Poll: the fingers onto player 1's pad
void Draw();                                 // the renderer's ImGui frame (DrawOverlay), UiLock held: the shapes, nothing while they are hidden

}  // namespace touchhost
