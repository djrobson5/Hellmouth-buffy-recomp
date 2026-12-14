#pragma once
// Sound groups: a game sorts its sounds into numbered groups (xdk/sound_groups.h), and each group has its own gain, set by the player (a game's own
// [audio] sliders). No platform code, so that tools/checks/surround_check.cpp can run it on its own. The mixer (xdk/dsound.cpp) asks for a
// block's gains once with Begin and multiplies each voice's samples by the ramp from the gain at the start of the block to the gain at its end.
//
// Group 0 is "no group" and always 1. A group whose gain is 1 at both ends of a block is left alone, not multiplied by 1: with every gain at 1 (the
// default, and a game that sets no groups) the mix is what it was before there were groups, bit for bit.
#include <algorithm>
#include <cstdint>

namespace audio {

constexpr uint32_t kMaxSoundGroups = 16;  // group numbers 0 to 15
constexpr float kMaxGroupGain = 2.0f;     // a game may raise a group a little, not without end

// the gain each group has asked for, and the gain it had at the end of the last block
class SoundGroups {
public:
    SoundGroups() {
        std::fill(now_, now_ + kMaxSoundGroups, 1.0f);
        std::fill(want_, want_ + kMaxSoundGroups, 1.0f);
    }

    // the gain asked for; group 0 and a number that is not a group are ignored. It is reached over the next block (no step in the sound).
    void Set(uint32_t group, float gain) {
        if (group == 0 || group >= kMaxSoundGroups) return;
        want_[group] = std::clamp(gain, 0.0f, kMaxGroupGain);
    }
    float Asked(uint32_t group) const { return group < kMaxSoundGroups ? want_[group] : 1.0f; }

    // a block's gains: where each group was and where it ends up. Calling it moves the groups on to the end.
    struct Block {
        float from[kMaxSoundGroups], to[kMaxSoundGroups];
        // true when the group's samples must be multiplied (not when it is 1 at both ends)
        bool Scaled(uint32_t group) const { return from[group] != 1.0f || to[group] != 1.0f; }
        // the gain of frame i (0 first) of a block of `frames`: a straight line, the end gain at the last frame
        float At(uint32_t group, uint32_t i, uint32_t frames) const {
            const float a = from[group], b = to[group];
            if (a == b) return b;
            return i + 1 >= frames ? b : a + (b - a) * (float(i + 1) / float(frames));
        }
    };
    Block Begin() {
        Block b;
        for (uint32_t g = 0; g < kMaxSoundGroups; g++) {
            b.from[g] = now_[g];
            b.to[g] = want_[g];
            now_[g] = want_[g];
        }
        return b;
    }

private:
    float now_[kMaxSoundGroups], want_[kMaxSoundGroups];
};

}  // namespace audio
