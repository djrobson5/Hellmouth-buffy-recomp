#pragma once
// AUDIO_DUMP: what the output sends to the device, written as a WAV of 32 bit float samples with any number of channels (a 6 channel
// file is front left, front right, centre, LFE, back left, back right). The header is made right again every 0.1 s, so a file from a
// process that was killed still reads, up to its last 0.1 s.
#include <cstdint>
#include <cstdio>
#include <string>

namespace audio {

// The dump's file name: base as given for the first file of the first instance; for an instance the game started for the next level
// (--relaunched) -<its process id> before the extension (pid is 0 for the first instance), and for each later speaker mode of the run -<n>.
inline std::string DumpPath(const std::string& base, uint32_t pid, uint32_t part) {
    std::string tail;
    if (pid) tail += "-" + std::to_string(pid);
    if (part) tail += "-" + std::to_string(part + 1);
    if (tail.empty()) return base;
    size_t dot = base.rfind('.'), slash = base.find_last_of("/\\");
    if (dot == std::string::npos || (slash != std::string::npos && dot < slash)) dot = base.size();
    return base.substr(0, dot) + tail + base.substr(dot);
}

class WavDump {
public:
    WavDump() = default;
    WavDump(const WavDump&) = delete;
    WavDump& operator=(const WavDump&) = delete;
    ~WavDump() { Close(); }

    bool Open(const char* path, uint32_t channels, uint32_t rate) {
        Close();
        f_ = std::fopen(path, "wb");
        if (!f_) return false;
        channels_ = channels;
        rate_ = rate;
        frames_ = since_ = 0;
        Header();
        return true;
    }
    // interleaved frames
    void Write(const float* samples, uint32_t frames) {
        if (!f_) return;
        std::fwrite(samples, sizeof(float), size_t(frames) * channels_, f_);
        frames_ += frames;
        since_ += frames;
        if (since_ >= rate_ / 10) {
            since_ = 0;
            Header();
            std::fflush(f_);
        }
    }
    void Close() {
        if (!f_) return;
        Header();
        std::fclose(f_);
        f_ = nullptr;
    }
    bool Active() const { return f_ != nullptr; }
    uint32_t Channels() const { return channels_; }

    static constexpr uint32_t kHeaderBytes = 80;

private:
    // RIFF, a WAVE_FORMAT_EXTENSIBLE fmt chunk (IEEE float), a fact chunk and the data chunk's header
    void Header() {
        uint8_t h[kHeaderBytes] = {};
        size_t at = 0;
        auto tag = [&](const char* t) { for (int i = 0; i < 4; i++) h[at++] = uint8_t(t[i]); };
        auto u16 = [&](uint32_t v) { h[at++] = uint8_t(v); h[at++] = uint8_t(v >> 8); };
        auto u32 = [&](uint32_t v) { u16(v & 0xFFFF); u16(v >> 16); };
        const uint64_t data = uint64_t(frames_) * channels_ * sizeof(float);
        const uint32_t data32 = data > 0xFFFFFFFFull - 80 ? 0xFFFFFFFFu - 80 : uint32_t(data);
        const uint32_t mask = channels_ == 2 ? 0x3 : channels_ == 6 ? 0x3F : channels_ >= 32 ? 0xFFFFFFFFu : (1u << channels_) - 1;
        tag("RIFF"); u32(kHeaderBytes - 8 + data32); tag("WAVE");
        tag("fmt "); u32(40);
        u16(0xFFFE); u16(channels_); u32(rate_); u32(rate_ * channels_ * 4); u16(channels_ * 4); u16(32);
        u16(22); u16(32); u32(mask);
        // KSDATAFORMAT_SUBTYPE_IEEE_FLOAT 00000003-0000-0010-8000-00AA00389B71
        static const uint8_t kFloat[16] = {3, 0, 0, 0, 0, 0, 0x10, 0, 0x80, 0, 0, 0xAA, 0, 0x38, 0x9B, 0x71};
        for (uint8_t b : kFloat) h[at++] = b;
        tag("fact"); u32(4); u32(uint32_t(frames_));
        tag("data"); u32(data32);
        std::fseek(f_, 0, SEEK_SET);
        std::fwrite(h, 1, sizeof h, f_);
        std::fseek(f_, 0, SEEK_END);
    }

    std::FILE* f_ = nullptr;
    uint32_t channels_ = 0, rate_ = 0;
    uint64_t frames_ = 0, since_ = 0;
};

}  // namespace audio
