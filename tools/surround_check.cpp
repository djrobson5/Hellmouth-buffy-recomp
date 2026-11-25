// The 5.1 pan gains and the choice of the speaker mode (sdk/runtime/audio/surround.h) run on this Mac over directions as a 3D voice has
// them in the listener's own axes (right, up, ahead) and over the setting and the device's channel counts, with no game and no device. Prints a PASS or FAIL line for each case; exits 1 if any is wrong.
// tools/check_surround.sh builds and runs it.
#include <cmath>
#include <cstdio>
#include <cstring>

#include "audio/surround.h"

namespace {

int g_fail = 0;

void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail = 1;
}

bool Near(float a, float b, float eps = 1e-5f) { return std::fabs(a - b) <= eps; }

// the six gains of a voice that the stereo law gives left l and right r, at a direction
struct Six {
    float g[audio::kMaxChannels];
    explicit Six(float l, float r, float right, float up, float ahead) {
        audio::Pan51(l, r, audio::FrontRearGains(right, up, ahead), g);
    }
    bool Is(float fl, float fr, float fc, float lfe, float bl, float br) const {
        const float want[6] = {fl, fr, fc, lfe, bl, br};
        for (int i = 0; i < 6; i++)
            if (!Near(g[i], want[i])) return false;
        return true;
    }
};

}  // namespace

int main() {
    const float h = std::sqrt(0.5f);  // an even split of power
    // the four cases the mix is built on
    Check(Six(1, 1, 0, 0, 5).Is(1, 1, 0, 0, 0, 0), "ahead: the front pair only");
    Check(Six(1, 1, 0, 0, -5).Is(0, 0, 0, 0, 1, 1), "behind: the back pair only");
    Check(Six(1, 0, -5, 0, 0).Is(h, 0, 0, 0, h, 0), "hard left (the stereo law gives the left side only): the left pair only, front and back alike");
    Check(Six(0, 1, 5, 0, 0).Is(0, h, 0, 0, 0, h), "hard right: the right pair only");
    Check(Six(1, 1, 0, 0, 0).Is(1, 1, 0, 0, 0, 0), "at the listener: the front pair only");
    Check(Six(1, 1, 0, 0, 1e-4f).Is(1, 1, 0, 0, 0, 0), "a hair ahead of the listener: the front pair");
    // the curve of the XDK's CalcFrontRearGains: all front to 45 degrees from ahead, all back from 135, a straight run of power between
    Check(Six(1, 1, -1, 0, 1).Is(1, 1, 0, 0, 0, 0), "45 degrees to the left of ahead: still all in front");
    Check(Six(1, 1, -1, 0, -1).Is(0, 0, 0, 0, 1, 1), "135 degrees: all at the back");
    {
        // right 1, ahead -0.4142: the XDK's straight line gives the azimuth 180 - (90 - 45 * 0.4142) = 108.6 degrees, so 0.5 + 18.6 / 90 = 0.7071 of the power at the back
        audio::FrontRear q = audio::FrontRearGains(1, 0, -0.41421356f);
        Check(Near(q.rear * q.rear, 0.70710678f, 1e-4f), "between 45 and 135 degrees the back share of the power runs straight (108.6 degrees: 0.707)");
    }
    Check(Six(1, 1, 0, 5, 0).Is(h, h, 0, 0, h, h), "straight above: an even split");
    Check(Six(1, 1, 0, -5, 0).Is(h, h, 0, 0, h, h), "straight below: an even split");
    // properties over every direction
    int bad_energy = 0, bad_mirror = 0, bad_range = 0, n = 0;
    float rear_before = -1;
    bool rising = true;
    for (int el = -90; el <= 90; el += 15) {
        for (int az = 0; az < 360; az++) {
            float a = float(az) * 3.14159265f / 180, e = float(el) * 3.14159265f / 180;
            float r = std::sin(a) * std::cos(e), u = std::sin(e), f = std::cos(a) * std::cos(e);
            audio::FrontRear q = audio::FrontRearGains(r, u, f), m = audio::FrontRearGains(-r, u, f);
            n++;
            bad_energy += !Near(q.front * q.front + q.rear * q.rear, 1.0f);
            bad_mirror += !(Near(q.front, m.front) && Near(q.rear, m.rear));
            bad_range += !(q.front >= 0 && q.front <= 1 && q.rear >= 0 && q.rear <= 1);
        }
    }
    for (int az = 0; az <= 180; az++) {  // on the level, the back share only grows from ahead to behind
        float a = float(az) * 3.14159265f / 180;
        float rear = audio::FrontRearGains(std::sin(a), 0, std::cos(a)).rear;
        if (rear < rear_before - 1e-6f) rising = false;
        rear_before = rear;
    }
    Check(bad_energy == 0, "front and back power add to 1 in all directions");
    Check(bad_mirror == 0, "left and right of the listener split alike");
    Check(bad_range == 0, "gains stay between 0 and 1");
    Check(rising, "on the level, the back share only grows from ahead to behind");
    Check(Near(Six(0.5f, 0.25f, 0, 0, 3).g[0], 0.5f) && Near(Six(0.5f, 0.25f, 0, 0, 3).g[1], 0.25f), "the stereo law's left and right are kept in front");
    // [audio] speakers (0 auto, 1 stereo, 2 5.1) and the output device's channels
    auto mode = [](unsigned setting, unsigned device) { return audio::ChooseSpeakers(setting, device).channels; };
    Check(mode(0, 2) == 2 && mode(0, 1) == 2 && mode(0, 4) == 2, "auto: stereo on a device with fewer than 6 channels");
    Check(mode(0, 6) == 6 && mode(0, 8) == 6, "auto: 5.1 on a device with 6 or more channels (5.1, 7.1)");
    Check(mode(1, 8) == 2 && mode(1, 6) == 2 && mode(1, 2) == 2, "stereo: stereo on any device");
    Check(mode(2, 2) == 6 && mode(2, 6) == 6 && mode(2, 8) == 6, "5.1: 5.1 on any device (a stereo device is mixed down by the output)");
    Check(std::strcmp(audio::ChooseSpeakers(0, 6).how, "auto") == 0 && std::strcmp(audio::ChooseSpeakers(2, 2).how, "the setting") == 0,
          "the log names what decided it: auto, or the setting");
    Check(mode(7, 8) == 6 && mode(7, 2) == 2, "a value that is no mode counts as auto");
    std::printf("%d directions\n", n);
    return g_fail;
}
