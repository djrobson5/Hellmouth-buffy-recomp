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

}  // namespace audio
