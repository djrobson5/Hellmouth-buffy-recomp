// The Vulkan renderer's reuse (runtime/gpu/vk_reuse.h): the repeat path, the descriptor set cache, the constants already in the ring and the bound
// state, run on this machine with no Vulkan, window or game. The decisions are driven with made up draws and events: each rule alone (every
// reason a draw does not repeat the one before, each thing that forgets what is bound), and then a model of vk.cpp's Draw built on the same
// classes runs long random sequences of draws and of everything that can be recorded between them (a new command buffer, a barrier, a rendering
// begun, a clear, a draw that reads its own target, a setting changed behind the game's back), twice: with the reuse and without. What the
// model's GPU sees at each draw (pipeline, the textures of the bound set, the vertex and draw constants at the bound offsets, a fresh copy of
// the target for a draw that reads it) must be what the draw asked for, whichever way it got there. Prints PASS or FAIL for each check.
// tools/checks/check_vk_reuse.sh builds and runs it, and checks that every function of vk.cpp that records a command says so (Recorded).
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <chrono>
#include <map>
#include <random>
#include <vector>

#include "gpu/vk_reuse.h"

using namespace gpu;
using namespace gpu::vkreuse;

namespace {

int g_fail = 0;
void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) g_fail = 1;
}

// ---- the repeat decision, one rule at a time

vkreuse::Draw Base() {
    vkreuse::Draw d;
    d.rec = 5;
    d.gen = 100;
    d.rt = reinterpret_cast<const void*>(0x1000);
    d.ds = reinterpret_cast<const void*>(0x2000);
    d.rendering = true;
    d.shape.regs = 0x7;
    d.shape.buffer_count = 1;
    d.shape.strides[0] = 32;
    d.shape.elements[0] = {6, 0, 0};
    d.shape.elements[1] = {28, 0, 12};
    d.fixed_transform = true;
    return d;
}

void CheckRepeatRules() {
    Repeat r;
    vkreuse::Draw d = Base();
    Check(r.Check(true, true, d) == Why::First, "nothing remembered: no draw before it this frame");
    r.Remember(d);
    Check(r.Check(true, true, d) == Why::Taken, "the same draw again repeats");
    Check(r.Check(false, true, d) == Why::Off, "switched off: never");
    Check(r.Check(true, false, d) == Why::State, "the game's state changed: not");
    {
        vkreuse::Draw x = d;
        x.rec++;
        Check(r.Check(true, true, x) == Why::First, "another command buffer (frame, ring flush): the first draw in it");
    }
    {
        vkreuse::Draw x = d;
        x.gen++;
        Check(r.Check(true, true, x) == Why::Recorded, "something recorded between: not");
    }
    {
        vkreuse::Draw x = d;
        x.rt = reinterpret_cast<const void*>(0x1008);
        Check(r.Check(true, true, x) == Why::Targets, "another colour target: not");
        x = d;
        x.ds = nullptr;
        Check(r.Check(true, true, x) == Why::Targets, "no depth target now: not");
        x = d;
        x.rendering = false;
        Check(r.Check(true, true, x) == Why::Targets, "the rendering was closed: not");
    }
    {
        vkreuse::Draw x = d;
        x.shape.points = true;
        Check(r.Check(true, true, x) == Why::Layout, "a point draw after a triangle one: not");
        x = d;
        x.shape.place_a = 0.75f;
        Check(r.Check(true, true, x) == Why::Layout, "another 2D placement (a): not");
        x = d;
        x.shape.place_b = 40.0f;
        Check(r.Check(true, true, x) == Why::Layout, "another 2D placement (b): not");
        x = d;
        x.shape.elements[1].offset = 16;
        Check(r.Check(true, true, x) == Why::Layout, "an element at another offset: not");
        x = d;
        x.shape.strides[0] = 36;
        Check(r.Check(true, true, x) == Why::Layout, "another stride: not");
        x = d;
        x.shape.decode = 3;
        Check(r.Check(true, true, x) == Why::Layout, "another vertex decode: not");
        x = d;
        x.shape.quad = true;
        Check(r.Check(true, true, x) == Why::Layout, "a screen quad where there was none: not");
        x = d;
        x.shape.topology = Topology::Lines;
        Check(r.Check(true, true, x) == Why::Layout, "another topology: not");
        x = d;
        x.shape.strip = true;
        Check(r.Check(true, true, x) == Why::Layout, "a strip where there was a list: not");
        x = d;
        x.shape.line_quads = true;
        Check(r.Check(true, true, x) == Why::Layout, "line quads: not");
        x = d;
        x.shape.pretransformed = true;
        Check(r.Check(true, true, x) == Why::Layout, "pretransformed vertices: not");
        x = d;
        x.shape.buffer_count = 2;
        Check(r.Check(true, true, x) == Why::Layout, "another buffer count: not");
    }
    {
        vkreuse::Draw x = d;
        x.settings.scale = 2.0f;
        Check(r.Check(true, true, x) == Why::Settings, "render scale changed behind the game's back: not");
        x = d;
        x.settings.samples = 4;
        Check(r.Check(true, true, x) == Why::Settings, "anti-aliasing changed (the pipelines are for another sample count): not");
        x = d;
        x.settings.flags |= 8;
        Check(r.Check(true, true, x) == Why::Settings, "a movie started: not");
        x = d;
        x.settings.lod_bias = -1;
        Check(r.Check(true, true, x) == Why::Settings, "the menu's texture setting changed: not");
        x = d;
        x.settings.palettes = 1;
        Check(r.Check(true, true, x) == Why::Settings, "a palette written behind the game's back: not");
    }
    r.Forget();
    Check(r.Check(true, true, d) == Why::First, "forgotten (a draw that stopped half way): not");
    vkreuse::Draw own = d;
    own.feedback = true;
    r.Remember(own);
    Check(r.Check(true, true, d) == Why::Feedback, "the draw before read its own target (its copy is recorded per draw): not");
    Check(r.fixed_transform(), "2D placement worked out for the next when the draw before had one");
    vkreuse::Draw np = d;
    np.fixed_transform = false;
    r.Remember(np);
    Check(!r.fixed_transform(), "and not when it had none");
    Check(r.palette_stages() == 0, "no palette to read again for the next draw when the draw before had none");
    vkreuse::Draw pal = d;
    pal.settings.palette_stages = 5;
    r.Remember(pal);
    Check(r.palette_stages() == 5, "the draw before's stages with a palette are read again for the next draw");
    r.Forget();
    Check(r.palette_stages() == 0, "and none once it is forgotten");
}

// ---- the bound state

void CheckBound() {
    Bound b;
    Check(!b.Pipe(7) && !b.Set(9, 0, 0), "nothing bound at the start");
    b.BindPipe(7);
    b.BindSet(9, 256, 512);
    Check(b.Pipe(7) && !b.Pipe(8), "the pipeline bound is the one to skip");
    Check(b.Set(9, 256, 512), "the same set at the same offsets is already bound");
    Check(!b.Set(9, 256, 768) && !b.Set(9, 512, 512) && !b.Set(10, 256, 512), "another set or either offset: bind again");
    b.Forget();
    Check(!b.Pipe(7) && !b.Set(9, 256, 512), "forgotten (a clear, a pass, the menu, a new command buffer): bind again");
    Check(!b.Pipe(0), "no pipeline is never 'bound'");
}

// ---- constants in the ring

void CheckConstants() {
    Constants c;
    uint8_t a[64], b2[64];
    std::memset(a, 1, sizeof(a));
    std::memset(b2, 2, sizeof(b2));
    uint8_t ring[4096] = {};
    uint64_t next = 0;
    int uploads = 0;
    auto up = [&](size_t n) {
        return [&, n](uint64_t& off, uint8_t*& cpu) {
            off = next;
            cpu = ring + next;
            next += (n + 255) & ~255ull;
            uploads++;
            return true;
        };
    };
    uint64_t off = 0;
    bool same = true;
    Check(c.Resolve(a, 64, 1, true, true, up(64), off, same) && !same && off == 0 && uploads == 1, "the first block is uploaded");
    Check(c.Resolve(a, 64, 1, true, true, up(64), off, same) && same && off == 0 && uploads == 1, "the same bytes in the same ring: the same place, no upload");
    Check(c.Resolve(b2, 64, 1, true, true, up(64), off, same) && !same && off == 256 && uploads == 2, "other bytes: uploaded");
    Check(c.Resolve(b2, 64, 2, true, true, up(64), off, same) && !same && uploads == 3, "the same bytes in a new ring (the command buffer began again): uploaded");
    Check(std::memcmp(ring + off, b2, 64) == 0, "the bytes are where the offset says");
    c.Forget();
    Check(c.Resolve(b2, 64, 2, true, true, up(64), off, same) && !same && uploads == 4, "forgotten: uploaded");
    Check(c.Resolve(b2, 64, 2, false, true, up(64), off, same) && same && uploads == 5, "reuse off: uploaded again, but counted as the same (the perf line)");
    Constants d;
    int fails = 0;
    auto none = [&](uint64_t&, uint8_t*&) { fails++; return false; };
    Check(!d.Resolve(a, 64, 1, true, true, none, off, same) && fails == 1, "no room in the ring: failed, nothing remembered");
    Check(d.Resolve(a, 64, 1, true, true, up(64), off, same) && !same, "and the next draw uploads");
    Constants e;
    uploads = 0;
    Check(e.Resolve(a, 64, 1, false, false, up(64), off, same) && e.Resolve(a, 64, 1, false, false, up(64), off, same) && uploads == 2 && !same,
          "reuse and tracking off: every block uploaded and nothing kept");
    uint8_t big[3072];
    std::memset(big, 7, sizeof(big));
    Constants f;
    uint8_t ring2[8192];
    uint64_t at = 0;
    auto up2 = [&](uint64_t& o, uint8_t*& cpu) {
        o = at;
        cpu = ring2 + at;
        at += 3072;
        return true;
    };
    f.Resolve(big, sizeof(big), 1, true, true, up2, off, same);
    big[3071] = 9;  // a change in the last byte is a change
    f.Resolve(big, sizeof(big), 1, true, true, up2, off, same);
    Check(!same && off == 3072, "a change in the last byte of a 3 KB block is seen");
}

// ---- the descriptor set cache

void CheckSets() {
    SetCache<int> cache;
    int made = 0;
    auto make = [&](const SetKey&) { return ++made; };
    SetKey k1, k2, k3;
    k1.h[0] = 11;
    k2.h[0] = 12;
    k3.h[0] = 11;
    k3.h[9] = 4;  // the same view in another layout is another set
    SetHit hit;
    int s1 = cache.Resolve(k1, true, make, hit);
    Check(s1 == 1 && hit == SetHit::New, "a new set for the first views");
    Check(cache.Resolve(k1, true, make, hit) == s1 && hit == SetHit::Last, "the same views: the draw before's set");
    int s2 = cache.Resolve(k2, true, make, hit);
    Check(s2 == 2 && hit == SetHit::New, "other views: another set");
    Check(cache.Resolve(k1, true, make, hit) == s1 && hit == SetHit::Frame, "views of an earlier draw: the frame's set");
    int s3 = cache.Resolve(k3, true, make, hit);
    Check(s3 == 3 && hit == SetHit::New, "the same view in another layout: a set of its own");
    cache.Clear();
    int s4 = cache.Resolve(k1, true, make, hit);
    Check(s4 == 4 && hit == SetHit::New, "cleared (the pool was reset): made again");
    SetCache<int> off;
    int made2 = 0;
    auto make2 = [&](const SetKey&) { return ++made2; };
    off.Resolve(k1, false, make2, hit);
    off.Resolve(k1, false, make2, hit);
    Check(made2 == 2 && hit == SetHit::New, "reuse off: a set for every draw");
    SetCache<int> full;
    auto none = [](const SetKey&) { return 0; };
    Check(full.Resolve(k1, true, none, hit) == 0, "no set to be had: none (the draw stops)");
    int made3 = 0;
    Check(full.Resolve(k1, true, [&](const SetKey&) { return ++made3; }, hit) == 1, "and nothing was cached for it");
    // a different key with the same hash must not be taken for the first: the table keeps one per hash, and compares the whole key
    SetCache<int> collide;
    SetKey ka, kb;
    ka.h[0] = 1;
    kb.h[0] = 2;
    int m = 0;
    auto mk = [&](const SetKey&) { return ++m; };
    collide.Resolve(ka, true, mk, hit);
    collide.Resolve(kb, true, mk, hit);
    Check(collide.Resolve(kb, true, mk, hit) == 2 && hit == SetHit::Last, "two keys: each its own");
}

// ---- Settings and Shape

void CheckValues() {
    Settings a, b;
    Check(a == b, "equal settings are equal");
    b.fog_scale = 1.5f;
    Check(!(a == b), "a longer draw distance is another setting");
    Assembled x, y;
    x.regs = y.regs = 3;
    x.buffer_count = y.buffer_count = 1;
    x.buffers[0].stride = y.buffers[0].stride = 24;
    x.elements[0] = y.elements[0] = {6, 0, 0};
    Check(Shape::Of(x, false, false, false, 1, 0) == Shape::Of(y, false, false, false, 1, 0), "the same assembled layout is the same shape");
    y.buffers[0].stride = 28;
    Check(!(Shape::Of(x, false, false, false, 1, 0) == Shape::Of(y, false, false, false, 1, 0)), "another stride is another shape");
    y.buffers[0].stride = 24;
    y.base_vertex = 5;  // per draw data: not part of the shape
    y.index_count = 9;
    Check(Shape::Of(x, false, false, false, 1, 0) == Shape::Of(y, false, false, false, 1, 0), "indices and vertex counts are not part of the shape");
    // a stride past the buffers in use does not count, and a draw with fewer buffers leaves none behind
    y.buffers[3].stride = 99;
    Check(Shape::Of(x, false, false, false, 1, 0) == Shape::Of(y, false, false, false, 1, 0), "buffers the draw does not use are not part of the shape");
}

// ---- a model of vk.cpp's Draw, on the same classes, run against what each draw asked for

struct Spec {  // what the game asked for in a draw
    int rt, shape, vsc, dc, tex[4];
    int settings;
    bool own_target;
};

// what the GPU would see at a draw
struct Seen {
    int pipe = 0, tex[4] = {}, vsc = -1, dc = -1, fb_serial = 0;
    bool operator==(const Seen& o) const {
        return pipe == o.pipe && std::memcmp(tex, o.tex, sizeof(tex)) == 0 && vsc == o.vsc && dc == o.dc && fb_serial == o.fb_serial;
    }
};

// bug: a deliberately broken rule, to see that the run notices (0 none): 1 recording does not move gen on, 2 the feedback copy is not
// remembered, 3 constants are kept from a ring that has started over, 4 the settings are not compared, 5 a draw that stopped short does
// not make the next forget what it remembered, 6 a draw that flushed the ring does not begin the new command buffer before it looks at
// what was kept of the old
struct Model {
    bool reuse;
    int bug = 0;
    // the renderer
    Repeat rep;
    Bound bound;
    Constants vsc_cache, dc_cache;
    SetCache<int> cache;
    uint64_t rec = 0, gen = 0;
    bool recording = false, rendering = false;
    int render_rt = -1;
    bool read_own = false;
    bool draw_done = true;
    // the GPU: what the recorded commands have set
    std::map<uint64_t, int> ring_vsc, ring_dc;
    uint64_t ring_next = 0;
    std::vector<std::vector<int>> sets;
    int gpu_pipe = 0, gpu_set = -1, gpu_off0 = 0, gpu_off1 = 0, fb_serial = 0;
    // counts
    int repeats = 0, set_hits = 0, vsc_hits = 0, set_new = 0, pipe_skips = 0, set_skips = 0;
    int why[int(Why::kCount)] = {};
    std::vector<Seen> seen;

    Model(bool r, int b) : reuse(r), bug(b) {}

    void Recorded() {
        if (bug == 1) return;
        gen++;
        bound.Forget();
    }
    void Cmd() {
        if (recording) return;
        recording = true;
        rec++;
        ring_vsc.clear();
        ring_dc.clear();
        ring_next = 0;
        sets.clear();
        cache.Clear();
        if (bug != 3) {
            vsc_cache.Forget();
            dc_cache.Forget();
        }
        Recorded();
        gpu_pipe = 0;
        gpu_set = -1;  // a new command buffer begins with nothing bound
    }
    void Submit() {  // a ring flush, a read-back, the end of the frame
        if (!recording) return;
        if (rendering) {
            rendering = false;
            Recorded();
        }
        Recorded();
        recording = false;
        if (bug != 6 && bug != 3) {  // the buffer is over: what was kept of its ring and pool is not to be taken from
            cache.Clear();
            vsc_cache.Forget();
            dc_cache.Forget();
        }
    }
    // a draw that stops before the repeat check (nothing to assemble, no target): it still counts as the game's draw before the next
    void DrawStops() {
        if (!draw_done && bug != 5) rep.Forget();
        draw_done = false;
    }
    void BeginRendering(int rt) {
        Cmd();
        if (rendering && render_rt == rt) return;
        if (rendering) Recorded();  // ended
        Recorded();                  // begun (and its barriers)
        rendering = true;
        render_rt = rt;
        gpu_pipe = 0;  // the model's GPU keeps its bindings across a rendering; the renderer forgets them to be safe: either way is correct
    }
    // events that are not draws
    void Barrier() {
        Cmd();
        if (rendering) {
            rendering = false;
            Recorded();
        }
        Recorded();
    }
    void Clear() {
        Cmd();
        Recorded();
        gpu_pipe = 0;
        gpu_set = -1;  // a clear may bind its own pipeline and layout
    }
    static int Pipe(const Spec& s) { return 1 + s.shape * 16 + s.rt; }
    static int ConstantsOf(const Spec& s, int v) { return v * 64 + s.settings; }

    void Draw(const Spec& sp, bool same_state, bool flush = false) {
        if (!draw_done && bug != 5) rep.Forget();
        draw_done = false;
        Cmd();
        if (flush) {  // the ring was full: finished and started over (vk.cpp begins the new buffer at once)
            Submit();
            if (bug != 6) Cmd();
        }
        vkreuse::Draw now;
        now.rt = reinterpret_cast<const void*>(uintptr_t(0x100 + sp.rt));
        now.ds = reinterpret_cast<const void*>(uintptr_t(0x200));
        now.shape.regs = uint16_t(sp.shape);
        now.shape.place_a = 1;
        now.settings.aniso = bug == 4 ? 0 : uint32_t(sp.settings);
        now.rec = rec;
        now.gen = gen;
        now.rendering = rendering && render_rt == sp.rt;
        Why w = rep.Check(reuse, same_state, now);
        why[int(w)]++;
        if (w == Why::Taken) {
            repeats++;
            // only the vertices and the draw call are recorded: what is bound stays
            Seen s;
            s.pipe = gpu_pipe;
            if (gpu_set >= 0)
                for (int i = 0; i < 4; i++) s.tex[i] = sets[size_t(gpu_set)][size_t(i)];
            s.vsc = ring_vsc.count(uint64_t(gpu_off0)) ? ring_vsc[uint64_t(gpu_off0)] : -1;
            s.dc = ring_dc.count(uint64_t(gpu_off1)) ? ring_dc[uint64_t(gpu_off1)] : -1;
            s.fb_serial = fb_serial;
            seen.push_back(s);
            draw_done = true;
            return;
        }
        rep.Forget();
        read_own = false;
        // the textures: a draw that reads the target it draws into has a copy of it recorded first
        if (sp.own_target) {
            read_own = true;
            Recorded();
            fb_serial++;
        }
        // constants
        uint64_t vo = 0, dco = 0;
        bool vs = false, ds = false;
        int vsc_value = ConstantsOf(sp, sp.vsc), dc_value = ConstantsOf(sp, sp.dc) + 1000000;
        auto room = [&](std::map<uint64_t, int>& ring, int value) {
            return [&, value](uint64_t& off, uint8_t*& cpu) {
                off = ring_next;
                ring_next += 256;
                static uint8_t dummy[512];
                cpu = dummy;
                ring[off] = value;
                return true;
            };
        };
        // Resolve copies the bytes of its first argument into cpu; the model's ring holds a number, set by room()
        const uint64_t ring_id = bug == 3 ? 1 : rec;
        vsc_cache.Resolve(&vsc_value, sizeof(vsc_value), ring_id, reuse, true, room(ring_vsc, vsc_value), vo, vs);
        dc_cache.Resolve(&dc_value, sizeof(dc_value), ring_id, reuse, true, room(ring_dc, dc_value), dco, ds);
        vsc_hits += vs && reuse;
        // the set
        SetKey key;
        for (int i = 0; i < 4; i++) key.h[i] = uint64_t(sp.tex[i]);
        SetHit hit;
        int set = cache.Resolve(key, reuse, [&](const SetKey&) {
            sets.push_back({sp.tex[0], sp.tex[1], sp.tex[2], sp.tex[3]});
            set_new++;
            return int(sets.size());  // 1 based: 0 is none
        }, hit);
        set_hits += hit != SetHit::New;
        BeginRendering(sp.rt);
        // record
        int pipe = Pipe(sp);
        if (reuse && bound.Pipe(uint64_t(pipe))) {
            pipe_skips++;
        } else {
            gpu_pipe = pipe;
            bound.BindPipe(uint64_t(pipe));
        }
        if (reuse && bound.Set(uint64_t(set), uint32_t(vo), uint32_t(dco))) {
            set_skips++;
        } else {
            gpu_set = set - 1;
            gpu_off0 = int(vo);
            gpu_off1 = int(dco);
            bound.BindSet(uint64_t(set), uint32_t(vo), uint32_t(dco));
        }
        Seen s;
        s.pipe = gpu_pipe;
        // a set or a constant block the buffer no longer has is what the GPU would read as garbage: seen as -1
        for (int i = 0; i < 4; i++) s.tex[i] = gpu_set >= 0 && size_t(gpu_set) < sets.size() ? sets[size_t(gpu_set)][size_t(i)] : -1;
        s.vsc = ring_vsc.count(uint64_t(gpu_off0)) ? ring_vsc[uint64_t(gpu_off0)] : -1;
        s.dc = ring_dc.count(uint64_t(gpu_off1)) ? ring_dc[uint64_t(gpu_off1)] : -1;
        s.fb_serial = fb_serial;
        seen.push_back(s);
        // the draw went to its end
        now.rec = rec;
        now.gen = gen;
        now.rendering = rendering && render_rt == sp.rt;
        now.feedback = bug == 2 ? false : read_own;
        rep.Remember(now);
        draw_done = true;
    }
};

// what each draw asked for
Seen Expected(const Spec& sp, int own_serial) {
    Seen s;
    s.pipe = Model::Pipe(sp);
    for (int i = 0; i < 4; i++) s.tex[i] = sp.tex[i];
    s.vsc = Model::ConstantsOf(sp, sp.vsc);
    s.dc = Model::ConstantsOf(sp, sp.dc) + 1000000;
    s.fb_serial = own_serial;
    return s;
}

struct Run {
    int draws = 0, repeats = 0, set_hits = 0, vsc_hits = 0, pipe_skips = 0, set_skips = 0;
    int why[int(Why::kCount)] = {};
    bool ok = true;
};

Run Simulate(uint32_t seed, bool reuse, int events, int bug = 0) {
    std::mt19937 rng(seed);
    auto pick = [&](int n) { return int(rng() % uint32_t(n)); };
    Model m(reuse, bug);
    Run run;
    Spec cur{};
    bool have = false;
    bool same_possible = false;  // the guest's flag: no state call, clear, copy or Present since the draw before
    std::vector<Spec> drawn;
    int own_serial = 0;
    for (int e = 0; e < events && run.ok; e++) {
        int r = pick(100);
        if (r < 6) {  // the game's own non-draw calls: a clear, a copy, a read-back, a Present: the guest's flag is off
            m.Clear();
            same_possible = false;
        } else if (r < 9) {  // Present
            m.Submit();
            same_possible = false;
        } else if (r < 11) {  // a ring flush (Submit that waits): not a call of the game's
            m.Submit();
        } else if (r < 14) {  // a barrier recorded inside a draw's texture work, for a draw of another kind: not a call of the game's
            m.Barrier();
        } else if (r < 16) {  // a setting changed behind the game's back
            cur.settings = pick(3);
        } else {
            Spec next = cur;
            bool change_state = !have || !same_possible || pick(100) < 25;
            if (change_state) {
                // the game sets something: any of the things that make up a draw
                switch (pick(6)) {
                    case 0: next.rt = pick(3); break;
                    case 1: next.shape = pick(4); break;
                    case 2: next.vsc = pick(4); break;
                    case 3: next.dc = pick(4); break;
                    case 4: next.tex[pick(4)] = pick(6); break;
                    default: next.own_target = pick(4) == 0; break;
                }
                next.settings = cur.settings;
            }
            // 'same state' only when the game set nothing since the draw before (the layout may differ: it is vertex data)
            bool same_state = have && same_possible && !change_state;
            if (same_state && pick(100) < 20) next.shape = pick(4);  // another vertex layout with the same state
            if (have && pick(100) < 8) {
                // a draw that stops short (nothing to assemble, no target): nothing is drawn, but it is the game's draw before the next
                m.DrawStops();
                cur = next;
                same_possible = true;
                continue;
            }
            m.Draw(next, same_state, pick(100) < 5);
            if (next.own_target) own_serial++;
            // a draw that reads its own target had a copy recorded: the model checks every one
            drawn.push_back(next);
            Seen want = Expected(next, own_serial);
            if (!(m.seen.back() == want)) {
                std::printf("      draw %zu (reuse %d, seed %u): pipe %d/%d vsc %d/%d dc %d/%d tex %d%d%d%d/%d%d%d%d fb %d/%d\n", drawn.size(), reuse, seed,
                            m.seen.back().pipe, want.pipe, m.seen.back().vsc, want.vsc, m.seen.back().dc, want.dc, m.seen.back().tex[0],
                            m.seen.back().tex[1], m.seen.back().tex[2], m.seen.back().tex[3], want.tex[0], want.tex[1], want.tex[2], want.tex[3],
                            m.seen.back().fb_serial, want.fb_serial);
                run.ok = false;
            }
            cur = next;
            have = true;
            same_possible = true;
            run.draws++;
        }
    }
    run.repeats = m.repeats;
    run.set_hits = m.set_hits;
    run.vsc_hits = m.vsc_hits;
    run.pipe_skips = m.pipe_skips;
    run.set_skips = m.set_skips;
    for (int i = 0; i < int(Why::kCount); i++) run.why[i] = m.why[i];
    return run;
}

void CheckModel() {
    bool ok_on = true, ok_off = true;
    Run total_on, total_off;
    for (uint32_t seed = 1; seed <= 300; seed++) {
        Run a = Simulate(seed, true, 400), b = Simulate(seed, false, 400);
        ok_on = ok_on && a.ok;
        ok_off = ok_off && b.ok;
        total_on.draws += a.draws;
        total_on.repeats += a.repeats;
        total_on.set_hits += a.set_hits;
        total_on.vsc_hits += a.vsc_hits;
        total_on.pipe_skips += a.pipe_skips;
        total_on.set_skips += a.set_skips;
        total_off.repeats += b.repeats;
        total_off.set_hits += b.set_hits;
        total_off.vsc_hits += b.vsc_hits;
        total_off.pipe_skips += b.pipe_skips;
        total_off.set_skips += b.set_skips;
        for (int i = 0; i < int(Why::kCount); i++) total_on.why[i] += a.why[i];
    }
    std::printf("      %d draws with reuse: %d repeated, %d sets reused, %d vertex constants reused, %d pipeline and %d set binds left out\n",
                total_on.draws, total_on.repeats, total_on.set_hits, total_on.vsc_hits, total_on.pipe_skips, total_on.set_skips);
    for (int i = 0; i < int(Why::kCount); i++) std::printf("      %-38s %d\n", WhyName(Why(i)), total_on.why[i]);
    Check(ok_on, "300 random sequences of draws and events, reuse on: every draw sees what it asked for");
    Check(ok_off, "the same 300 with reuse off: the same");
    Check(total_off.repeats == 0 && total_off.set_hits == 0 && total_off.vsc_hits == 0 && total_off.pipe_skips == 0 && total_off.set_skips == 0,
          "with reuse off nothing is repeated, shared or left out");
    Check(total_on.repeats > 1000 && total_on.set_hits > 1000 && total_on.vsc_hits > 500 && total_on.pipe_skips > 500 && total_on.set_skips > 500,
          "with reuse on every kind of reuse happens (the run is not vacuous)");
    bool all_reasons = true;
    // (other targets needs a different target with the same game state, which the game's state calls always come with)
    for (int i = 1; i < int(Why::kCount); i++)
        if (i != int(Why::Off) && i != int(Why::Targets) && total_on.why[i] == 0) all_reasons = false;
    Check(all_reasons, "every reason for not repeating that can come up did");
    Check(total_on.why[int(Why::Off)] == 0, "and 'switched off' only with the switch");
}

// a model with a deliberately wrong rule must fail: the run is able to see a stale draw
void CheckModelSeesBugs() {
    static const char* names[] = {"", "recording does not move gen on", "a draw that read its own target is repeated",
                                  "constants kept from a ring that started over", "settings not compared",
                                  "a draw that stopped short is not told to the next", "a ring flush inside a draw leaves the old buffer's sets and constants to be taken"};
    for (int bug = 1; bug <= 6; bug++) {
        bool caught = false;
        for (uint32_t seed = 1; seed <= 300 && !caught; seed++) caught = !Simulate(seed, true, 400, bug).ok;
        char what[160];
        std::snprintf(what, sizeof(what), "the run catches a broken rule: %s", names[bug]);
        Check(caught, what);
    }
}

// the compare against the upload it saves, for a draw's blocks: informational. Slices of a bigger buffer, so none of it can be hoisted.
__attribute__((noinline)) int Compare(const uint8_t* x, const uint8_t* y, size_t n) { return std::memcmp(x, y, n); }
__attribute__((noinline)) void Copy(uint8_t* to, const uint8_t* from, size_t n) { std::memcpy(to, from, n); }
void Bench() {
    using clock = std::chrono::steady_clock;
    constexpr size_t kSpan = 1 << 20;
    static uint8_t a[kSpan], same[kSpan], other[kSpan], ring[kSpan];
    std::mt19937 rng(7);
    for (auto& v : a) v = uint8_t(rng());
    std::memcpy(same, a, kSpan);
    std::memcpy(other, a, kSpan);
    for (size_t i = 0; i < kSpan; i += 3072) other[i] ^= 1;  // differs in the first byte of each block
    const int n = 200000;
    for (size_t bytes : {size_t(3072), size_t(2096)}) {
        auto slice = [&](int i) { return (size_t(i) * 4096) % (kSpan - 4096); };
        long sink = 0;
        auto t0 = clock::now();
        for (int i = 0; i < n; i++) sink += Compare(a + slice(i), same + slice(i), bytes) == 0;
        auto t1 = clock::now();
        for (int i = 0; i < n; i++) sink += Compare(a + slice(i), other + slice(i), bytes) == 0;
        auto t2 = clock::now();
        for (int i = 0; i < n; i++) {
            Copy(ring + slice(i), a + slice(i), bytes);
            sink += ring[slice(i)];
        }
        auto t3 = clock::now();
        // as a draw has them: the block and the copy of the draw before's in cache, the ring ahead of the copy cold (a megabyte on)
        for (int i = 0; i < n; i++) {
            sink += Compare(a, same, bytes) == 0;
            __asm__ volatile("" ::: "memory");  // the same two blocks every time: not to be done once
        }
        auto t4 = clock::now();
        for (int i = 0; i < n; i++) {
            Copy(ring + size_t(i) * 4096 % (kSpan - 4096), a, bytes);
            sink += ring[size_t(i) * 4096 % (kSpan - 4096)];
        }
        auto t5 = clock::now();
        auto ns = [&](clock::time_point x, clock::time_point y) { return std::chrono::duration<double, std::nano>(y - x).count() / n; };
        std::printf("      %zu bytes, from cache that holds a megabyte: compare equal %.0f ns, differing in the first byte %.0f ns, copy %.0f ns\n", bytes,
                    ns(t0, t1), ns(t1, t2), ns(t2, t3));
        std::printf("      %zu bytes, as a draw has them (block hot): compare equal %.0f ns, copy to a cold ring %.0f ns (%ld)\n", bytes, ns(t3, t4),
                    ns(t4, t5), sink & 1);
    }
    Check(true, "timing of the compare against the copy it saves (informational)");
}

}  // namespace

int main() {
    CheckRepeatRules();
    CheckBound();
    CheckConstants();
    CheckSets();
    CheckValues();
    CheckModel();
    CheckModelSeesBugs();
    Bench();
    return g_fail;
}
