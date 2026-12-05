// mixer output through XAudio2: 10 ms pieces, three queued at most. The mastering voice is made for the device's own channels, and the
// speaker mode ([audio] speakers) is the channels of the source voice: 2 (stereo) or 6 (5.1, KSAUDIO_SPEAKER_5POINT1: front left and right, centre,
// LFE, back left and right, the mixer's order; see wave_format.h). XAudio2 maps the source voice to the device itself, so a 5.1 mix on a stereo
// device is mixed down by it (by its default matrix: from what FAudio, the open XAudio2, has for 6 to 2 channels, a front channel at 0.2945 as SDL's mix-down has it,
// not heard here). A change of the setting while playing that changes the channels lets the queue play out and makes a new source voice.
// Spatial headphones is a Mac setting: it plays stereo here (ChooseSpeakersNoSpatial).
// AUDIO_DUMP=<file.wav> writes what is sent to the device (after the pause and mute) as a WAV of 32 bit float samples with the mode's channels:
// a file of its own for each speaker mode the run has, and for each instance after the first (see DumpPath in wav_dump.h).
// The log says, 10 s and 60 s after the sound starts, how much XAudio2 has played and how loud the game's mix was, so a report of no sound
// tells a device that takes nothing (XAudio2 under Wine) from a game that sends silence; a refused voice start or piece is logged too.
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#include <xaudio2.h>

#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdlib>
#include <string>
#include <thread>
#include <vector>

#include "app/app.h"
#include "audio/audio.h"
#include "audio/wav_dump.h"
#include "audio/wave_format.h"
#include "core/log.h"
#include "kernel/kernel.h"

namespace audio {

namespace {

// wave_format.h's bytes are the Windows structures'
static_assert(sizeof(WaveFormat) == sizeof(WAVEFORMATEXTENSIBLE) && offsetof(WaveFormat, extra_bytes) == offsetof(WAVEFORMATEX, cbSize) &&
                  offsetof(WaveFormat, channel_mask) == offsetof(WAVEFORMATEXTENSIBLE, dwChannelMask) &&
                  offsetof(WaveFormat, subtype) == offsetof(WAVEFORMATEXTENSIBLE, SubFormat) && sizeof(WAVEFORMATEX) == 18,
              "audio::WaveFormat is a WAVEFORMATEXTENSIBLE");

}  // namespace

void StartOutput(Mixer render) {
    std::thread([render] {
        CoInitializeEx(nullptr, COINIT_MULTITHREADED);
        IXAudio2* xa = nullptr;
        IXAudio2MasteringVoice* master = nullptr;
        // the device's own channels (XAUDIO2_DEFAULT_CHANNELS), read back
        if (FAILED(XAudio2Create(&xa, 0, XAUDIO2_DEFAULT_PROCESSOR)) ||
            FAILED(xa->CreateMasteringVoice(&master, XAUDIO2_DEFAULT_CHANNELS)) || !master) {
            LOGE("audio: XAudio2 unavailable, no sound");
            return;
        }
        XAUDIO2_VOICE_DETAILS details{};
        master->GetVoiceDetails(&details);
        DWORD device_mask = 0;
        master->GetChannelMask(&device_mask);
        const uint32_t dev_channels = details.InputChannels ? details.InputChannels : 2;
        LOGR("audio: XAudio2, the device has %u channels (mask 0x%lX)", dev_channels, device_mask);

        auto makeVoice = [&](uint32_t channels) -> IXAudio2SourceVoice* {
            const WaveFormat f = FloatFormat(uint16_t(channels), kRate);
            IXAudio2SourceVoice* v = nullptr;
            if (FAILED(xa->CreateSourceVoice(&v, reinterpret_cast<const WAVEFORMATEX*>(&f))) || !v) return nullptr;
            if (const HRESULT hr = v->Start(); FAILED(hr)) LOGE("audio: XAudio2 would not start the voice (0x%08lX)", static_cast<unsigned long>(hr));
            return v;
        };
        uint32_t setting = app::Get().speakers;
        SpeakerMode mode = ChooseSpeakersNoSpatial(setting, dev_channels);
        uint32_t channels = mode.channels;
        IXAudio2SourceVoice* voice = makeVoice(channels);
        if (!voice && channels == 6) {
            LOGE("audio: a 5.1 source voice cannot be made, so stereo is played");
            mode = {2, "5.1 could not start"};
            channels = 2;
            voice = makeVoice(channels);
        }
        if (!voice) {
            LOGE("audio: XAudio2 unavailable, no sound");
            return;
        }
        // the log's line for the mode: what plays, what chose it and the device's channels
        auto logMode = [&] { LOGR("audio: speakers %s (%s; the device has %u channels)", channels == 6 ? "5.1" : "stereo", mode.how, dev_channels); };
        logMode();
        // spatial headphones is a Mac output: said at the start and each time the setting is changed to it
        auto warnSpatial = [&] { if (setting == 3) LOGW("audio: speakers spatial headphones is a Mac setting, so stereo is played"); };
        warnSpatial();

        constexpr uint32_t kFrames = kRate / 100, kSlots = 4;
        std::vector<float> bufs(size_t(kSlots) * kFrames * kMaxChannels);
        const char* dump_base = std::getenv("AUDIO_DUMP");
        WavDump dump;
        uint32_t dump_parts = 0;
        auto openDump = [&] {
            if (!dump_base || !*dump_base) return;
            const std::string path = DumpPath(dump_base, app::Args().relaunched ? GetCurrentProcessId() : 0, dump_parts++);
            if (dump.Open(path.c_str(), channels, kRate)) LOGR("audio: AUDIO_DUMP writes %s (%u channels)", path.c_str(), channels);
            else LOGE("audio: AUDIO_DUMP cannot write %s", path.c_str());
        };
        openDump();
        // for the report lines: what earlier voices played (a speaker change makes a new one), the mix's loudest sample, pieces XAudio2 refused
        const ULONGLONG started = GetTickCount64();
        UINT64 played_before = 0;
        float peak = 0;
        uint64_t refused = 0;
        int reports = 0;
        auto played = [&] {
            UINT64 now = played_before;
            if (voice) {
                XAUDIO2_VOICE_STATE st;
                voice->GetState(&st, 0);
                now += st.SamplesPlayed;
            }
            return now;
        };
        for (uint32_t n = 0;;) {
            // 10 s and 60 s in: still read when the queue never drains (a device that takes nothing)
            if (reports < 2) {
                const ULONGLONG secs = reports == 0 ? 10 : 60;
                if (GetTickCount64() - started >= secs * 1000) {
                    LOGR("audio: in the first %llu s XAudio2 played %.1f s of sound; the game's mix peaked at %.3f (0 is silence)%s%s",
                         secs, double(played()) / kRate, double(peak), refused ? "; pieces refused: " : "",
                         refused ? std::to_string(refused).c_str() : "");
                    if (app::Muted()) LOGR("audio: the sound is muted now (the F10 menu is open, or the window is behind with [window] mute_unfocused)");
                    reports++;
                }
            }
            // [audio] speakers changed (F10 or a launcher)
            if (app::Get().speakers != setting) {
                setting = app::Get().speakers;
                const SpeakerMode next = ChooseSpeakersNoSpatial(setting, dev_channels);
                if (next.channels != channels && voice) {
                    // the queued pieces play out (30 ms at most, bounded), then the voice goes and a new one takes the other channel count
                    XAUDIO2_VOICE_STATE st;
                    for (int waited = 0; waited < 200; waited += 2) {
                        voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
                        if (st.BuffersQueued == 0) break;
                        Sleep(2);
                    }
                    voice->Stop();
                    voice->FlushSourceBuffers();
                    played_before = played();
                    voice->DestroyVoice();
                    mode = next;
                    voice = makeVoice(next.channels);
                    if (!voice && next.channels == 6) {
                        LOGE("audio: a 5.1 source voice cannot be made, so stereo is played");
                        mode = {2, "5.1 could not start"};
                    }
                    if (!voice) voice = makeVoice(mode.channels);
                    if (!voice) LOGE("audio: XAudio2 lost its voice, no sound");
                    channels = mode.channels;
                    if (dump.Active()) openDump();
                } else {
                    mode = next;
                }
                logMode();
                warnSpatial();
            }
            if (voice) {
                XAUDIO2_VOICE_STATE st;
                voice->GetState(&st, XAUDIO2_VOICE_NOSAMPLESPLAYED);
                if (st.BuffersQueued >= 3) {
                    Sleep(2);
                    continue;
                }
            }
            float* b = &bufs[size_t(n % kSlots) * kFrames * kMaxChannels];
            const size_t samples = size_t(kFrames) * channels;
            // paused (app::Held): the mixer takes no time, so the game's sounds and music wait where they were;
            // muted, they play on unheard
            // and handing over to the next instance, which has its own sound
            if (app::Held() || kernel::g_relaunching) std::fill(b, b + samples, 0.0f);
            else {
                render(b, kFrames, channels);
                for (size_t i = 0; i < samples; i++) peak = std::max(peak, std::fabs(b[i]));
                if (app::Muted()) std::fill(b, b + samples, 0.0f);
            }
            dump.Write(b, kFrames);
            if (!voice) {
                // without a voice the mixer still takes its time: the game waits on its sounds ending
                Sleep(10);
                continue;
            }
            XAUDIO2_BUFFER xb{};
            xb.AudioBytes = uint32_t(samples * sizeof(float));
            xb.pAudioData = reinterpret_cast<const BYTE*>(b);
            if (const HRESULT hr = voice->SubmitSourceBuffer(&xb); FAILED(hr)) {
                if (!refused++) LOGE("audio: XAudio2 refused a piece of sound (0x%08lX)", static_cast<unsigned long>(hr));
                Sleep(10);  // nothing queues, so the mixer keeps its own time
                continue;
            }
            n++;  // only a submitted buffer takes a slot, XAudio2 still reads the queued ones
        }
    }).detach();
}

}  // namespace audio
