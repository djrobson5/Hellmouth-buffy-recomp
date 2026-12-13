// The 5.1 pan gains and the choice of the speaker mode (runtime/audio/surround.h), the master volume (volume.h), the sound groups' gains (sound_groups.h) and the dump's WAV writer (wav_dump.h) run on this Mac over directions as a 3D voice has
// them in the listener's own axes (right, up, ahead) and over the setting and the device's channel counts, with no game and no device. Prints a PASS or FAIL line for each case; exits 1 if any is wrong.
// tools/checks/check_surround.sh builds and runs it.
#include <cmath>
#include <cstdio>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <vector>

#include "audio/sound_groups.h"
#include "audio/surround.h"
#include "audio/volume.h"
#include "audio/wav_dump.h"
#include "audio/wave_format.h"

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

// the dump file as a reader sees it: the header's fields, and the samples after it
struct Wav {
    std::vector<uint8_t> bytes;
    explicit Wav(const char* path) {
        if (std::FILE* f = std::fopen(path, "rb")) {
            uint8_t buf[4096];
            for (size_t n; (n = std::fread(buf, 1, sizeof buf, f)) > 0;) bytes.insert(bytes.end(), buf, buf + n);
            std::fclose(f);
        }
    }
    uint32_t U32(size_t at) const { return bytes.size() >= at + 4 ? uint32_t(bytes[at] | bytes[at + 1] << 8 | bytes[at + 2] << 16 | uint32_t(bytes[at + 3]) << 24) : 0; }
    uint32_t U16(size_t at) const { return bytes.size() >= at + 2 ? uint32_t(bytes[at] | bytes[at + 1] << 8) : 0; }
    bool Tag(size_t at, const char* t) const { return bytes.size() >= at + 4 && std::memcmp(&bytes[at], t, 4) == 0; }
    float Sample(size_t index) const {
        float x = 0;
        if (bytes.size() >= 80 + (index + 1) * 4) std::memcpy(&x, &bytes[80 + index * 4], 4);
        return x;
    }
};

}  // namespace

int main(int argc, char** argv) {
    // where the WAV writer's files go (a folder that exists): the one argument, else the working folder
    const std::string dir = argc > 1 ? std::string(argv[1]) + "/" : std::string();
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
    {
        // spatial headphones: the mixer renders the 5.1 mix and the output turns it into stereo; only the setting picks it, never auto
        const audio::SpeakerMode h2 = audio::ChooseSpeakers(3, 2), h8 = audio::ChooseSpeakers(3, 8);
        Check(h2.channels == 6 && h2.spatial && h8.channels == 6 && h8.spatial, "spatial headphones: the 5.1 mix, spatial, on any device");
        Check(std::strcmp(h2.how, "the setting") == 0, "spatial headphones: the log says the setting chose it");
        bool auto_never = true;
        for (unsigned device = 0; device <= 8; device++)
            for (unsigned setting : {0u, 1u, 2u, 7u}) auto_never &= !audio::ChooseSpeakers(setting, device).spatial;
        Check(auto_never, "auto, stereo and 5.1 are never spatial, whatever the device has");
    }
    {
        // Windows has no spatial headphones: the setting plays stereo there, everything else is as on the Mac
        const audio::SpeakerMode h2 = audio::ChooseSpeakersNoSpatial(3, 2), h8 = audio::ChooseSpeakersNoSpatial(3, 8);
        Check(h2.channels == 2 && h8.channels == 2 && !h2.spatial && !h8.spatial, "Windows: headphones plays stereo, not spatial, on any device");
        Check(std::strstr(h2.how, "Mac") != nullptr, "Windows: the log line says spatial headphones is a Mac setting");
        bool same = true;
        for (unsigned device = 0; device <= 8; device++)
            for (unsigned setting : {0u, 1u, 2u, 7u}) {
                const audio::SpeakerMode a = audio::ChooseSpeakers(setting, device), b = audio::ChooseSpeakersNoSpatial(setting, device);
                same &= a.channels == b.channels && !b.spatial && std::strcmp(a.how, b.how) == 0;
            }
        Check(same, "Windows: auto, stereo and 5.1 choose as on the Mac");
        Check(audio::OfferedSpeakerChoices(false) == 3 && audio::OfferedSpeakerChoices(true) == 4,
              "the speakers menu offers auto, stereo, 5.1 without a spatial output, and headphones as a fourth with one");
    }
    {
        // the source voice's format, as the bytes of WAVEFORMATEX and WAVEFORMATEXTENSIBLE
        const audio::WaveFormat st = audio::FloatFormat(2, 48000), s6 = audio::FloatFormat(6, 48000);
        Check(sizeof(audio::WaveFormat) == 40 && offsetof(audio::WaveFormat, extra_bytes) == 16 && offsetof(audio::WaveFormat, channel_mask) == 20 &&
                  offsetof(audio::WaveFormat, subtype) == 24,
              "the format struct has WAVEFORMATEXTENSIBLE's size (40) and offsets");
        Check(st.tag == 3 && st.channels == 2 && st.rate == 48000 && st.bytes_per_second == 384000 && st.block_align == 8 && st.bits == 32 && st.extra_bytes == 0,
              "stereo: a plain 2 channel 32 bit float WAVEFORMATEX at 48000 Hz, as it always was");
        static const uint8_t kFloat[16] = {3, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
        Check(s6.tag == 0xFFFE && s6.channels == 6 && s6.rate == 48000 && s6.bytes_per_second == 48000 * 24 && s6.block_align == 24 && s6.bits == 32 &&
                  s6.extra_bytes == 22 && s6.valid_bits == 32,
              "5.1: a WAVEFORMATEXTENSIBLE of 6 channels of 32 bit float at 48000 Hz");
        Check(s6.channel_mask == 0x3F && s6.channel_mask == (1u | 2u | 4u | 8u | 0x10u | 0x20u) && std::memcmp(s6.subtype, kFloat, 16) == 0,
              "5.1: the mask is FL FR FC LFE BL BR (KSAUDIO_SPEAKER_5POINT1) and the subtype is KSDATAFORMAT_SUBTYPE_IEEE_FLOAT");
    }
    {
        // AUDIO_DUMP's file names
        using audio::DumpPath;
        Check(DumpPath("a.wav", 0, 0) == "a.wav" && DumpPath("a.wav", 0, 1) == "a-2.wav" && DumpPath("a.wav", 0, 2) == "a-3.wav",
              "dump names: the first file as given, each later speaker mode -2, -3");
        Check(DumpPath("a.wav", 4242, 0) == "a-4242.wav" && DumpPath("a.wav", 4242, 1) == "a-4242-2.wav", "dump names: a relaunched instance has its process id");
        Check(DumpPath("C:\\x.d\\out", 7, 1) == "C:\\x.d\\out-7-2" && DumpPath("dir/x.y/f.wav", 0, 1) == "dir/x.y/f-2.wav", "dump names: no extension, or a dot in a folder");
    }
    // AUDIO_DUMP's writer: 6 channels, the header right while the file is still open (a killed run) and after it is closed
    {
        const std::string path = dir + "dump_check.wav";
        audio::WavDump dump;
        std::vector<float> frames(4800 * 6);
        for (size_t i = 0; i < frames.size(); i++) frames[i] = float(i % 6) + 0.25f;  // channel k holds k + 0.25
        bool opened = dump.Open(path.c_str(), 6, 48000);
        dump.Write(frames.data(), 4800);  // 0.1 s: the header is made right
        Wav open_file(path.c_str());
        Check(opened && open_file.Tag(0, "RIFF") && open_file.Tag(8, "WAVE") && open_file.Tag(12, "fmt ") && open_file.Tag(60, "fact") && open_file.Tag(72, "data"),
              "the dump file is a RIFF WAVE with fmt, fact and data chunks");
        Check(open_file.U16(20) == 0xFFFE && open_file.U16(22) == 6 && open_file.U32(24) == 48000 && open_file.U32(28) == 48000 * 24 &&
                  open_file.U16(32) == 24 && open_file.U16(34) == 32 && open_file.U32(40) == 0x3F && open_file.U16(44) == 3,
              "its format is 6 channels of 32 bit float at 48000 Hz, the 5.1 speaker mask");
        Check(open_file.U32(76) == 4800 * 24 && open_file.U32(4) == 72 + 4800 * 24 && open_file.U32(68) == 4800,
              "its header is right while the file is open: a killed run leaves a readable file");
        dump.Write(frames.data(), 200);
        dump.Close();
        Wav closed(path.c_str());
        Check(closed.U32(76) == 5000 * 24 && closed.bytes.size() == 80 + 5000 * 24 && closed.U32(4) == closed.bytes.size() - 8, "and after Close: every frame counted");
        Check(closed.Sample(0) == 0.25f && closed.Sample(5) == 5.25f && closed.Sample(6) == 0.25f && closed.Sample(4800 * 6 + 7) == 1.25f,
              "the samples are those written, interleaved");
        audio::WavDump two;
        two.Open((dir + "dump_check2.wav").c_str(), 2, 48000);
        two.Close();
        Wav stereo((dir + "dump_check2.wav").c_str());
        Check(stereo.U16(22) == 2 && stereo.U32(40) == 3 && stereo.U32(76) == 0 && stereo.bytes.size() == 80, "a stereo file has the stereo mask and an empty data chunk");
    }
    // the master volume (volume.h): the gain and the limiter that both sound outputs apply to the finished block
    {
        using audio::SoftLimit;
        using audio::VolumeStage;
        // a block of 2 channels: a ramp up and down through zero, and a few peaks, as a mix would have
        std::vector<float> mix(480 * 2);
        for (size_t i = 0; i < mix.size(); i++) mix[i] = std::sin(float(i) * 0.37f) * (0.2f + 0.8f * float(i % 97) / 96.0f);
        auto applied = [&](uint32_t percent) {
            VolumeStage v(percent);
            std::vector<float> b = mix;
            v.Apply(b.data(), 480, 2);
            return b;
        };
        Check(applied(100) == mix, "volume 100%: the block is exactly as it was");
        {
            VolumeStage v;
            std::vector<float> b = mix;
            v.Apply(b.data(), 480, 2);
            Check(b == mix && v.Percent() == 100, "a volume stage starts at 100% and leaves the block alone");
        }
        {
            const std::vector<float> half = applied(50);
            bool ok = true;
            for (size_t i = 0; i < mix.size(); i++) ok = ok && half[i] == mix[i] * 0.5f;
            Check(ok, "volume 50%: every sample halved");
            const std::vector<float> q = applied(25);
            ok = true;
            for (size_t i = 0; i < mix.size(); i++) ok = ok && q[i] == mix[i] * 0.25f;
            Check(ok, "volume 25%: plain gain");
        }
        {
            const std::vector<float> off = applied(0);
            bool ok = true;
            for (float f : off) ok = ok && f == 0.0f;
            Check(ok, "volume 0%: silence");
        }
        // below the knee the limiter does nothing: the sound is plain gain
        Check(audio::VolumeGain(100) == 1.0f && audio::VolumeGain(200) == 2.0f && audio::VolumeGain(50) == 0.5f && audio::VolumeGain(999) == 2.0f,
              "the gain is the percentage over 100, and 200% is the most");
        {
            // an input kept low enough that 200% stays under the knee: the output is plain gain
            std::vector<float> quiet(480 * 2);
            for (size_t i = 0; i < quiet.size(); i++) quiet[i] = 0.39f * std::sin(float(i) * 0.21f);
            VolumeStage v(200);
            std::vector<float> b = quiet;
            v.Apply(b.data(), 480, 2);
            bool ok = true;
            for (size_t i = 0; i < quiet.size(); i++) ok = ok && b[i] == quiet[i] * 2.0f;
            Check(ok, "volume 200%: sound that stays under the knee is plain gain");
        }
        {
            // the limiter's curve
            bool identity = true, odd = true, bound = true, mono = true;
            float last = SoftLimit(-1000.0f);
            for (float x = -1000.0f; x <= 1000.0f; x += x < 3.0f && x > -3.0f ? 0.0007f : 0.5f) {
                const float y = SoftLimit(x);
                if (std::fabs(x) <= audio::kLimiterKnee) identity = identity && y == x;
                odd = odd && SoftLimit(-x) == -y;
                bound = bound && std::fabs(y) <= 1.0f;
                mono = mono && y >= last;
                last = y;
            }
            Check(identity, "the limiter leaves every sample up to the knee as it is");
            Check(odd, "the limiter bends a negative sample as it does a positive one");
            Check(bound, "the limiter's output is never above full scale, up to 1000 times it");
            Check(mono, "the limiter only rises with the sample (never a louder sample coming out quieter)");
            const float k = audio::kLimiterKnee;
            Check(SoftLimit(k) == k && std::fabs(SoftLimit(k + 1e-4f) - k) < 1.1e-4f && SoftLimit(k + 1e-4f) > k, "the limiter is continuous at the knee");
            Check(std::fabs((SoftLimit(k + 1e-3f) - k) / 1e-3f - 1.0f) < 1e-2f, "and leaves it at the slope it came in at: a smooth bend, not a corner");
            Check(SoftLimit(1.0f) < 1.0f && SoftLimit(1.0f) > k && SoftLimit(2.0f) > SoftLimit(1.0f) && SoftLimit(2.0f) < 1.0f,
                  "a sample at full scale and one at twice it both land between the knee and 1");
            Check(SoftLimit(100.0f) == 1.0f && SoftLimit(-100.0f) == -1.0f, "a very loud sample comes out at full scale");
        }
        {
            // over 100%: every output under full scale, even from a block that is already at it
            std::vector<float> loud(480 * 6);
            for (size_t i = 0; i < loud.size(); i++) loud[i] = (i % 3 == 0 ? 1.0f : -1.0f) * (0.5f + 0.5f * std::sin(float(i) * 0.05f));
            bool ok = true, mono = true;
            for (uint32_t pct : {101u, 120u, 150u, 200u}) {
                VolumeStage v(pct);
                std::vector<float> b = loud;
                v.Apply(b.data(), 480, 6);
                for (float f : b) ok = ok && std::fabs(f) <= 1.0f;
            }
            Check(ok, "volume over 100%: no sample above full scale, on 6 channels too");
            // a higher volume is never quieter for the same sample: up to 100% (plain gain) and from 101% (the limiter over the gain) each way. Across
            // 100% a sample above the knee is bent down a little (the game's mix is already under 1, so the limiter has nothing to catch at 100%)
            for (size_t i = 0; i < loud.size(); i++)
                for (uint32_t lo : {0u, 101u}) {
                    float prev = 0;
                    for (uint32_t pct = lo; pct <= (lo ? 200u : 100u); pct++) {
                        VolumeStage v(pct);
                        float s = std::fabs(loud[i]);
                        v.Apply(&s, 1, 1);
                        mono = mono && s >= prev;
                        prev = s;
                    }
                }
            Check(mono, "a sample is never quieter at a higher volume (0 to 100%, and 101 to 200%)");
            // the same gain on every channel
            std::vector<float> same(480 * 6, 0.3f);
            VolumeStage v(150);
            v.Apply(same.data(), 480, 6);
            bool even = true;
            for (float f : same) even = even && f == same[0];
            Check(even && std::fabs(same[0] - 0.45f) < 1e-6f, "the same gain on every channel");
        }
        {
            // a change of volume takes a block to arrive, in a straight line, and then holds
            VolumeStage v(100);
            Check(!v.Set(100) && v.Set(50) && !v.Set(50) && v.Percent() == 50 && v.Set(999) && v.Percent() == 200, "Set says when the volume changed; above 200 counts as 200");
            VolumeStage w(100);
            w.Set(50);
            std::vector<float> b(480, 1.0f);
            w.Apply(b.data(), 480, 1);
            bool straight = std::fabs(b[0] - (1.0f - 0.5f / 480.0f)) < 1e-6f && b[479] == 0.5f, falling = true;
            for (size_t i = 1; i < b.size(); i++) falling = falling && b[i] <= b[i - 1];
            std::vector<float> c(480, 1.0f);
            w.Apply(c.data(), 480, 1);
            bool steady = true;
            for (float f : c) steady = steady && f == 0.5f;
            Check(straight && falling && steady, "a change of volume runs in a straight line over one block, then holds");
            VolumeStage x(50);
            x.Set(100);
            std::vector<float> d(480, 0.5f);
            x.Apply(d.data(), 480, 1);
            std::vector<float> e(480, 0.7f);
            x.Apply(e.data(), 480, 1);
            bool back = d[479] == 0.5f;
            for (float f : e) back = back && f == 0.7f;
            Check(back, "coming back to 100% ends at exactly 100%: the block after is untouched");
            VolumeStage z(100);
            z.Set(0);
            std::vector<float> n(0);
            z.Apply(n.data(), 0, 2);
            std::vector<float> f2(8, 1.0f);
            z.Apply(f2.data(), 4, 2);
            Check(f2[0] == 0.0f && f2[7] == 0.0f, "an empty block still takes the change; the next one is at the new volume");
        }
    }
    // the sound groups (sound_groups.h): the gains a title's sliders set for its groups of sounds
    {
        using audio::SoundGroups;
        constexpr uint32_t kBlock = 480;
        SoundGroups groups;
        // nothing set: every group is 1 throughout every block, so the mixer touches no sample (the mix is bit for bit what it was)
        bool all_one = true;
        for (int blocks = 0; blocks < 3; blocks++) {
            const SoundGroups::Block b = groups.Begin();
            for (uint32_t g = 0; g < audio::kMaxSoundGroups; g++) all_one = all_one && !b.Scaled(g) && b.At(g, 0, kBlock) == 1.0f && b.At(g, kBlock - 1, kBlock) == 1.0f;
        }
        Check(all_one, "sound groups: none set, every group is 1 and no sample is scaled");
        groups.Set(3, 1.0f);
        groups.Set(4, 1.0f);
        Check(!groups.Begin().Scaled(3), "sound groups: set to 1, a group is still left alone");
        // group 0 and a number that is no group cannot be changed
        groups.Set(0, 0.0f);
        groups.Set(audio::kMaxSoundGroups, 0.0f);
        groups.Set(1000, 0.0f);
        const SoundGroups::Block still = groups.Begin();
        bool fixed = true;
        for (uint32_t g = 0; g < audio::kMaxSoundGroups; g++) fixed = fixed && !still.Scaled(g);
        Check(fixed && groups.Asked(0) == 1.0f && groups.Asked(1000) == 1.0f, "sound groups: group 0 and a number that is no group stay at 1");
        // a change arrives in a straight line over the block that sees it, ends exactly on the new gain, and holds
        groups.Set(5, 0.0f);
        groups.Set(6, 0.5f);
        const SoundGroups::Block fall = groups.Begin();
        bool straight = Near(fall.At(5, 0, kBlock), 1.0f - 1.0f / kBlock, 1e-6f) && fall.At(5, kBlock - 1, kBlock) == 0.0f && fall.At(6, kBlock - 1, kBlock) == 0.5f;
        bool falling = true;
        for (uint32_t i = 1; i < kBlock; i++) falling = falling && fall.At(5, i, kBlock) <= fall.At(5, i - 1, kBlock);
        Check(straight && falling && fall.Scaled(5) && fall.Scaled(6) && !fall.Scaled(7), "sound groups: a change runs in a straight line over one block and ends on the new gain");
        const SoundGroups::Block held = groups.Begin();
        bool steady = held.Scaled(5) && held.Scaled(6);
        for (uint32_t i = 0; i < kBlock; i++) steady = steady && held.At(5, i, kBlock) == 0.0f && held.At(6, i, kBlock) == 0.5f;
        Check(steady, "sound groups: the block after a change holds the new gain");
        // back to 1: the block that sees it ends on exactly 1, and the next leaves the group alone again
        groups.Set(5, 1.0f);
        const SoundGroups::Block back = groups.Begin();
        const SoundGroups::Block after = groups.Begin();
        Check(back.Scaled(5) && back.At(5, kBlock - 1, kBlock) == 1.0f && !after.Scaled(5), "sound groups: back to 1 lands exactly on 1, and the group is left alone again");
        // a gain is kept between 0 and kMaxGroupGain
        groups.Set(8, -3.0f);
        groups.Set(9, 100.0f);
        Check(groups.Asked(8) == 0.0f && groups.Asked(9) == audio::kMaxGroupGain, "sound groups: a gain is kept between 0 and the largest");
        // an empty block and a block of one frame end on the new gain
        groups.Set(10, 0.25f);
        const SoundGroups::Block one = groups.Begin();
        Check(one.At(10, 0, 1) == 0.25f && one.At(10, 0, 0) == 0.25f, "sound groups: a block of one frame (or none) ends on the new gain");
    }
    std::printf("%d directions\n", n);
    return g_fail;
}
