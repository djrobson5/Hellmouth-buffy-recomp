#pragma once
// The master volume ([audio] volume), with no platform code so that tools/checks/surround_check.cpp can run it on its own. Both sound outputs (xaudio2.cpp,
// host/audio_sdl.cpp) call VolumeStage::Apply once on each finished block, after the game's mix, the speaker layout and the menu's sounds, so the two
// cannot differ.
//
// 100 % leaves the block as it is, bit for bit. Below that the gain is plain: every sample times percent / 100. Above it (up to 200 %) the gain is
// followed by a soft limiter: a sample whose size is up to kLimiterKnee after the gain is kept, and the rest is bent smoothly towards 1 (the curve of
// the mixer's own soft clip, dsound.cpp, and of spatial_mac.cpp), so a boost cannot crackle: the output is never above full scale.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>

namespace audio {

constexpr uint32_t kMaxVolumePercent = 200;
constexpr float kLimiterKnee = 0.8f;

// the gain of [audio] volume, a whole percentage (above 200 counts as 200)
inline float VolumeGain(uint32_t percent) { return float(std::min(percent, kMaxVolumePercent)) / 100.0f; }

// What the limiter does to one sample: |v| up to the knee as it is; above it, knee + (1 - knee) * tanh((|v| - knee) / (1 - knee)), which leaves the
// knee at the same slope as before it (1), rises all the way and stays under 1 however loud v is. Odd: a negative sample bends as a positive one does.
inline float SoftLimit(float v) {
    constexpr float kHeadroom = 1.0f - kLimiterKnee;
    const float x = std::fabs(v);
    return x > kLimiterKnee ? std::copysign(kLimiterKnee + kHeadroom * std::tanh((x - kLimiterKnee) / kHeadroom), v) : v;
}

// The volume of one output thread: the gain now and the gain asked for. A change of volume is not a step in the sound (that would click): the gain
// moves in a straight line to the new one over the block that sees the change (10 ms).
class VolumeStage {
public:
    explicit VolumeStage(uint32_t percent = 100) : gain_(VolumeGain(percent)), target_(gain_), percent_(std::min(percent, kMaxVolumePercent)) {}

    // [audio] volume as the setting has it now; true when it is not the volume asked for before (for the log's line)
    bool Set(uint32_t percent) {
        percent = std::min(percent, kMaxVolumePercent);
        if (percent == percent_) return false;
        percent_ = percent;
        target_ = VolumeGain(percent);
        return true;
    }
    uint32_t Percent() const { return percent_; }

    // frames of interleaved samples, any number of channels, the same gain on every channel
    void Apply(float* buf, uint32_t frames, uint32_t channels) {
        if (gain_ == target_) {
            if (gain_ == 1.0f) return;  // 100 %: nothing, not a multiplication by 1
            const size_t n = size_t(frames) * channels;
            if (gain_ > 1.0f)
                for (size_t i = 0; i < n; i++) buf[i] = SoftLimit(buf[i] * gain_);
            else
                for (size_t i = 0; i < n; i++) buf[i] *= gain_;
            return;
        }
        const float from = gain_, step = (target_ - from) / float(std::max(frames, 1u));
        for (uint32_t f = 0; f < frames; f++) {
            const float g = f + 1 == frames ? target_ : from + step * float(f + 1);
            float* p = buf + size_t(f) * channels;
            for (uint32_t c = 0; c < channels; c++) p[c] = g > 1.0f ? SoftLimit(p[c] * g) : p[c] * g;
        }
        gain_ = target_;
    }

private:
    float gain_, target_;
    uint32_t percent_;
};

}  // namespace audio
