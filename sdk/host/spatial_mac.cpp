// "Spatial headphones": the 5.1 mix through AUSpatialMixer, see spatial_mac.h.
//
// The unit is set up the way that was measured to render a hand made 5.1 bed correctly on macOS 27: one input bus of 6 non interleaved
// float channels at the output rate, labelled MPEG 5.1 A (L R C LFE Ls Rs, which is the mixer's own channel order), 2 non interleaved
// channels out, the spatialisation left to the output type (headphones) and the input played as an ambience bed (every channel a speaker
// of a room round the listener, not a point), all set before the unit is initialised. It is then driven by hand: AudioUnitRender with a
// callback that hands it the block and a sample time that only rises.
//
// No head tracking: the property is set to 0 on purpose. The personalised HRTF mode is left at its default, which follows the system's
// preference (Auto). Every symbol used is in macOS 13.0's AudioToolbox (the head tracking property is 12.3, the HRTF mode, which is not
// touched, 13.0), so nothing here needs an availability check against this build's deployment target; a Mac that lacks the unit or a
// property fails in Create and the caller falls back.
#include "spatial_mac.h"

#include <AudioToolbox/AudioToolbox.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>

namespace audio::spatial {

namespace {
constexpr UInt32 kIn = 6, kOut = 2;
constexpr UInt32 kSlice = 4096;  // frames in a call to the unit: the most it is set up for
}  // namespace

struct Unit {
    AudioUnit au = nullptr;
    bool initialized = false;
    Float64 time = 0;     // the sample time of the next render: it only rises
    UInt32 frames = 0;    // the block that the input callback hands over
    float in[kIn][kSlice];
    float out[kOut][kSlice];
};

namespace {

AudioStreamBasicDescription Format(UInt32 channels, uint32_t rate) {
    AudioStreamBasicDescription f = {};
    f.mSampleRate = rate;
    f.mFormatID = kAudioFormatLinearPCM;
    f.mFormatFlags = UInt32(kAudioFormatFlagsNativeFloatPacked) | UInt32(kAudioFormatFlagIsNonInterleaved);
    f.mChannelsPerFrame = channels;
    f.mBitsPerChannel = 32;
    f.mBytesPerFrame = 4;
    f.mBytesPerPacket = 4;
    f.mFramesPerPacket = 1;
    return f;
}

// the unit asks for its input: the block that Process planted in the planar buffers
OSStatus Input(void* ref, AudioUnitRenderActionFlags*, const AudioTimeStamp*, UInt32, UInt32 frames, AudioBufferList* io) {
    Unit* u = static_cast<Unit*>(ref);
    for (UInt32 i = 0; i < io->mNumberBuffers; i++) {
        AudioBuffer& b = io->mBuffers[i];
        const UInt32 ch = std::min(i, kIn - 1);
        if (!b.mData) {
            b.mData = u->in[ch];
            b.mDataByteSize = frames * 4;
        } else if (b.mData != u->in[ch]) {
            std::memcpy(b.mData, u->in[ch], std::min<size_t>(b.mDataByteSize, frames * 4));
        }
    }
    return noErr;
}

// the same curve as the mixer's own soft clip (dsound.cpp Render): above 0.8 bent smoothly towards 1
inline float SoftClip(float v) {
    const float x = std::fabs(v);
    return x > 0.8f ? std::copysign(0.8f + 0.2f * std::tanh((x - 0.8f) / 0.2f), v) : v;
}

// a step that failed, as text for the log
bool Failed(OSStatus s, const char* what, std::string* why) {
    if (s == noErr) return false;
    if (why) {
        char b[96];
        std::snprintf(b, sizeof b, "%s failed (OSStatus %d)", what, int(s));
        *why = b;
    }
    return true;
}

}  // namespace

Unit* Create(uint32_t rate, std::string* why) {
    AudioComponentDescription d = {};
    d.componentType = kAudioUnitType_Mixer;
    d.componentSubType = kAudioUnitSubType_SpatialMixer;
    d.componentManufacturer = kAudioUnitManufacturer_Apple;
    AudioComponent comp = AudioComponentFindNext(nullptr, &d);
    if (!comp) {
        if (why) *why = "this macOS has no spatial mixer";
        return nullptr;
    }
    Unit* u = new Unit();
    auto fail = [&] {
        Destroy(u);
        return nullptr;
    };
    if (Failed(AudioComponentInstanceNew(comp, &u->au), "AudioComponentInstanceNew", why)) {
        u->au = nullptr;
        return fail();
    }
    auto set = [&](AudioUnitPropertyID id, AudioUnitScope scope, const void* data, UInt32 size, const char* what) {
        return !Failed(AudioUnitSetProperty(u->au, id, scope, 0, data, size), what, why);
    };
    const UInt32 buses = 1, slice = kSlice;
    const AudioStreamBasicDescription in = Format(kIn, rate), out = Format(kOut, rate);
    AudioChannelLayout layout_in = {}, layout_out = {};
    layout_in.mChannelLayoutTag = kAudioChannelLayoutTag_MPEG_5_1_A;  // L R C LFE Ls Rs
    layout_out.mChannelLayoutTag = kAudioChannelLayoutTag_Stereo;
    const UInt32 algorithm = kSpatializationAlgorithm_UseOutputType, mode = kSpatialMixerSourceMode_AmbienceBed;
    const UInt32 output = kSpatialMixerOutputType_Headphones, tracking = 0;
    const AURenderCallbackStruct callback = {Input, u};
    if (!set(kAudioUnitProperty_ElementCount, kAudioUnitScope_Input, &buses, sizeof buses, "input bus count") ||
        !set(kAudioUnitProperty_MaximumFramesPerSlice, kAudioUnitScope_Global, &slice, sizeof slice, "maximum frames") ||
        !set(kAudioUnitProperty_StreamFormat, kAudioUnitScope_Input, &in, sizeof in, "input format") ||
        !set(kAudioUnitProperty_StreamFormat, kAudioUnitScope_Output, &out, sizeof out, "output format") ||
        !set(kAudioUnitProperty_AudioChannelLayout, kAudioUnitScope_Input, &layout_in, sizeof layout_in, "input layout") ||
        !set(kAudioUnitProperty_AudioChannelLayout, kAudioUnitScope_Output, &layout_out, sizeof layout_out, "output layout") ||
        !set(kAudioUnitProperty_SpatializationAlgorithm, kAudioUnitScope_Input, &algorithm, sizeof algorithm, "spatialisation") ||
        !set(kAudioUnitProperty_SpatialMixerSourceMode, kAudioUnitScope_Input, &mode, sizeof mode, "source mode") ||
        !set(kAudioUnitProperty_SpatialMixerOutputType, kAudioUnitScope_Global, &output, sizeof output, "output type") ||
        !set(kAudioUnitProperty_SetRenderCallback, kAudioUnitScope_Input, &callback, sizeof callback, "input callback"))
        return fail();
    // head tracking off, whatever the default is; a Mac that does not know the property has nothing to switch off
    AudioUnitSetProperty(u->au, kAudioUnitProperty_SpatialMixerEnableHeadTracking, kAudioUnitScope_Global, 0, &tracking, sizeof tracking);
    if (Failed(AudioUnitInitialize(u->au), "AudioUnitInitialize", why)) return fail();
    u->initialized = true;
    return u;
}

bool Process(Unit* u, const float* in6, float* out2, uint32_t frames) {
    const float trim = std::pow(10.0f, kTrimDb / 20.0f);
    bool ok = true;
    for (uint32_t done = 0; done < frames;) {
        const uint32_t n = std::min(frames - done, uint32_t(kSlice));
        const float* in = in6 + size_t(done) * kIn;
        float* out = out2 + size_t(done) * kOut;
        for (uint32_t i = 0; i < n; i++)
            for (UInt32 c = 0; c < kIn; c++) u->in[c][i] = in[i * kIn + c];
        struct {
            AudioBufferList list;
            AudioBuffer more[kOut - 1];
        } abl = {};
        abl.list.mNumberBuffers = kOut;
        for (UInt32 c = 0; c < kOut; c++) abl.list.mBuffers[c] = {1, n * 4, u->out[c]};
        AudioTimeStamp stamp = {};
        stamp.mFlags = kAudioTimeStampSampleTimeValid;
        stamp.mSampleTime = u->time;
        AudioUnitRenderActionFlags flags = 0;
        if (AudioUnitRender(u->au, &flags, &stamp, 0, n, &abl.list) == noErr) {
            u->time += n;
            for (uint32_t i = 0; i < n; i++)
                for (UInt32 c = 0; c < kOut; c++) out[i * kOut + c] = SoftClip(u->out[c][i] * trim);
        } else {
            // no render: the 5.1 folded to stereo with the usual weights, so the sound goes on
            ok = false;
            for (uint32_t i = 0; i < n; i++) {
                const float* s = in + i * kIn;
                out[i * kOut] = SoftClip(0.5f * (s[0] + 0.707f * (s[2] + s[4])));
                out[i * kOut + 1] = SoftClip(0.5f * (s[1] + 0.707f * (s[2] + s[5])));
            }
        }
        done += n;
    }
    return ok;
}

void Destroy(Unit* u) {
    if (!u) return;
    if (u->au) {
        if (u->initialized) AudioUnitUninitialize(u->au);
        AudioComponentInstanceDispose(u->au);
    }
    delete u;
}

}  // namespace audio::spatial
