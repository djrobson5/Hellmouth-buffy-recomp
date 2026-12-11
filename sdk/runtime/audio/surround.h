#pragma once
// The 5.1 mix's speaker gains, with no platform code so that tools/checks/surround_check.cpp can run them on their own.
// Speaker order is the output's: front left, front right, centre, LFE, back left, back right (SDL's and XAudio2's).
#include <algorithm>
#include <cmath>

namespace audio {

constexpr unsigned kMaxChannels = 6;

struct FrontRear {
    float front, rear;  // amplitude gains; front^2 + rear^2 is 1
};

namespace detail {
// The angle in degrees, 0 to 90, between the direction (b, a) and the b axis (a, b >= 0), as the XDK's DSOUND reckons it: a straight
// line, 45 a / b up to 45 degrees and 90 - 45 b / a past it (Buffy's CalcLeftRightGains), not a true arctangent.
inline float StraightAngle(float a, float b) {
    if (a < b) return 45.0f * a / b;
    return a > 0 ? 90.0f - 45.0f * b / a : 0.0f;
}
}  // namespace detail

// The speaker mode the output opens in, from [audio] speakers (0 auto, 1 stereo, 2 5.1, 3 spatial headphones) and the channels the output
// device reports: the channels the mixer renders, 6 for the 5.1 mix and 2 for the stereo mix. Auto takes 5.1 when the device has 6 or more
// channels, and never headphones. how says what decided it, for the log. Spatial headphones (a Mac output, see sdk/host/spatial_mac.h) renders
// the 5.1 mix and has the output turn it into stereo for headphones: channels is 6 and spatial is set; an output that cannot do that plays the
// 5.1 mix as it is, or stereo.
struct SpeakerMode {
    unsigned channels;
    const char* how;
    bool spatial = false;
};
inline SpeakerMode ChooseSpeakers(unsigned setting, unsigned device_channels) {
    if (setting == 1) return {2, "the setting"};
    if (setting == 2) return {6, "the setting"};
    if (setting == 3) return {6, "the setting", true};
    return {device_channels >= 6 ? 6u : 2u, "auto"};
}

// ChooseSpeakers for an output that has no spatial headphones (Windows): that setting plays stereo, and how says so for the log.
inline SpeakerMode ChooseSpeakersNoSpatial(unsigned setting, unsigned device_channels) {
    if (setting == 3) return {2, "the setting, but spatial headphones is a Mac setting"};
    return ChooseSpeakers(setting, device_channels);
}

// How many of the [audio] speakers choices (auto, stereo, 5.1, headphones, in that order) a menu or launcher offers: all four on a Mac, the first
// three elsewhere. A settings file may still say headphones on either; ChooseSpeakersNoSpatial plays that as stereo.
constexpr unsigned kSpeakerChoices = 4;
inline unsigned OfferedSpeakerChoices(bool spatial_output) { return spatial_output ? kSpeakerChoices : kSpeakerChoices - 1; }

// How a 3D voice at (right, up, ahead) from the listener, in the listener's own axes, splits between the front and the rear pair.
// From the XDK's CFullHrtfSource::CalcFrontRearGains (Buffy's XBE, 0x5A94F5): the share of the power at the rear is
// 1/2 + (1 - elevation / 90) (azimuth / 90 - 1), kept between 0 and 1, with the azimuth from 0 (ahead) to 180 (behind) and the elevation from
// 0 to 90, both unsigned. That is none at the rear within 45 degrees of ahead, all of it from 135 degrees round, a straight run between, and
// an even split straight above or below. The XDK turns the two powers into volumes; the gains are their square roots. A source at the
// listener has no direction and goes to the front.
inline FrontRear FrontRearGains(float right, float up, float ahead) {
    if (right == 0 && up == 0 && ahead == 0) return {1.0f, 0.0f};
    float azimuth = detail::StraightAngle(std::fabs(right), std::fabs(ahead));
    if (ahead < 0) azimuth = 180.0f - azimuth;
    float elevation = detail::StraightAngle(std::fabs(up), std::hypot(right, ahead));
    float rear = std::clamp(0.5f + (azimuth / 90.0f - 1.0f) * (1.0f - elevation / 90.0f), 0.0f, 1.0f);
    return {std::sqrt(1.0f - rear), std::sqrt(rear)};
}

// The six speaker gains of one voice channel that the stereo law gives left and right gains l and r: each side's gain goes to its front
// speaker times fr.front and to its back speaker times fr.rear. No centre, no LFE.
inline void Pan51(float l, float r, FrontRear fr, float out[kMaxChannels]) {
    out[0] = l * fr.front;
    out[1] = r * fr.front;
    out[2] = out[3] = 0;
    out[4] = l * fr.rear;
    out[5] = r * fr.rear;
}

}  // namespace audio
