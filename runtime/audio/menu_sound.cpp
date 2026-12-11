// The in-game menu's sounds (menu_sound.h). The recipes are the mock's, sample by sample: what the mock's Web Audio nodes do, done here with
// the formulas of the Web Audio specification (an exponential ramp is v0 * (v1 / v0) ^ x, the band-pass biquad is the cookbook's with
// b0 = alpha, b1 = 0, b2 = -alpha, a0 = 1 + alpha, a1 = -2 cos w0, a2 = 1 - alpha for alpha = sin w0 / (2 Q)).
#include "audio/menu_sound.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <mutex>

#include "audio/audio.h"

namespace audio::menu_sound {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr double kFloor = 0.0001;   // the gain's start and end: the ramps cannot reach 0
constexpr double kAttack = 0.008;   // seconds up to the gain
constexpr double kQ = 3;            // the sweep's band-pass

enum class Wave : uint8_t { Sine, Triangle };

struct Part {
    bool sweep;          // band-passed noise, else an oscillator
    double at, dur;      // seconds from the cue's start
    double f0, f1;       // Hz at the start and the end of the part (exponential)
    Wave wave;
    double gain;
};

Part Tone(double at, double f0, double f1, double dur, Wave w, double gain) { return {false, at, dur, f0, f1, w, gain}; }
Part Sweep(double at, double dur, double fa, double fb, double gain) { return {true, at, dur, fa, fb, Wave::Sine, gain}; }

// the mock's `sfx`
std::vector<Part> Recipe(MenuCue cue, float value) {
    constexpr Wave sin = Wave::Sine, tri = Wave::Triangle;
    switch (cue) {
        case MenuCue::Move: return {Tone(0, 1250, 980, 0.05, sin, 0.07), Tone(0.07, 1250, 980, 0.05, sin, 0.02)};
        case MenuCue::Edge: return {Tone(0, 180, 120, 0.07, tri, 0.08)};
        case MenuCue::Adjust: {
            const double f = 420 + double(std::clamp(value, 0.0f, 1.0f)) * 700;
            return {Tone(0, f, f * 1.02, 0.04, tri, 0.06)};
        }
        case MenuCue::On: return {Tone(0, 660, 660, 0.06, sin, 0.08), Tone(0.06, 990, 990, 0.09, sin, 0.08)};
        case MenuCue::Off: return {Tone(0, 990, 990, 0.06, sin, 0.07), Tone(0.06, 620, 620, 0.09, sin, 0.07)};
        case MenuCue::Page: return {Sweep(0, 0.2, 500, 2600, 0.09), Tone(0.05, 330, 495, 0.12, sin, 0.05)};
        case MenuCue::Select: return {Tone(0, 523, 523, 0.32, sin, 0.05), Tone(0.03, 784, 784, 0.32, sin, 0.05), Tone(0.06, 1046, 1046, 0.32, sin, 0.05)};
        case MenuCue::Open: return {Sweep(0, 0.4, 200, 1400, 0.06), Tone(0, 110, 220, 0.45, sin, 0.09), Tone(0.18, 660, 880, 0.3, tri, 0.035)};
        case MenuCue::Close: return {Sweep(0, 0.3, 1400, 220, 0.05), Tone(0, 240, 95, 0.35, sin, 0.09)};
        case MenuCue::Dialog: return {Tone(0, 220, 220, 0.25, sin, 0.07), Tone(0.04, 330, 330, 0.25, sin, 0.05)};
        case MenuCue::Listen: return {Tone(0, 520, 780, 0.18, sin, 0.06), Tone(0.1, 780, 1040, 0.16, tri, 0.03)};
        case MenuCue::Bound: return {Tone(0, 784, 784, 0.16, sin, 0.07), Tone(0.05, 1175, 1175, 0.16, sin, 0.07)};
        default: return {};
    }
}

// xorshift64*: the same noise every time
struct Rng {
    uint64_t x;
    double Next() {  // -1 up to 1
        x ^= x >> 12;
        x ^= x << 25;
        x ^= x >> 27;
        const uint64_t r = x * 0x2545F4914F6CDD1DULL;
        return double(r >> 11) * (2.0 / 9007199254740992.0) - 1.0;
    }
};

// the gain: kFloor to `gain` over the attack (or `rise` seconds), then down to kFloor at the end
double Envelope(double u, double dur, double rise, double gain) {
    if (u < rise) return kFloor * std::pow(gain / kFloor, u / rise);
    return gain * std::pow(kFloor / gain, std::min(1.0, (u - rise) / (dur - rise)));
}

double Osc(Wave w, double phase) {
    const double p = std::fmod(phase, 2 * kPi);
    if (w == Wave::Sine) return std::sin(p);
    // the triangle of the Web Audio oscillator: 0 at the start, up to 1 at a quarter, down to -1 at three quarters
    return p < kPi / 2 ? p * 2 / kPi : p < 3 * kPi / 2 ? 2 - p * 2 / kPi : p * 2 / kPi - 4;
}

size_t Samples(double seconds) { return size_t(std::llround(seconds * kRate)); }

std::vector<float> Render(const std::vector<Part>& parts, uint64_t seed) {
    double total = 0;
    for (const Part& p : parts) total = std::max(total, p.at + p.dur);
    std::vector<float> out(Samples(total), 0.0f);
    Rng rng{seed};
    for (const Part& p : parts) {
        const size_t start = Samples(p.at), len = p.sweep ? size_t(std::floor(kRate * p.dur)) : Samples(p.dur);
        double phase = 0, x1 = 0, x2 = 0, y1 = 0, y2 = 0;
        for (size_t i = 0; i < len && start + i < out.size(); i++) {
            const double u = double(i) / kRate;                    // seconds into the part
            const double f = p.f0 * std::pow(p.f1 / p.f0, u / p.dur);
            double s;
            if (!p.sweep) {
                s = Osc(p.wave, phase) * Envelope(u, p.dur, kAttack, p.gain);
                phase += 2 * kPi * f / kRate;
            } else {
                const double x0 = rng.Next(), w0 = 2 * kPi * f / kRate, alpha = std::sin(w0) / (2 * kQ);
                const double b0 = alpha, b2 = -alpha, a0 = 1 + alpha, a1 = -2 * std::cos(w0), a2 = 1 - alpha;
                const double y0 = (b0 * x0 + b2 * x2 - a1 * y1 - a2 * y2) / a0;  // b1 is 0
                x2 = x1;
                x1 = x0;
                y2 = y1;
                y1 = y0;
                s = y0 * Envelope(u, p.dur, p.dur * 0.3, p.gain);
            }
            out[start + i] += float(s);
        }
    }
    return out;
}

constexpr int kCues = int(MenuCue::kCount);

struct Bank {
    std::vector<float> cue[kCues];
    std::vector<float> adjust[kAdjustSteps];
};
Bank g_bank;
std::once_flag g_once;
std::atomic<bool> g_ready{false};

int AdjustIndex(float value) { return int(std::lround(std::clamp(value, 0.0f, 1.0f) * (kAdjustSteps - 1))); }

// ---- from the menu's threads to the sound thread: a ring of codes, 0 for an empty place ----
constexpr uint32_t kRing = 64;  // a power of two
std::atomic<uint16_t> g_ring[kRing];
std::atomic<uint32_t> g_write{0};  // the next place to claim, any thread
uint32_t g_read = 0;                // the sound thread's
std::atomic<uint64_t> g_started{0};

// ---- the cues playing now: the sound thread's alone ----
struct Voice {
    const float* data = nullptr;
    uint32_t len = 0, pos = 0;
};
constexpr int kVoices = 8;
Voice g_voices[kVoices];

void StartVoice(uint16_t code) {
    const MenuCue cue = MenuCue(code & 0xFF);
    if (int(cue) <= 0 || int(cue) >= kCues) return;
    const std::vector<float>& b = cue == MenuCue::Adjust ? g_bank.adjust[(code >> 8) % kAdjustSteps] : g_bank.cue[int(cue)];
    if (b.empty()) return;
    int slot = 0;
    for (int i = 0; i < kVoices; i++) {
        if (!g_voices[i].data) {
            slot = i;
            break;
        }
        if (g_voices[i].pos > g_voices[slot].pos) slot = i;  // none free: the oldest goes
    }
    g_voices[slot] = {b.data(), uint32_t(b.size()), 0};
    g_started.fetch_add(1, std::memory_order_relaxed);
}

}  // namespace

std::vector<float> Synthesize(MenuCue cue, float value) {
    return Render(Recipe(cue, value), 0x9E3779B97F4A7C15ULL ^ (uint64_t(cue) * 0xBF58476D1CE4E5B9ULL));
}

void Init() {
    std::call_once(g_once, [] {
        for (int c = 1; c < kCues; c++)
            if (MenuCue(c) != MenuCue::Adjust) g_bank.cue[c] = Synthesize(MenuCue(c));
        for (int i = 0; i < kAdjustSteps; i++) g_bank.adjust[i] = Synthesize(MenuCue::Adjust, float(i) / float(kAdjustSteps - 1));
        g_ready.store(true, std::memory_order_release);
    });
}

const std::vector<float>& Buffer(MenuCue cue, float value) {
    Init();
    static const std::vector<float> none;
    if (int(cue) <= 0 || int(cue) >= kCues) return none;
    return cue == MenuCue::Adjust ? g_bank.adjust[AdjustIndex(value)] : g_bank.cue[int(cue)];
}

uint64_t Started() { return g_started.load(std::memory_order_relaxed); }

void Play(MenuCue cue, float value) {
    if (int(cue) <= 0 || int(cue) >= kCues) return;
    const uint16_t code = uint16_t(uint16_t(cue) | (cue == MenuCue::Adjust ? uint16_t(AdjustIndex(value) << 8) : 0));
    const uint32_t at = g_write.fetch_add(1, std::memory_order_relaxed) & (kRing - 1);
    g_ring[at].store(code, std::memory_order_release);
}

void Mix(float* out, uint32_t frames, uint32_t channels) {
    if (!out || !frames || !channels) return;
    if (!g_ready.load(std::memory_order_acquire)) Init();
    // new cues: a place that is claimed but not yet written is waited for until the next piece
    for (;;) {
        std::atomic<uint16_t>& a = g_ring[g_read & (kRing - 1)];
        const uint16_t code = a.load(std::memory_order_acquire);
        if (!code) break;
        a.store(0, std::memory_order_relaxed);
        g_read++;
        StartVoice(code);
    }
    bool any = false;
    for (const Voice& v : g_voices) any = any || v.data;
    if (!any) return;
    constexpr uint32_t kChunk = 256;
    float sum[kChunk];
    for (uint32_t done = 0; done < frames; done += kChunk) {
        const uint32_t n = std::min(kChunk, frames - done);
        std::fill(sum, sum + n, 0.0f);
        for (Voice& v : g_voices) {
            if (!v.data) continue;
            const uint32_t m = std::min(n, v.len - v.pos);
            for (uint32_t i = 0; i < m; i++) sum[i] += v.data[v.pos + i];
            v.pos += m;
            if (v.pos >= v.len) v = Voice{};
        }
        float* o = out + size_t(done) * channels;
        for (uint32_t i = 0; i < n; i++) {
            o[size_t(i) * channels] = std::clamp(o[size_t(i) * channels] + sum[i], -1.0f, 1.0f);
            if (channels > 1) o[size_t(i) * channels + 1] = std::clamp(o[size_t(i) * channels + 1] + sum[i], -1.0f, 1.0f);
        }
    }
}

}  // namespace audio::menu_sound
