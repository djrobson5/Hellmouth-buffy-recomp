#pragma once
// The in-game menu's sounds (audio/menu_cue.h names them): made once at start from recipes, a few oscillators and band-passed noise, with
// no sound file anywhere, and mixed over what the output is playing. The menu's model says which cue an event calls for (app/menu_model.h);
// the painter calls Play; each output (sdk/host/audio_sdl.cpp, audio/xaudio2.cpp) calls Mix for each piece it sends, after the game's mix
// or its silence, whether the game is held or not: the close sound plays as the game resumes.
//
// The recipes are those of the approved mock (~/Projects/Buffy-steps/menu-look/spec/mock.dc.html, `sfx`, `tone`, `sweep`): a sine or
// triangle oscillator whose frequency and gain move exponentially (the gain from 0.0001 up to its value in 8 ms, then down to 0.0001 at
// the end), and white noise through a band-pass filter (Q 3) that sweeps in frequency, with the gain rising to its value in 30% of the
// time. The noise comes from a fixed seed, so the buffers are the same every time.
#include <cstdint>
#include <vector>

#include "audio/menu_cue.h"

namespace audio::menu_sound {

// Makes the buffers (once; later calls do nothing). The sound threads call it as they start; Mix does too, if they did not.
void Init();

// Any thread, with no lock and no allocation. `value` (0..1) is the pitch of Adjust, 420 + value * 700 Hz, as the mock has it; others ignore it.
void Play(MenuCue cue, float value = 0);

// The audio thread: adds the cues now playing to `out`, `frames` interleaved frames of `channels`. A cue is one channel for the front left
// and right alike: on a stereo output both, on 5.1 the front pair (channels 0 and 1; the centre, the LFE and the back are left alone),
// on spatial headphones, which reach the device as stereo, both. The sum is held to -1..1 only where a cue plays; with no cue playing
// `out` is not touched.
void Mix(float* out, uint32_t frames, uint32_t channels);

// ---- for the check ----
// The recipe's sound as a fresh mono buffer at audio::kRate (Init's are these). For Adjust, `value` picks the pitch.
std::vector<float> Synthesize(MenuCue cue, float value = 0);
// Init's buffers, the ones Mix plays. Adjust is a table of kAdjustSteps pitches; `value` picks the nearest.
const std::vector<float>& Buffer(MenuCue cue, float value = 0);
constexpr int kAdjustSteps = 64;
// the cues Mix has started since the process began (any thread)
uint64_t Started();

}  // namespace audio::menu_sound
