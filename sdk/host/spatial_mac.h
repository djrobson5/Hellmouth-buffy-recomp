#pragma once
// "Spatial headphones" ([audio] speakers = "headphones", Mac only): the game's 5.1 mix (front left, front right, centre, LFE, back left,
// back right, interleaved) played as binaural sound for headphones by Apple's AUSpatialMixer, which is rendered here by hand, block by
// block, from the output thread. Nothing here starts a sound device: the unit has no output of its own.
#include <cstdint>
#include <string>

namespace audio::spatial {

struct Unit;

// What the mixer's output gets before the clip: the spatial mixer plays hotter than plain stereo (about 1.5 dB for stereo content and
// 2 to 4 dB for a mix with sound behind), so a fixed trim brings stereo-like sound back to about plain stereo's level (tools/checks/spatial_check.cpp
// measures the gap it leaves).
constexpr float kTrimDb = -1.5f;

// Makes the unit for 6 channels in at rate Hz (48000), 2 out. nullptr and the reason in *why if it can't be made.
Unit* Create(uint32_t rate, std::string* why = nullptr);
// frames of 5.1 (in6, interleaved) to frames of binaural stereo (out2, interleaved): the unit, the trim, then a soft clip on each
// channel (the mixer's own is before the unit, so this one keeps the output under 1). Any number of frames. False if the unit failed
// to render; out2 then holds a plain stereo fold down of the 5.1 so there is still sound.
bool Process(Unit* u, const float* in6, float* out2, uint32_t frames);
void Destroy(Unit* u);

}  // namespace audio::spatial
