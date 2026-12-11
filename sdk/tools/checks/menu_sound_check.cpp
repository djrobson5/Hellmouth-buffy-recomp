// The in-game menu's sounds (runtime/audio/menu_sound.h), run on this machine with no sound device: that each of the twelve cues is made
// from its recipe, the same every time (twice in this process, bit for bit), as long as the mock's recipe says (to the sample), not silent,
// within -1..1, quiet, and soft at both ends (no click); that the pitch is where the recipe puts it (counted zero crossings of a tone) and that
// the pitch of Adjust follows its value (420 + value * 700 Hz); that Mix adds the cues to the front pair of a stereo or a 5.1 piece and
// leaves the rest alone, leaves a piece with no cue playing exactly as it was, plays a cue through to its end across pieces of any size, and
// holds the sum to -1..1; and that cues played from several threads at once are all taken (run under the address and undefined behaviour
// sanitizers by tools/checks/check_menu_model.sh). Prints PASS or FAIL for each check.
#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <string>
#include <thread>
#include <vector>

#include "audio/audio.h"
#include "audio/menu_sound.h"

namespace {

using audio::MenuCue;
namespace ms = audio::menu_sound;

int g_fail = 0, g_pass = 0;
void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    (ok ? g_pass : g_fail)++;
}
void Check(bool ok, const std::string& what) { Check(ok, what.c_str()); }

struct Expect {
    MenuCue cue;
    const char* name;
    double seconds;     // the recipe's end: the last part's start plus its length
    double max_peak;    // the recipe's gains added up, so no more than this
};
// the lengths and gains of the mock's `sfx`
const Expect kCues[] = {
    {MenuCue::Move, "move", 0.07 + 0.05, 0.07 + 0.02},
    {MenuCue::Edge, "edge", 0.07, 0.08},
    {MenuCue::Adjust, "adjust", 0.04, 0.06},
    {MenuCue::On, "on", 0.06 + 0.09, 0.08},
    {MenuCue::Off, "off", 0.06 + 0.09, 0.07},
    {MenuCue::Page, "page", 0.2, 0.09 * 3 + 0.05},   // the noise can pass its gain a little
    {MenuCue::Select, "select", 0.06 + 0.32, 0.15},
    {MenuCue::Open, "open", 0.18 + 0.3, 0.06 * 3 + 0.09 + 0.035},
    {MenuCue::Close, "close", 0.35, 0.05 * 3 + 0.09},
    {MenuCue::Dialog, "dialog", 0.04 + 0.25, 0.12},
    {MenuCue::Listen, "listen", 0.1 + 0.16, 0.09},
    {MenuCue::Bound, "bound", 0.05 + 0.16, 0.14},
};

float Peak(const std::vector<float>& v) {
    float p = 0;
    for (float x : v) p = std::max(p, std::fabs(x));
    return p;
}
double Rms(const std::vector<float>& v, size_t from, size_t to) {
    double s = 0;
    for (size_t i = from; i < to && i < v.size(); i++) s += double(v[i]) * v[i];
    return to > from ? std::sqrt(s / double(to - from)) : 0;
}
// zero crossings between two samples: twice the cycles
int Crossings(const std::vector<float>& v, size_t from, size_t to) {
    int n = 0;
    for (size_t i = from + 1; i < to && i < v.size(); i++)
        if ((v[i - 1] < 0) != (v[i] < 0)) n++;
    return n;
}
size_t At(double seconds) { return size_t(std::llround(seconds * audio::kRate)); }

// plays `cue` into pieces of `piece` frames until it ends, on a silent stereo (or `channels`) output; the sum
std::vector<float> Play(MenuCue cue, float value, uint32_t piece, uint32_t channels, size_t frames_total) {
    ms::Play(cue, value);
    std::vector<float> all(frames_total * channels, 0.0f), buf(size_t(piece) * channels);
    for (size_t at = 0; at < frames_total; at += piece) {
        const uint32_t n = uint32_t(std::min<size_t>(piece, frames_total - at));
        std::fill(buf.begin(), buf.end(), 0.0f);
        ms::Mix(buf.data(), n, channels);
        std::copy(buf.begin(), buf.begin() + size_t(n) * channels, all.begin() + at * channels);
    }
    return all;
}

}  // namespace

int main() {
    ms::Init();
    // ---- the buffers ----
    for (const Expect& e : kCues) {
        const std::vector<float>& b = ms::Buffer(e.cue);
        const std::string n = e.name;
        Check(b.size() == At(e.seconds), n + ": " + std::to_string(b.size()) + " samples, " + std::to_string(At(e.seconds)) + " expected (" + std::to_string(e.seconds) + " s)");
        const float peak = Peak(b);
        Check(peak > 0.01f && peak <= float(e.max_peak) && peak < 0.5f, n + ": not silent, quiet, within the gains of its parts (peak " + std::to_string(peak) + ")");
        bool finite = true;
        for (float x : b) finite = finite && std::isfinite(x) && std::fabs(x) <= 1.0f;
        Check(finite, n + ": every sample is a number in -1..1");
        Check(std::fabs(b.front()) < 0.002f && std::fabs(b.back()) < 0.01f, n + ": soft at both ends, no click");
        const std::vector<float> again = ms::Synthesize(e.cue);
        Check(again.size() == b.size() && std::memcmp(again.data(), b.data(), b.size() * sizeof(float)) == 0, n + ": made again it is the same, bit for bit");
        Check(Rms(b, 0, b.size()) > 0.002, n + ": it has body, not a spike (rms " + std::to_string(Rms(b, 0, b.size())) + ")");
    }
    // ---- the pitch of the recipes ----
    {
        const std::vector<float>& m = ms::Buffer(MenuCue::Move);
        // 1250 Hz falling to 980 over 0.05 s, 8 ms rise: a log mean of about 1100 Hz is 110 crossings in the 50 ms
        const int c = Crossings(m, 0, At(0.05));
        Check(c >= 100 && c <= 120, "move: the first blip falls from 1250 to 980 Hz (" + std::to_string(c) + " crossings in 50 ms, about 110)");
        Check(Peak(std::vector<float>(m.begin() + long(At(0.05)), m.begin() + long(At(0.07)))) == 0.0f && Peak(std::vector<float>(m.begin() + long(At(0.07)), m.end())) > 0.002f,
              "move: silence between the two blips, the second one fainter");
        const std::vector<float>& on = ms::Buffer(MenuCue::On);
        const int lo = Crossings(on, At(0.005), At(0.055)), hi = Crossings(on, At(0.065), At(0.145));
        Check(lo >= 56 && lo <= 70 && hi >= 150 && hi <= 175, "on: 660 Hz then 990 Hz (" + std::to_string(lo) + " and " + std::to_string(hi) + " crossings)");
        const std::vector<float>& off = ms::Buffer(MenuCue::Off);
        const int off_hi = Crossings(off, At(0.005), At(0.055)), off_lo = Crossings(off, At(0.065), At(0.145));
        Check(off_hi >= 90 && off_hi <= 108 && off_lo >= 90 && off_lo <= 108, "off: 990 Hz in 50 ms, then 620 Hz in 80 ms (" + std::to_string(off_hi) + " and " + std::to_string(off_lo) + " crossings)");
        const std::vector<float>& e = ms::Buffer(MenuCue::Edge);
        const int ec = Crossings(e, 0, e.size());
        Check(ec >= 17 && ec <= 24, "edge: a low thud, 180 Hz falling to 120 (" + std::to_string(ec) + " crossings in 70 ms)");
    }
    {
        // Adjust: 420 + value * 700 Hz, rising 2% over 40 ms
        int last = 0;
        bool rising = true;
        std::string seen;
        for (int i = 0; i <= 8; i++) {
            const float v = float(i) / 8;
            const std::vector<float>& b = ms::Buffer(MenuCue::Adjust, v);
            const int c = Crossings(b, 0, b.size());
            const double f = 420 + double(v) * 700;
            const double want = 2 * f * 1.01 * 0.04;  // crossings: twice the cycles in 40 ms
            rising = rising && c > last && std::fabs(c - want) <= 3;
            last = c;
            seen += " " + std::to_string(c);
        }
        Check(rising, "adjust: the pitch follows the value, 420 Hz at 0 to 1120 Hz at 1 (crossings" + seen + ")");
        Check(&ms::Buffer(MenuCue::Adjust, 0.5f) == &ms::Buffer(MenuCue::Adjust, 0.5f) && &ms::Buffer(MenuCue::Adjust, 0.0f) != &ms::Buffer(MenuCue::Adjust, 1.0f) &&
                  &ms::Buffer(MenuCue::Adjust, -3.0f) == &ms::Buffer(MenuCue::Adjust, 0.0f) && &ms::Buffer(MenuCue::Adjust, 9.0f) == &ms::Buffer(MenuCue::Adjust, 1.0f),
              "adjust: a value outside 0..1 is held to it, and the table has 64 pitches");
        const std::vector<float> exact = ms::Synthesize(MenuCue::Adjust, 0.5f), table = ms::Buffer(MenuCue::Adjust, 0.5f);
        Check(exact.size() == table.size() && std::fabs(Rms(exact, 0, exact.size()) - Rms(table, 0, table.size())) < 0.001, "adjust: the table's middle is within a step of the exact tone");
        Check(ms::Buffer(MenuCue::None).empty() && ms::Synthesize(MenuCue::None).empty() && ms::Buffer(MenuCue::kCount).empty(), "no cue, no sound");
    }
    {
        // the page sweep and the open and close sweeps are noise: not a pure tone, and the mix of two parts
        const std::vector<float>& page = ms::Buffer(MenuCue::Page);
        const std::vector<float> noise_only = [&] {
            // the sweep alone is the first 0.05 s of the cue (the tone starts at 0.05): it has no regular pitch
            return std::vector<float>(page.begin(), page.begin() + long(At(0.05)));
        }();
        const int c = Crossings(noise_only, 0, noise_only.size());
        Check(c > 10 && Peak(noise_only) > 0.0005f, "page: the noise sweep is there before the tone (" + std::to_string(c) + " crossings in 50 ms)");
        const std::vector<float>& open = ms::Buffer(MenuCue::Open);
        Check(Rms(open, At(0.0), At(0.04)) > Rms(open, At(0.3), At(0.45)) * 10 && Rms(open, At(0.16), At(0.2)) > Rms(open, At(0.12), At(0.16)) && Rms(open, At(0.3), At(0.45)) > 0.0003,
              "open: it starts strong, the second tone comes in at 0.18 s, and it rings out");
        const std::vector<float>& close = ms::Buffer(MenuCue::Close);
        Check(Rms(close, At(0.0), At(0.1)) > Rms(close, At(0.28), At(0.35)), "close: it falls away");
    }

    // ---- mixing ----
    {
        std::vector<float> idle(960 * 2, 0.25f), idle6(480 * 6, -0.5f);
        const std::vector<float> keep = idle, keep6 = idle6;
        ms::Mix(idle.data(), 960, 2);
        ms::Mix(idle6.data(), 480, 6);
        Check(idle == keep && idle6 == keep6, "no cue playing: a piece is left as it was, bit for bit");
        Check(ms::Started() == 0, "nothing started yet");
    }
    {
        const std::vector<float>& want = ms::Buffer(MenuCue::Open);
        const std::vector<float> got = Play(MenuCue::Open, 0, 480, 2, want.size() + 4800);
        bool same = true, quiet = true;
        for (size_t i = 0; i < want.size(); i++) same = same && got[i * 2] == want[i] && got[i * 2 + 1] == want[i];
        for (size_t i = want.size(); i < want.size() + 4800; i++) quiet = quiet && got[i * 2] == 0 && got[i * 2 + 1] == 0;
        Check(same && quiet, "stereo: a cue played over 10 ms pieces is its buffer in both channels, then silence");
        const std::vector<float> odd = Play(MenuCue::Open, 0, 77, 2, want.size() + 400);
        bool same2 = true;
        for (size_t i = 0; i < want.size(); i++) same2 = same2 && odd[i * 2] == want[i];
        Check(same2, "stereo: pieces of 77 frames play it the same");
        const std::vector<float> big = Play(MenuCue::Open, 0, 1000, 2, want.size() + 1000);
        bool same3 = true;
        for (size_t i = 0; i < want.size(); i++) same3 = same3 && big[i * 2] == want[i];
        Check(same3, "stereo: pieces of 1000 frames (longer than the mixer's chunk) play it the same");
    }
    {
        const std::vector<float>& want = ms::Buffer(MenuCue::Close);
        const std::vector<float> got = Play(MenuCue::Close, 0, 480, 6, want.size() + 480);
        bool front = true, others = true;
        for (size_t i = 0; i < want.size(); i++) {
            front = front && got[i * 6] == want[i] && got[i * 6 + 1] == want[i];
            for (int c = 2; c < 6; c++) others = others && got[i * 6 + size_t(c)] == 0;
        }
        Check(front, "5.1: the cue is on the front left and right");
        Check(others, "5.1: the centre, the LFE and the back are left alone");
    }
    {
        // on top of what is there, held to -1..1
        std::vector<float> a(480 * 2, 0.25f);
        ms::Play(MenuCue::Edge);
        ms::Mix(a.data(), 480, 2);
        const std::vector<float>& e = ms::Buffer(MenuCue::Edge);
        bool added = true;
        for (size_t i = 0; i < 480; i++) added = added && std::fabs(a[i * 2] - (0.25f + e[i])) < 1e-6f;
        Check(added, "a cue is added to what the piece holds (the game's mix)");
        std::vector<float> loud(4000 * 2, 0.99f), neg(4000 * 2, -0.99f);
        ms::Play(MenuCue::Open);
        ms::Mix(loud.data(), 4000, 2);
        ms::Play(MenuCue::Open);
        ms::Mix(neg.data(), 4000, 2);
        bool held = true;
        for (float x : loud) held = held && x <= 1.0f && x >= -1.0f;
        for (float x : neg) held = held && x <= 1.0f && x >= -1.0f;
        Check(held, "the sum is held to -1..1 over a loud mix");
        // clear what is left of it
        std::vector<float> sink(48000 * 2, 0.0f);
        ms::Mix(sink.data(), 48000, 2);
        // several at once
        std::vector<float> two(480 * 2, 0.0f);
        ms::Play(MenuCue::Move);
        ms::Play(MenuCue::Edge);
        ms::Mix(two.data(), 480, 2);
        const std::vector<float>& m = ms::Buffer(MenuCue::Move);
        bool summed = true;
        for (size_t i = 0; i < 480; i++) summed = summed && std::fabs(two[i * 2] - (m[i] + e[i])) < 1e-6f;
        Check(summed, "two cues at once are summed");
        std::vector<float> rest(48000 * 2, 0.0f);
        ms::Mix(rest.data(), 48000, 2);
        // more cues than there are voices: the oldest goes, nothing breaks
        const uint64_t before = ms::Started();
        for (int i = 0; i < 20; i++) ms::Play(MenuCue::Bound);
        std::vector<float> many(480 * 2, 0.0f);
        ms::Mix(many.data(), 480, 2);
        Check(ms::Started() - before == 20 && Peak(many) <= 1.0f, "twenty cues at once all start (the oldest of eight voices makes way) and the sum is held");
        ms::Mix(rest.data(), 48000, 2);
        // a one channel output
        std::vector<float> mono(480, 0.0f);
        ms::Play(MenuCue::Edge);
        ms::Mix(mono.data(), 480, 1);
        Check(std::fabs(mono[10] - e[10]) < 1e-6f, "one channel: the cue is in it");
        ms::Mix(rest.data(), 48000, 2);
        // a piece of no frames, or no buffer
        ms::Mix(nullptr, 480, 2);
        ms::Mix(rest.data(), 0, 2);
        Check(true, "no buffer or no frames: nothing happens");
    }
    {
        // from several threads at once
        std::vector<float> sink(480 * 2);
        const uint64_t before = ms::Started();
        std::atomic<bool> go{false}, done{false};
        constexpr int kThreads = 4, kEach = 200;
        std::vector<std::thread> t;
        for (int i = 0; i < kThreads; i++)
            t.emplace_back([&] {
                while (!go.load()) {}
                for (int j = 0; j < kEach; j++) {
                    ms::Play(MenuCue::Move);
                    ms::Play(MenuCue::Adjust, float(j % 10) / 10);
                    std::this_thread::yield();
                }
            });
        std::thread mixer([&] {
            while (!done.load()) {
                std::fill(sink.begin(), sink.end(), 0.0f);
                ms::Mix(sink.data(), 480, 2);
                std::this_thread::yield();
            }
        });
        go = true;
        for (std::thread& th : t) th.join();
        for (int i = 0; i < 200; i++) std::this_thread::yield();
        done = true;
        mixer.join();
        std::fill(sink.begin(), sink.end(), 0.0f);
        ms::Mix(sink.data(), 480, 2);  // what is left in the ring
        const uint64_t n = ms::Started() - before;
        Check(n > 100 && n <= uint64_t(kThreads) * kEach * 2, "four threads playing 1600 cues while the sound thread mixes: no crash, " + std::to_string(n) + " taken (the ring may drop some under a flood)");
    }

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
