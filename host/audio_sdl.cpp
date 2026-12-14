// mixer output through SDL, as xaudio2.cpp: 10 ms pieces, three queued at most. AUDIO_LOG in the environment logs the
// loudest sample and the queue each second, to tell silence from sound without listening. AUDIO_DUMP=<file.wav> writes what is
// sent to the device (after the pause, mute and volume) as a WAV of 32 bit float samples with the mode's channels: a file of its own for each
// speaker mode the run has, and for each instance after the first (see DumpPath).
//
// The speaker mode ([audio] speakers) is 2 channels or 6 (5.1, SDL's order: front left and right, centre, LFE, back left and right).
// The stream is opened at the device's own count (6 when it has 6 or more, else 2) and the mixer's end of it is set to the mode, so the
// mode can change while playing and SDL converts what is left over (a 5.1 mix on a stereo device is mixed down).
// Spatial headphones is a third: the mixer renders the 5.1 mix and each block goes through an AUSpatialMixer (spatial_mac.h), which makes
// it 2 channels for headphones; the stream's end is then 2 channels. The unit is made when the mode is entered and dropped when it is left;
// if it cannot be made, the plain 5.1 mix plays.
// [audio] volume (audio/volume.h) is the last stage, over the whole block as the device gets it (after the spatial mixer), the menu's sounds included.
#include <SDL3/SDL.h>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include <unistd.h>

#include "app/app.h"
#include "audio/audio.h"
#include "audio/menu_sound.h"
#include "audio/volume.h"
#include "audio/wav_dump.h"
#include "core/log.h"
#include "kernel/kernel.h"
#include "spatial_mac.h"

namespace audio {

namespace {

// what goes to the device: stereo, the 5.1 mix, or the 5.1 mix as binaural stereo
enum class Out { Stereo, Surround, Spatial };
const char* ModeName(Out out) { return out == Out::Spatial ? "spatial headphones" : out == Out::Surround ? "5.1" : "stereo"; }

}  // namespace

void StartOutput(Mixer render) {
    std::thread([render] {
        menu_sound::Init();  // the menu's sounds, made once
        constexpr uint32_t kFrames = kRate / 100;
        SDL_AudioSpec dev{};
        const uint32_t dev_channels = SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &dev, nullptr) ? uint32_t(dev.channels) : 2;
        uint32_t setting = app::Get().speakers;
        SpeakerMode mode = ChooseSpeakers(setting, dev_channels);
        // spatial headphones: the unit that turns the 5.1 mix into stereo, made when the mode is entered
        spatial::Unit* unit = nullptr;
        bool unit_failed = false;  // the unit could not render a block: said once
        auto makeUnit = [&]() -> spatial::Unit* {
            std::string why;
            spatial::Unit* u = spatial::Create(kRate, &why);
            if (!u) LOGE("audio: spatial headphones cannot start (%s), so the 5.1 mix is played as it is", why.c_str());
            return u;
        };
        if (mode.spatial) unit = makeUnit();
        // channels is what the mixer renders (2 or 6), out_channels what goes to the device and the dump (2 for spatial headphones)
        uint32_t channels = mode.channels;
        Out out = unit ? Out::Spatial : channels == 6 ? Out::Surround : Out::Stereo;
        uint32_t out_channels = unit ? 2 : channels;
        const SDL_AudioSpec spec{SDL_AUDIO_F32, dev_channels >= 6 ? 6 : 2, int(kRate)};
        SDL_AudioStream* s = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        // the mixer's end of the stream
        auto sourceFormat = [&](uint32_t n) {
            const SDL_AudioSpec src{SDL_AUDIO_F32, int(n), int(kRate)};
            return SDL_SetAudioStreamFormat(s, &src, nullptr);
        };
        if (s && sourceFormat(out_channels) && SDL_ResumeAudioStreamDevice(s)) {
            const char* name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(s));
            LOGR("audio: SDL, %s, %s", SDL_GetCurrentAudioDriver(), name ? name : "default device");
        } else {
            LOGE("audio: no sound: %s", SDL_GetError());
            if (s) SDL_DestroyAudioStream(s);
            s = nullptr;
        }
        // the log's line for the mode: what plays, what chose it and the device's channels
        auto logMode = [&] {
            LOGR("audio: speakers %s (%s%s; the device has %u channels)", ModeName(out), mode.how,
                 mode.spatial && !unit ? ", but spatial headphones could not start" : "", dev_channels);
        };
        logMode();
        // [audio] volume: the last stage of the output, on what the device gets; said at the start when it is not 100, and at each change
        VolumeStage volume(app::Get().volume);
        if (volume.Percent() != 100) LOGR("audio: volume %u%%", volume.Percent());
        static const bool log = std::getenv("AUDIO_LOG") != nullptr;
        float peak = 0;
        std::vector<float> b(kFrames * channels), o(kFrames * 2);
        const char* dump_base = std::getenv("AUDIO_DUMP");
        WavDump dump;
        uint32_t dump_parts = 0;
        auto openDump = [&] {
            if (!dump_base || !*dump_base) return;
            const std::string path = DumpPath(dump_base, app::Args().relaunched ? uint32_t(getpid()) : 0, dump_parts++);
            if (dump.Open(path.c_str(), out_channels, kRate)) {
                LOGR("audio: AUDIO_DUMP writes %s (%u channels%s)", path.c_str(), out_channels,
                     out == Out::Spatial ? ", after the spatial mixer, the trim and the soft clip" : "");
            } else {
                LOGE("audio: AUDIO_DUMP cannot write %s", path.c_str());
            }
        };
        openDump();
        for (uint32_t n = 0;;) {
            // [audio] speakers changed (F10 or a launcher): the mixer's end of the stream follows it, the unit is made or dropped
            if (app::Get().speakers != setting) {
                setting = app::Get().speakers;
                const SpeakerMode next = ChooseSpeakers(setting, dev_channels);
                spatial::Unit* next_unit = next.spatial ? (unit ? unit : makeUnit()) : nullptr;
                const uint32_t next_out_channels = next_unit ? 2 : next.channels;
                if (next_out_channels == out_channels || !s || sourceFormat(next_out_channels)) {
                    if (unit && unit != next_unit) spatial::Destroy(unit);
                    unit = next_unit;
                    unit_failed = false;
                    mode = next;
                    channels = mode.channels;
                    const Out next_out = unit ? Out::Spatial : channels == 6 ? Out::Surround : Out::Stereo;
                    out_channels = next_out_channels;
                    b.assign(kFrames * channels, 0.0f);
                    if (next_out != out) {
                        out = next_out;
                        if (dump.Active()) openDump();
                    }
                } else if (next_unit && next_unit != unit) {
                    spatial::Destroy(next_unit);  // the stream would not change, so nothing is different
                }
                logMode();
            }
            const uint32_t bytes = kFrames * out_channels * 4;
            if (s && SDL_GetAudioStreamQueued(s) >= int(3 * bytes)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            // d is what goes to the device: the mix, or the mix after the spatial mixer
            std::vector<float>& d = unit ? o : b;
            // paused (app::Held): the mixer takes no time, so the game's sounds and music wait where they were;
            // muted, they play on unheard
            // and handing over to the next instance, which has its own sound
            if (app::Held() || kernel::g_relaunching) std::fill(d.begin(), d.end(), 0.0f);
            else {
                render(b.data(), kFrames, channels);
                if (unit && !spatial::Process(unit, b.data(), o.data(), kFrames) && !unit_failed) {
                    unit_failed = true;
                    LOGE("audio: the spatial mixer failed to render, so the 5.1 mix is folded to stereo");
                }
                if (app::Muted()) std::fill(d.begin(), d.end(), 0.0f);
            }
            // the report's peak is the game's mix, before the menu's sounds go over it (as xaudio2.cpp has it)
            if (log)
                for (uint32_t i = 0; i < kFrames * out_channels; i++) peak = std::max(peak, std::fabs(d[i]));
            // the menu's sounds go over whatever is there, the game's mix or the silence: held or not (the close sound plays as the game resumes). d is what
            // the device gets, so this is the front pair of the 5.1 output, both of the stereo and of the spatial headphones' (which are stereo by now)
            audio::menu_sound::Mix(d.data(), kFrames, out_channels);
            // the master volume goes over all of it, the menu's sounds too: the last thing done to what the device gets (and the dump)
            if (volume.Set(app::Get().volume)) LOGR("audio: volume %u%%", volume.Percent());
            volume.Apply(d.data(), kFrames, out_channels);
            dump.Write(d.data(), kFrames);
            if (s) SDL_PutAudioStreamData(s, d.data(), int(bytes));
            // without a device the mixer still takes its time: the game waits on its sounds ending
            else std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (log) {
                if (++n % 100 == 0) {
                    LOGR("audio: %u pieces, peak %.3f, %d bytes queued", n, peak, s ? SDL_GetAudioStreamQueued(s) : 0);
                    peak = 0;
                }
            }
        }
    }).detach();
}

}  // namespace audio
