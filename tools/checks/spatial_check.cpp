// "Spatial headphones" (host/spatial_mac.cpp): the 5.1 mix through AUSpatialMixer, driven through its own interface with noise, with no
// game, no window and no sound device (the unit is rendered by hand). Checks where each channel lands, the level against plain stereo, the
// ceiling and that the unit can be made, used, destroyed and made again, as F10 does when the setting changes. Prints a PASS or FAIL line for
// each case, and the numbers it measured; exits 1 if any is wrong. Mac only: tools/checks/check_surround.sh builds and runs it.
#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <cstdio>
#include <string>
#include <vector>

#include "spatial_mac.h"

namespace {

int g_fail = 0;
constexpr uint32_t kRate = 48000, kBlock = 480, kCh = 6;
const char* const kName[kCh] = {"FL", "FR", "FC", "LFE", "BL", "BR"};

void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail = 1;
}

struct Noise {
    uint32_t s;
    float b0 = 0, b1 = 0, b2 = 0, b3 = 0, b4 = 0, b5 = 0, b6 = 0;
    explicit Noise(uint32_t seed) : s(seed) {}
    float White() {  // uniform, -1 to 1 (xorshift)
        s ^= s << 13;
        s ^= s >> 17;
        s ^= s << 5;
        return float(s) / 2147483648.0f - 1.0f;
    }
    float Pink() {  // Paul Kellet's filter: about -3 dB a octave
        const float w = White();
        b0 = 0.99886f * b0 + w * 0.0555179f;
        b1 = 0.99332f * b1 + w * 0.0750759f;
        b2 = 0.96900f * b2 + w * 0.1538520f;
        b3 = 0.86650f * b3 + w * 0.3104856f;
        b4 = 0.55000f * b4 + w * 0.5329522f;
        b5 = -0.7616f * b5 - w * 0.0168980f;
        const float p = b0 + b1 + b2 + b3 + b4 + b5 + b6 + w * 0.5362f;
        b6 = w * 0.115926f;
        return p;
    }
};

double Db(double power) { return 10.0 * std::log10(power + 1e-30); }

// n frames of noise at rms_db dBFS RMS (pink or white), one channel
std::vector<float> Make(uint32_t seed, bool pink, double rms_db, uint32_t n) {
    Noise g(seed);
    std::vector<float> x(n);
    double sum = 0;
    for (auto& v : x) {
        v = pink ? g.Pink() : g.White();
        sum += double(v) * v;
    }
    const float k = float(std::pow(10.0, rms_db / 20.0) / std::sqrt(sum / n));
    for (auto& v : x) v *= k;
    return x;
}

struct Result {
    std::vector<float> l, r;
    double peak = 0;
    bool finite = true;
};

// the six channels (empty = silent) through one unit in blocks of kBlock frames, as the host feeds it, or in one call (block 0)
Result Run(const std::vector<float> ch[kCh], uint32_t frames, uint32_t block = kBlock) {
    Result res;
    std::string why;
    audio::spatial::Unit* u = audio::spatial::Create(kRate, &why);
    if (!u) {
        std::printf("FAIL  the unit cannot be made: %s\n", why.c_str());
        g_fail = 1;
        return res;
    }
    std::vector<float> in(size_t(frames) * kCh), out(size_t(frames) * 2);
    for (uint32_t i = 0; i < frames; i++)
        for (uint32_t c = 0; c < kCh; c++) in[size_t(i) * kCh + c] = ch[c].empty() ? 0.0f : ch[c][i];
    bool ok = true;
    for (uint32_t at = 0; at < frames; at += block ? block : frames) {
        const uint32_t n = block ? std::min(block, frames - at) : frames;
        ok &= audio::spatial::Process(u, &in[size_t(at) * kCh], &out[size_t(at) * 2], n);
    }
    audio::spatial::Destroy(u);
    if (!ok) {
        std::printf("FAIL  the unit failed to render\n");
        g_fail = 1;
    }
    for (uint32_t i = 0; i < frames; i++) {
        res.l.push_back(out[size_t(i) * 2]);
        res.r.push_back(out[size_t(i) * 2 + 1]);
        for (int c = 0; c < 2; c++) {
            const float v = out[size_t(i) * 2 + c];
            res.finite &= std::isfinite(v);
            res.peak = std::max(res.peak, double(std::fabs(v)));
        }
    }
    return res;
}

// power of a signal after the unit's start (0.25 s), in dBFS
double LevelDb(const std::vector<float>& x) {
    const size_t skip = kRate / 4;
    double sum = 0;
    for (size_t i = skip; i < x.size(); i++) sum += double(x[i]) * x[i];
    return Db(sum / double(x.size() - skip));
}
// the two channels' average power
double BothDb(const Result& r) { return Db((std::pow(10.0, LevelDb(r.l) / 10) + std::pow(10.0, LevelDb(r.r) / 10)) / 2); }
double BothDbIn(const std::vector<float>& a, const std::vector<float>& b) {
    return Db((std::pow(10.0, LevelDb(a) / 10) + std::pow(10.0, LevelDb(b) / 10)) / 2);
}

}  // namespace

int main() {
    const uint32_t n = kRate * 2;  // 2 s of each
    // each channel alone: left minus right, in dB
    double balance[kCh] = {};
    for (uint32_t c = 0; c < kCh; c++) {
        std::vector<float> ch[kCh];
        ch[c] = Make(11 + c, false, -20, n);
        Result r = Run(ch, n);
        balance[c] = LevelDb(r.l) - LevelDb(r.r);
        std::printf("     %-3s alone: L %.1f R %.1f dBFS, L-R %+.1f dB\n", kName[c], LevelDb(r.l), LevelDb(r.r), balance[c]);
    }
    Check(balance[0] > 3 && balance[4] > 3, "front left and back left sound in the left ear more than the right (L-R over 3 dB)");
    Check(balance[1] < -3 && balance[5] < -3, "front right and back right sound in the right ear more");
    Check(std::fabs(balance[2]) <= 2, "the centre is within 2 dB between the ears");
    // the level against plain stereo: the same noise on the front pair, unprocessed and through the unit with its trim
    {
        struct Case { const char* name; bool pink, same; };
        for (Case k : {Case{"white, left and right independent", false, false}, Case{"pink, left and right independent", true, false},
                       Case{"pink, left and right the same (a phantom centre)", true, true}, Case{"white, left and right the same", false, true}}) {
            std::vector<float> ch[kCh];
            ch[0] = Make(21, k.pink, -20, n);
            ch[1] = k.same ? ch[0] : Make(22, k.pink, -20, n);
            Result r = Run(ch, n);
            const double gap = BothDb(r) - BothDbIn(ch[0], ch[1]);
            char what[160];
            std::snprintf(what, sizeof what, "stereo level, %s: %+.2f dB from the unprocessed mix after the %.1f dB trim (%+.2f before it); within 1.5 dB",
                          k.name, gap, audio::spatial::kTrimDb, gap - audio::spatial::kTrimDb);
            Check(std::fabs(gap) <= 1.5, what);
        }
    }
    // a mix with sound at the back is louder than stereo: about 2 to 4 dB before the trim (informative), and never over 1
    {
        std::vector<float> ch[kCh];
        for (uint32_t c = 0; c < kCh; c++) ch[c] = Make(31 + c, false, -20, n);
        ch[3].clear();
        Result r = Run(ch, n);
        std::printf("     FL FR FC BL BR white at -20 dBFS each: out L %.1f R %.1f dBFS\n", LevelDb(r.l), LevelDb(r.r));
    }
    {
        std::vector<float> ch[kCh];
        for (uint32_t c = 0; c < kCh; c++) ch[c] = Make(41 + c, true, -3, n);  // far louder than a game mix
        Result r = Run(ch, n);
        char what[120];
        std::snprintf(what, sizeof what, "all six channels at -3 dBFS RMS: no sample above 1.0 (peak %.3f) and none that is not a number", r.peak);
        Check(r.peak <= 1.0 && r.finite, what);
        std::vector<float> sq[kCh];
        sq[0].assign(n, 0.0f);
        sq[1].assign(n, 0.0f);
        for (uint32_t i = 0; i < n; i++) sq[0][i] = sq[1][i] = (i / 100) % 2 ? 1.0f : -1.0f;
        Result s = Run(sq, n);
        std::snprintf(what, sizeof what, "a full scale square wave on the front pair: no sample above 1.0 (peak %.3f)", s.peak);
        Check(s.peak <= 1.0 && s.finite, what);
    }
    // silence stays silent
    {
        std::vector<float> ch[kCh];
        Result r = Run(ch, kRate);
        Check(r.peak < 1e-4 && r.finite, "silence in, silence out");
    }
    // one call for the lot, or a block at a time: the same sound (blocks of 480 are the host's, and the unit takes up to 4096 frames a call)
    {
        std::vector<float> ch[kCh];
        ch[0] = Make(51, true, -20, n);
        ch[5] = Make(52, true, -20, n);
        Result blocks = Run(ch, n), whole = Run(ch, n, 0), odd = Run(ch, n, 1000);
        char what[160];
        std::snprintf(what, sizeof what, "480 frames a call, 1000 frames and %u frames at once give the same level (%.2f, %.2f, %.2f dBFS)", n,
                      BothDb(blocks), BothDb(odd), BothDb(whole));
        Check(std::fabs(BothDb(blocks) - BothDb(whole)) < 0.3 && std::fabs(BothDb(blocks) - BothDb(odd)) < 0.3 && whole.finite, what);
    }
    // F10: make, play, destroy, make again, several times; and a second unit made while the first lives
    {
        std::vector<float> ch[kCh];
        ch[0] = Make(61, false, -20, n);
        ch[4] = Make(62, false, -20, n);
        double first = 0, again = 0, ms = 0;
        bool same = true;
        for (int i = 0; i < 4; i++) {
            const auto t = std::chrono::steady_clock::now();
            std::string why;
            audio::spatial::Unit* probe = audio::spatial::Create(kRate, &why);
            ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t).count();
            if (!probe) { same = false; break; }
            audio::spatial::Destroy(probe);
            Result r = Run(ch, n);
            (i == 0 ? first : again) = BothDb(r);
            same &= i == 0 || std::fabs(again - first) < 0.3;
        }
        char what[160];
        std::snprintf(what, sizeof what, "make, play, destroy and make again, four times: the same sound each time (%.2f dBFS; making a unit took %.0f ms)", first, ms);
        Check(same, what);
        audio::spatial::Unit* a = audio::spatial::Create(kRate);
        audio::spatial::Unit* b = audio::spatial::Create(kRate);
        Check(a && b, "two units can live at once (a switch that makes the new one before it drops the old one)");
        audio::spatial::Destroy(a);
        audio::spatial::Destroy(b);
        audio::spatial::Destroy(nullptr);
    }
    return g_fail;
}
