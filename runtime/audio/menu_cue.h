#pragma once
// The sounds of the in-game menu, by name. The menu's model (app/menu_model.h) says which one an event calls for; audio/menu_sound.h
// makes and plays them. Plain values, so both sides and their checks can use them anywhere.
#include <cstdint>

namespace audio {

enum class MenuCue : uint8_t {
    None,
    Move,    // focus moved to the next or previous row, slot, button
    Edge,    // refused: the end of a list, a key that can't be used, nothing to change
    Adjust,  // a slider or a choice stepped; its pitch follows a 0..1 value
    On,      // a switch went on
    Off,     // a switch went off, a wait ended, a key was taken away, back out of a screen
    Page,    // another page
    Select,  // a row opened (the key list) or an entry looked at
    Open,    // the menu opened
    Close,   // the menu closed
    Dialog,  // a question came up
    Listen,  // the menu waits for a key
    Bound,   // a key was taken, a question answered yes
    kCount
};

}  // namespace audio
