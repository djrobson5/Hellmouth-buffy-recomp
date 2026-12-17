// The frame logging both renderers share: the fps and hitch lines a player's log carries, and with XBE_PERF the per second
// perf lines, so a Direct3D 12 log and a Vulkan log of the same spot read line by line. Each renderer keeps its own Perf
// (g_perf in its file), fills it, and calls FrameHitch or FramePerf once a frame; what only one of them has goes in the hooks.
#pragma once
#include <algorithm>
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <mutex>
#include <string>

#include "core/diag.h"
#include "core/log.h"
#include "gpu/backend.h"
#include "kernel/kernel.h"

namespace gpu {

// perf diagnostic: where a frame's time goes, logged once a second with diag::Perf
using PerfClock = std::chrono::steady_clock;
inline double PerfMs(PerfClock::time_point t) {
    if (t == PerfClock::time_point{}) return 0.0;  // a DrawClock time with XBE_PERF off
    return std::chrono::duration<double, std::milli>(PerfClock::now() - t).count();
}
// the per-draw timers: read only with XBE_PERF set. Each read is a QueryPerformanceCounter call, about 15 a draw;
// at The Third Age's 12,000 to 20,000 draws a frame that was several ms a frame on its own (job 106).
inline const bool g_draw_timing = std::getenv("XBE_PERF") != nullptr;
struct DrawClock {
    static PerfClock::time_point now() { return g_draw_timing ? PerfClock::now() : PerfClock::time_point{}; }
};
struct Perf {
    // milliseconds
    double draw = 0;
    double assemble = 0;
    double bind = 0;
    double sig = 0;
    double texup = 0;
    double compile = 0;
    double clear = 0;
    double copy = 0;
    double present = 0;
    double wait = 0;
    double swap = 0;
    double sync = 0;
    double pso = 0;     // pipeline creation
    double create = 0;  // texture and target resources made
    double flush = 0;   // the upload ring filled mid-frame: submitted and waited for
    // a draw's parts (XBE_PERF's "draw parts" line): targets bound, shaders and pipeline chosen, constants, texture
    // views and the rest of the state, the geometry and the draw call
    double d_targets = 0, d_shaders = 0, d_consts = 0, d_views = 0, d_geo = 0;
    double d_obs = 0, d_early = 0, d_ortho = 0;  // inside d_pre: the observer, capture/depth copy, 2D placement
    double d_pre = 0, d_vs = 0, d_tex = 0, d_ps = 0, d_pipe = 0;  // before the targets; the shaders' parts
    uint64_t repeats = 0;  // draws that went the repeat path
    // and why the others didn't
    uint64_t rep_state = 0, rep_first = 0, rep_recorded = 0, rep_layout = 0, rep_feedback = 0, rep_settings = 0;
    uint64_t same_pso = 0, same_views = 0, same_vsc = 0, same_dc = 0, pretransformed = 0, programs = 0;
    uint64_t flushes = 0;
    // counts and bytes
    uint64_t draws = 0;
    uint64_t verts = 0;
    uint64_t upload = 0;
    uint64_t overflow = 0;
    uint64_t sigs = 0;
    uint64_t sig_bytes = 0;
    uint64_t texups = 0;
    uint64_t texup_bytes = 0;
    uint64_t newtex = 0;
    uint64_t targets = 0;
    uint64_t rtups = 0;
    uint64_t shrinks = 0;
    uint64_t syncs = 0;
    uint64_t psos = 0;
    uint64_t shaders = 0;
    uint64_t raw = 0;
    uint64_t lates = 0;
};
struct PerfScope {
    double& acc;
    PerfClock::time_point t = PerfClock::now();
    ~PerfScope() { acc += PerfMs(t); }
};

// the per second line of counts and bytes (XBE_PERF), the same fields in both renderers
inline void LogPerfCounts(const Perf& p, double n) {
        LOGR("perf: per frame %.0f draws (%.0f raw) %.0fk verts %.1f MB upload %.1f overflow | %.0f checks %.2f MB "
             "hashed | %.1f tex uploads %.2f MB, %.1f new tex, %.1f new targets, %.1f target uploads, %.1f shrinks, "
             "%.1f read-backs %.1f late | %llu shaders %llu psos this second",
             p.draws / n, p.raw / n, p.verts / n / 1000.0, p.upload / n / 1048576.0, p.overflow / n, p.sigs / n,
             p.sig_bytes / n / 1048576.0, p.texups / n, p.texup_bytes / n / 1048576.0, p.newtex / n,
             p.targets / n, p.rtups / n, p.shrinks / n, p.syncs / n, p.lates / n,
             (unsigned long long)p.shaders, (unsigned long long)p.psos);
}

// without XBE_PERF: a frame that took 50 ms or more is logged briefly with what it waited on (shaders compiled,
// pipelines made, textures uploaded), at most one line a second and 300 a run, so a player's log shows hitches
template <class T, class Extra>
inline void FrameHitch(const T& p, Extra extra) {
    static PerfClock::time_point last_frame = PerfClock::now(), last_line{};
    static T before;
    static uint64_t frames = 0, lines = 0, skipped = 0;
    double frame_ms = PerfMs(last_frame);
    last_frame = PerfClock::now();
    // without XBE_PERF (which slows every draw a little to time it): the frame rate every 5 seconds, as played
    // with each second's slowest and fastest second, so swings inside the 5 s (a cutscene's camera cuts) show
    static PerfClock::time_point fps_t = last_frame, sec_t = last_frame;
    static uint64_t fps_n = 0, sec_n = 0;
    static double sec_lo = 1e9, sec_hi = 0;
    fps_n++;
    sec_n++;
    if (PerfMs(sec_t) >= 1000.0) {
        double f = sec_n * 1000.0 / PerfMs(sec_t);
        sec_lo = std::min(sec_lo, f);
        sec_hi = std::max(sec_hi, f);
        sec_t = last_frame;
        sec_n = 0;
    }
    if (!diag::Perf() && PerfMs(fps_t) >= 5000.0) {
        double el = PerfMs(fps_t);
        LOGR("fps: %.1f (%.2f ms a frame, the last 5 s; its seconds %.0f to %.0f)", fps_n * 1000.0 / el,
             el / double(fps_n), sec_lo, sec_hi);
        fps_t = last_frame;
        fps_n = 0;
        sec_lo = 1e9;
        sec_hi = 0;
    }
    // the game's own side of the frame: reads, waits and sleeps on this thread and on the others (frame_work.cpp)
    kernel::FrameWork mine, others;
    std::string slow_file;
    double slow_ms = 0;
    kernel::TakeFrameWork(mine, others, slow_file, slow_ms);
    if (frame_ms >= 50.0 && frames > 60 && lines < 300) {
        if (lines && PerfMs(last_line) < 1000.0) {
            skipped++;
        } else {
            // what the renderer did on this thread; the rest is the game's own work or waiting on it
            double host = (p.draw + p.clear + p.copy + p.present + p.sync) -
                          (before.draw + before.clear + before.copy + before.present + before.sync);
            LOGR("hitch: frame %.0f ms | shaders %llu (%.0f ms), pipelines %llu (%.0f ms), textures %llu new (%.0f ms), "
                 "resources %.0f ms, swap %.0f ms, game and other %.0f ms%s",
                 frame_ms, (unsigned long long)(p.shaders - before.shaders), p.compile - before.compile,
                 (unsigned long long)(p.psos - before.psos), p.pso - before.pso,
                 (unsigned long long)(p.newtex - before.newtex), p.texup - before.texup, p.create - before.create,
                 p.swap - before.swap, std::max(frame_ms - host, 0.0), skipped ? " (and earlier ones not listed)" : "");
            // what the game did meanwhile: this thread reading files, waiting on its other threads, sleeping, and
            // the other threads' reads (a level streaming in)
            auto ms = [](int64_t ns) { return double(ns) / 1e6; };
            std::string slow = slow_ms >= 5 && !slow_file.empty()
                                   ? ", slowest " + slow_file + " " + std::to_string(int(slow_ms + 0.5)) + " ms"
                                   : std::string();
            LOGR("hitch:   game thread: reading %.0f ms (%llu reads, %llu KB), waiting %.0f ms, sleeping %.0f ms | other "
                 "threads: reading %.0f ms (%llu reads, %llu KB)%s",
                 ms(mine.read_ns), (unsigned long long)mine.reads, (unsigned long long)(mine.read_bytes / 1024),
                 ms(mine.wait_ns), ms(mine.sleep_ns), ms(others.read_ns), (unsigned long long)others.reads,
                 (unsigned long long)(others.read_bytes / 1024), slow.c_str());
            extra(p, before);
            last_line = PerfClock::now();
            skipped = 0;
            if (++lines == 300) LOGR("hitch: 300 listed, no more this run");
        }
    }
    before = p;
    frames++;
}

// Frame pacing (XBE_PERF's "pacing" line): the times from one frame to the next over a second, at two places. "shown" is
// from one present's return to the next, on the thread that presents. "game" is from one return of the title's swap
// call to the next (PaceGameFrame, after the pacer and any hold), which is the step the title's own clock sees. The fps
// line gives only their mean, and the slow frame line only a frame of two 60 Hz frames or more: frames that come 14 and
// 19 ms apart are in neither. Not here: when a frame reached the screen, which the display decides after the present.
struct PaceStat {
    void Add(double ms) {
        std::lock_guard lock(m_);
        if (n_ < kMax) v_[n_++] = ms;
    }
    // the second's figures, and a new second
    std::string Take() {
        double v[kMax];
        int n;
        {
            std::lock_guard lock(m_);
            n = n_;
            std::copy(v_, v_ + n, v);
            n_ = 0;
        }
        if (!n) return "no frames";
        std::sort(v, v + n);
        double median = v[n / 2];
        int off1 = 0, off2 = 0, off4 = 0;
        for (int i = 0; i < n; i++) {
            double d = v[i] > median ? v[i] - median : median - v[i];
            off1 += d >= 1.0;
            off2 += d >= 2.0;
            off4 += d >= 4.0;
        }
        char line[200];
        std::snprintf(line, sizeof line, "%d frames, shortest %.2f median %.2f longest %.2f ms, off the median by 1 ms %d, "
                      "2 ms %d, 4 ms %d", n, v[0], median, v[n - 1], off1, off2, off4);
        return line;
    }

private:
    static constexpr int kMax = 512;
    std::mutex m_;
    double v_[kMax];
    int n_ = 0;
};
inline PaceStat g_pace_shown, g_pace_game;
// the title's swap call is about to return (xdk/d3d8.cpp)
inline void PaceGameFrame() {
    if (!diag::Perf()) return;
    static PerfClock::time_point last{};
    PerfClock::time_point now = PerfClock::now();
    if (last != PerfClock::time_point{}) g_pace_game.Add(std::chrono::duration<double, std::milli>(now - last).count());
    last = now;
}

template <class T, class Mid, class Tail>
inline void FramePerf(T& p, Mid mid, Tail tail) {
    static PerfClock::time_point perf_start = PerfClock::now();
    static uint64_t perf_frames = 0;
    // a frame that took twice a 60 Hz frame or more: what it spent its time on, against the frame before
    static PerfClock::time_point last_frame = PerfClock::now();
    static T before;
    double frame_ms = PerfMs(last_frame);
    last_frame = PerfClock::now();
    static bool paced = false;  // not perf_frames: it starts over each second
    if (paced) g_pace_shown.Add(frame_ms);
    paced = true;
    if (frame_ms > 33.0 && perf_frames) {
        double host = (p.draw + p.clear + p.copy + p.present + p.sync) - (before.draw + before.clear + before.copy +
                                                                          before.present + before.sync);
        LOGR("perf: slow frame %.1f ms | compile %.1f ms (%llu shaders), pipelines %.1f ms (%llu), texture upload "
             "%.1f ms (%llu, %.2f MB, %llu new), resources made %.1f ms (%llu targets), ring full %.1f ms (%llu), "
             "assemble %.1f, bind %.1f, draw %.1f ms (%llu draws), sync %.1f, swap %.1f | title and other %.1f ms",
             frame_ms, p.compile - before.compile, (unsigned long long)(p.shaders - before.shaders), p.pso - before.pso,
             (unsigned long long)(p.psos - before.psos), p.texup - before.texup,
             (unsigned long long)(p.texups - before.texups), (p.texup_bytes - before.texup_bytes) / 1048576.0,
             (unsigned long long)(p.newtex - before.newtex), p.create - before.create,
             (unsigned long long)(p.targets - before.targets), p.flush - before.flush,
             (unsigned long long)(p.flushes - before.flushes), p.assemble - before.assemble, p.bind - before.bind,
             p.draw - before.draw, (unsigned long long)(p.draws - before.draws), p.sync - before.sync,
             p.swap - before.swap, frame_ms - host);
    }
    before = p;
    perf_frames++;
    double el = PerfMs(perf_start);
    if (el >= 1000.0) {
        double n = double(perf_frames);
        double host = p.draw + p.clear + p.copy + p.present + p.sync;
        LOGR("perf: %.1f fps %.2f ms/frame | host %.2f (draw %.2f: assemble %.2f bind %.2f [check %.2f, upload %.2f] "
             "compile %.2f; clear %.2f copy %.2f sync %.2f present %.2f [swap %.2f wait %.2f]) other %.2f",
             n * 1000.0 / el, el / n, host / n, p.draw / n, p.assemble / n, p.bind / n, p.sig / n, p.texup / n,
             p.compile / n, p.clear / n, p.copy / n, p.sync / n, p.present / n, p.swap / n, p.wait / n,
             (el - host) / n);
        LOGR("perf: pacing: shown %s | game %s", g_pace_shown.Take().c_str(), g_pace_game.Take().c_str());
        LOGR("perf: draw parts per frame: before (observer, assemble, 2D placement) %.2f, targets %.2f, shaders and "
             "pipeline %.2f [vertex %.2f, textures %.2f, pixel %.2f, pipeline %.2f], constants %.2f, views and state "
             "%.2f, geometry and draw call %.2f ms",
             p.d_pre / n, p.d_targets / n, p.d_shaders / n, p.d_vs / n, p.d_tex / n, p.d_ps / n, p.d_pipe / n,
             p.d_consts / n, p.d_views / n, p.d_geo / n);
        mid(p, n);
        double dn = std::max(double(p.draws), 1.0);
        LOGR("perf: draws like the one before: pipeline %.0f%%, texture views %.0f%%, vertex constants %.0f%%, draw "
             "constants %.0f%% | screen-space %.0f%%, vertex programs %.0f%%",
             100.0 * p.same_pso / dn, 100.0 * p.same_views / dn, 100.0 * p.same_vsc / dn, 100.0 * p.same_dc / dn,
             100.0 * p.pretransformed / dn, 100.0 * p.programs / dn);
        LOGR("perf: title thread per frame: recording %.2f ms, waiting %.2f ms (%.1f waits: read-back %.2f "
             "resource %.2f fence %.2f flush %.2f copy %.2f, next frame %.2f) | read-backs waited for: %.1f lock, "
             "%.1f NOOVERWRITE",
             g_perf_capture_ns.exchange(0) / n / 1e6, g_perf_wait_ns.exchange(0) / n / 1e6,
             g_perf_waits.exchange(0) / n, g_perf_wait_kind_ns[0].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[1].exchange(0) / n / 1e6, g_perf_wait_kind_ns[2].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[3].exchange(0) / n / 1e6, g_perf_wait_kind_ns[4].exchange(0) / n / 1e6,
             g_perf_wait_kind_ns[5].exchange(0) / n / 1e6, g_perf_sync_block.exchange(0) / n,
             g_perf_sync_late.exchange(0) / n);
        tail(p, n);
        p = T{};
        before = T{};
        perf_start = PerfClock::now();
        perf_frames = 0;
    }
}

}  // namespace gpu
