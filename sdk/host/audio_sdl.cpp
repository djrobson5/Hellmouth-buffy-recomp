// mixer output through SDL, as xaudio2.cpp: 10 ms pieces, three queued at most. AUDIO_LOG in the environment logs the
// loudest sample and the queue each second, to tell silence from sound without listening. AUDIO_DUMP=<file.wav> writes what is
// sent to the device (after the pause and mute) as a WAV of 32 bit float samples with the mode's channels: a file of its own for each
// speaker mode the run has, and for each instance after the first (see DumpPath).
//
// The speaker mode ([audio] speakers) is 2 channels or 6 (5.1, SDL's order: front left and right, centre, LFE, back left and right).
// The stream is opened at the device's own count (6 when it has 6 or more, else 2) and the mixer's end of it is set to the mode, so the
// mode can change while playing and SDL converts what is left over (a 5.1 mix on a stereo device is mixed down).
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
#include "audio/wav_dump.h"
#include "core/log.h"
#include "kernel/kernel.h"

namespace audio {

namespace {

const char* ModeName(uint32_t channels) { return channels == 6 ? "5.1" : "stereo"; }

// The dump's file name: base as given for the first file of the first instance; for an instance the game started for the next level
// (--relaunched) -<its process id> before the extension, and for each later speaker mode of the run -<n>.
std::string DumpPath(const std::string& base, bool relaunched, uint32_t part) {
    std::string tail;
    if (relaunched) tail += "-" + std::to_string(getpid());
    if (part) tail += "-" + std::to_string(part + 1);
    if (tail.empty()) return base;
    size_t dot = base.rfind('.'), slash = base.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) dot = base.size();
    return base.substr(0, dot) + tail + base.substr(dot);
}

}  // namespace

void StartOutput(Mixer render) {
    std::thread([render] {
        constexpr uint32_t kFrames = kRate / 100;
        SDL_AudioSpec dev{};
        const uint32_t dev_channels = SDL_GetAudioDeviceFormat(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &dev, nullptr) ? uint32_t(dev.channels) : 2;
        uint32_t setting = app::Get().speakers;
        SpeakerMode mode = ChooseSpeakers(setting, dev_channels);
        uint32_t channels = mode.channels;
        const SDL_AudioSpec spec{SDL_AUDIO_F32, dev_channels >= 6 ? 6 : 2, int(kRate)};
        SDL_AudioStream* s = SDL_OpenAudioDeviceStream(SDL_AUDIO_DEVICE_DEFAULT_PLAYBACK, &spec, nullptr, nullptr);
        // the mixer's end of the stream
        auto sourceFormat = [&](uint32_t n) {
            const SDL_AudioSpec src{SDL_AUDIO_F32, int(n), int(kRate)};
            return SDL_SetAudioStreamFormat(s, &src, nullptr);
        };
        if (s && sourceFormat(channels) && SDL_ResumeAudioStreamDevice(s)) {
            const char* name = SDL_GetAudioDeviceName(SDL_GetAudioStreamDevice(s));
            LOGR("audio: SDL, %s, %s", SDL_GetCurrentAudioDriver(), name ? name : "default device");
        } else {
            LOGE("audio: no sound: %s", SDL_GetError());
            if (s) SDL_DestroyAudioStream(s);
            s = nullptr;
        }
        LOGR("audio: speakers %s (%s; the device has %u channels)", ModeName(channels), mode.how, dev_channels);
        static const bool log = std::getenv("AUDIO_LOG") != nullptr;
        float peak = 0;
        std::vector<float> b(kFrames * channels);
        const char* dump_base = std::getenv("AUDIO_DUMP");
        WavDump dump;
        uint32_t dump_parts = 0;
        auto openDump = [&] {
            if (!dump_base || !*dump_base) return;
            const std::string path = DumpPath(dump_base, app::Args().relaunched, dump_parts++);
            if (dump.Open(path.c_str(), channels, kRate)) LOGR("audio: AUDIO_DUMP writes %s (%u channels)", path.c_str(), channels);
            else LOGE("audio: AUDIO_DUMP cannot write %s", path.c_str());
        };
        openDump();
        for (uint32_t n = 0;;) {
            // [audio] speakers changed (F10 or a launcher): the mixer's end of the stream follows it
            if (app::Get().speakers != setting) {
                setting = app::Get().speakers;
                mode = ChooseSpeakers(setting, dev_channels);
                if (mode.channels != channels && (!s || sourceFormat(mode.channels))) {
                    channels = mode.channels;
                    b.assign(kFrames * channels, 0.0f);
                    if (dump.Active()) openDump();
                }
                LOGR("audio: speakers %s (%s; the device has %u channels)", ModeName(channels), mode.how, dev_channels);
            }
            const uint32_t bytes = kFrames * channels * 4;
            if (s && SDL_GetAudioStreamQueued(s) >= int(3 * bytes)) {
                std::this_thread::sleep_for(std::chrono::milliseconds(2));
                continue;
            }
            // paused (app::Held): the mixer takes no time, so the game's sounds and music wait where they were;
            // muted, they play on unheard
            // and handing over to the next instance, which has its own sound
            if (app::Held() || kernel::g_relaunching) std::fill(b.begin(), b.end(), 0.0f);
            else {
                render(b.data(), kFrames, channels);
                if (app::Muted()) std::fill(b.begin(), b.end(), 0.0f);
            }
            dump.Write(b.data(), kFrames);
            if (s) SDL_PutAudioStreamData(s, b.data(), int(bytes));
            // without a device the mixer still takes its time: the game waits on its sounds ending
            else std::this_thread::sleep_for(std::chrono::milliseconds(10));
            if (log) {
                for (float x : b) peak = std::max(peak, std::fabs(x));
                if (++n % 100 == 0) {
                    LOGR("audio: %u pieces, peak %.3f, %d bytes queued", n, peak, s ? SDL_GetAudioStreamQueued(s) : 0);
                    peak = 0;
                }
            }
        }
    }).detach();
}

}  // namespace audio
