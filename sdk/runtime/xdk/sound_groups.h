#pragma once
// A game's own sound groups, for what a game's sliders cover (audio/sound_groups.h has the gains). The mixer (xdk/dsound.cpp) multiplies each voice
// by the gain of the group it was put in; a voice nobody puts in a group is in group 0, whose gain is always 1, so a game that calls neither of these
// hears the mix it always did.
#include <cstdint>

#include "audio/sound_groups.h"

namespace xdk {

// The DirectSound buffer (the guest's IDirectSoundBuffer*, the pointer CreateSoundBuffer gave) is in this group from now on (0 to
// audio::kMaxSoundGroups - 1, anything else counts as 0). Call it each time a buffer is made, group 0 too: the title pools the guest's objects and
// the group of the sound before must not stay. Does nothing for a pointer that is no buffer.
void SetVoiceGroup(uint32_t buffer, uint32_t group);

// The gain of a group (0 to audio::kMaxGroupGain, 1 as the title made it). Reached within the next 10 ms block. Group 0 cannot be changed.
void SetSoundGroupGain(uint32_t group, float gain);

}  // namespace xdk
