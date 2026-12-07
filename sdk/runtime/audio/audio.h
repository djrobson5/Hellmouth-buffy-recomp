#pragma once
#include <cstdint>
#include <functional>

#include "audio/surround.h"

namespace audio {

constexpr uint32_t kRate = 48000;

// the platform output pulls interleaved float frames from render: channels is 2 (left, right) or 6 (front left, front right,
// centre, LFE, back left, back right), the speaker mode; it can change between calls when [audio] speakers changes
using Mixer = std::function<void(float* out, uint32_t frames, uint32_t channels)>;
void StartOutput(Mixer render);
// Windows: before a relaunch starts the next process, this one's sound thread lets go of the device and ends (1 s at most), so the
// next process's XAudio2 is the only one (issue #10: under Wine, it took nothing while the old process held the device)
void ReleaseForHandover();

}  // namespace audio
