#pragma once
// The format of the source voice XAudio2 plays the mixer through, with no Windows headers so that tools/checks/surround_check.cpp can check it on its own:
// the bytes of a WAVEFORMATEX (stereo, as it always was) or of a WAVEFORMATEXTENSIBLE (5.1), 32 bit float at the mixer's rate. Speaker order in
// the 5.1 mask is the mixer's: front left, front right, centre, LFE, back left, back right (KSAUDIO_SPEAKER_5POINT1, 0x3F).
#include <cstdint>
#include <cstring>

namespace audio {

#pragma pack(push, 1)
struct WaveFormat {
    // WAVEFORMATEX
    uint16_t tag;  // 3 (WAVE_FORMAT_IEEE_FLOAT), or 0xFFFE (WAVE_FORMAT_EXTENSIBLE)
    uint16_t channels;
    uint32_t rate;
    uint32_t bytes_per_second;
    uint16_t block_align;
    uint16_t bits;
    uint16_t extra_bytes;  // 0, or 22 with what follows
    // WAVEFORMATEXTENSIBLE's rest (only for 0xFFFE)
    uint16_t valid_bits;
    uint32_t channel_mask;
    uint8_t subtype[16];  // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT: 00000003-0000-0010-8000-00AA00389B71
};
#pragma pack(pop)

constexpr uint16_t kFormatFloat = 3, kFormatExtensible = 0xFFFE;
constexpr uint32_t kMask5Point1 = 0x3F;  // FL | FR | FC | LFE | BL | BR

// The format for the mixer's channels (2 or 6). Stereo is the plain 18 byte WAVEFORMATEX with no mask, as it always was (pass sizeof(WAVEFORMATEX),
// 18 bytes); 6 channels need the 40 byte extensible one, which names the speakers.
inline WaveFormat FloatFormat(uint16_t channels, uint32_t rate) {
    WaveFormat f{};
    f.channels = channels;
    f.rate = rate;
    f.bits = 32;
    f.block_align = uint16_t(channels * 4);
    f.bytes_per_second = rate * f.block_align;
    if (channels <= 2) {
        f.tag = kFormatFloat;
        return f;
    }
    f.tag = kFormatExtensible;
    f.extra_bytes = 22;
    f.valid_bits = 32;
    f.channel_mask = channels == 6 ? kMask5Point1 : 0;
    static const uint8_t kFloat[16] = {3, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
    std::memcpy(f.subtype, kFloat, sizeof kFloat);
    return f;
}

}  // namespace audio
