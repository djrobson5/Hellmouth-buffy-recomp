// What the Vulkan renderer may reuse from the draw before: the repeat path (Direct3D 12's, see d3d12.cpp's Draw), the descriptor
// sets, the constants already in the upload ring and what the open command buffer has bound. Plain values and no Vulkan calls, so
// tools/checks/vk_reuse_check.cpp can drive the decisions with made up draws and events; vk.cpp holds the handles and does the recording.
//
// The rules, all "when in doubt, don't reuse":
//  - A draw repeats the one before only when the game's draw state is the same (gpu::g_draw_same_state: no state call, clear,
//    copy, read-back or Present between), in the same command buffer with nothing recorded between (rec and gen are the same),
//    the same targets still open for rendering, the same vertex layout and 2D placement, the same host settings, and the draw before
//    did not read its own target (a copy of it is recorded before every such draw).
//  - Anything the renderer records other than the draws themselves (barriers, a rendering begun or ended, clears, copies,
//    uploads, passes, the menu) calls Recorded(): gen moves on and the bound state is forgotten.
//  - A new command buffer (rec) resets the ring and the descriptor pool: constants in the ring and sets of the frame are gone.
#pragma once
#include <array>
#include <cstdint>
#include <cstring>
#include <unordered_map>
#include <vector>

#include "gpu/vertex.h"

namespace gpu::vkreuse {

// why a draw did not repeat the one before: the first reason that stops it, in Direct3D 12's words where they match
enum class Why : uint8_t { Taken, Off, State, First, Recorded, Targets, Feedback, Layout, Settings, kCount };
inline const char* WhyName(Why w) {
    switch (w) {
        case Why::Taken: return "repeated";
        case Why::Off: return "reuse switched off";
        case Why::State: return "state changed";
        case Why::First: return "no draw before it this frame";
        case Why::Recorded: return "something recorded between";
        case Why::Targets: return "other targets";
        case Why::Feedback: return "a stage read its own target";
        case Why::Layout: return "other vertex layout or 2D placement";
        case Why::Settings: return "other settings";
        default: return "?";
    }
}

// the draw's vertex layout and 2D placement: what, besides the state, its pipeline and constants depend on
struct Shape {
    uint16_t regs = 0;
    uint64_t decode = 0;
    bool pretransformed = false, strip = false;
    bool quad = false, line_quads = false, points = false;
    Topology topology = Topology::Triangles;
    uint32_t buffer_count = 0;
    std::array<VertexElement, 16> elements{};
    uint32_t strides[16] = {};
    float place_a = 1, place_b = 0;

    static Shape Of(const Assembled& a, bool quad, bool line_quads, bool points, float place_a, float place_b) {
        Shape s;
        s.regs = a.regs;
        s.decode = a.decode;
        s.pretransformed = a.pretransformed;
        s.strip = a.strip;
        s.quad = quad;
        s.line_quads = line_quads;
        s.points = points;
        s.topology = a.topology;
        s.buffer_count = a.buffer_count;
        s.elements = a.elements;
        for (uint32_t i = 0; i < a.buffer_count && i < 16; i++) s.strides[i] = a.buffers[i].stride;
        s.place_a = place_a;
        s.place_b = place_b;
        return s;
    }
    bool operator==(const Shape& o) const {
        return regs == o.regs && decode == o.decode && pretransformed == o.pretransformed && strip == o.strip &&
               quad == o.quad && line_quads == o.line_quads && points == o.points && topology == o.topology &&
               buffer_count == o.buffer_count && place_a == o.place_a && place_b == o.place_b &&
               std::memcmp(strides, o.strides, sizeof(strides)) == 0 &&
               std::memcmp(elements.data(), o.elements.data(), sizeof(elements)) == 0;
    }
};

// what a draw reads that is not in the game's state and can change between two draws without a call of the game's (the menu's
// settings, F-key toggles, the movie thread, the render scale, the sample count, the colours of a palette)
struct Settings {
    float scale = 1, xmul = 1, fog_scale = 1, widen = 0, lod_bias = 0;
    uint32_t aniso = 0;
    uint32_t samples = 1;  // anti-aliasing: the sample count of the targets drawn into (the pipelines are made for it)
    uint32_t flags = 0;  // one bit each: sharpening, smooth 2D, console textures, movie, sharpening off, packs off, dump, replace
    // the colours of a P8 texture's palette are read from the guest's memory, which the game writes with no call: the stages that
    // have a palette (one bit each) and what those palettes held, where they were and a hash of the colours (0 without any)
    uint32_t palette_stages = 0;
    uint64_t palettes = 0;
    bool operator==(const Settings&) const = default;
};

// the draw's inputs to the decision, and the record of the last draw that went the whole way
struct Draw {
    uint64_t rec = 0;           // the command buffer begun: the frame
    uint64_t gen = 0;           // what was recorded besides draws
    const void* rt = nullptr;   // the targets drawn into
    const void* ds = nullptr;
    bool rendering = false;     // a rendering open on rt and ds
    bool feedback = false;      // a stage read the target being drawn (a copy of it recorded for the draw)
    bool fixed_transform = false;  // fixed function on untransformed vertices: the 2D placement is part of its constants
    Shape shape;
    Settings settings;
};

class Repeat {
public:
    // now: this draw; same_state: gpu::g_draw_same_state
    Why Check(bool enabled, bool same_state, const Draw& now) const {
        if (!enabled) return Why::Off;
        if (!same_state) return Why::State;
        if (!ok_ || last_.rec != now.rec) return Why::First;
        if (last_.gen != now.gen) return Why::Recorded;
        if (last_.rt != now.rt || last_.ds != now.ds || !now.rendering) return Why::Targets;
        if (last_.feedback) return Why::Feedback;
        if (!(last_.shape == now.shape)) return Why::Layout;
        if (!(last_.settings == now.settings)) return Why::Settings;
        return Why::Taken;
    }
    // a draw that went the whole way and was recorded to its end
    void Remember(const Draw& d) {
        last_ = d;
        ok_ = true;
    }
    // a draw that goes the whole way again, or stopped half way: nothing to repeat until one is recorded
    void Forget() { ok_ = false; }
    bool ok() const { return ok_; }
    // whether the draw before has a 2D placement: the next one's is worked out to compare with it only then
    bool fixed_transform() const { return ok_ && last_.fixed_transform; }
    // the stages of the draw before that had a palette: the next one's colours are read from memory to compare with them only then
    uint32_t palette_stages() const { return ok_ ? last_.settings.palette_stages : 0; }

private:
    bool ok_ = false;
    Draw last_;
};

// what the open command buffer has bound, as far as the draws know: a pipeline and a descriptor set with its two dynamic
// offsets. Forget on anything else that binds (a clear, a pass, the menu), a new command buffer and a rendering begun.
class Bound {
public:
    bool Pipe(uint64_t pipe) const { return pipe_ == pipe && pipe != 0; }
    bool Set(uint64_t set, uint32_t o0, uint32_t o1) const { return set_ == set && set != 0 && o0_ == o0 && o1_ == o1; }
    void BindPipe(uint64_t pipe) { pipe_ = pipe; }
    void BindSet(uint64_t set, uint32_t o0, uint32_t o1) {
        set_ = set;
        o0_ = o0;
        o1_ = o1;
    }
    void Forget() { *this = Bound{}; }

private:
    uint64_t pipe_ = 0, set_ = 0;
    uint32_t o0_ = 0, o1_ = 0;
};

// one block of constants as the last draw uploaded it: the next draw with the same bytes in the same ring points at the same place
class Constants {
public:
    // want to upload n bytes: reuse says take the last upload's place when the bytes are the same; track keeps the bytes to compare
    // (with reuse off, only to count how many draws had the same). upload(off, cpu) gets room in the ring and may fail.
    template <class UploadFn>
    bool Resolve(const void* p, size_t n, uint64_t ring, bool reuse, bool track, UploadFn&& upload, uint64_t& off,
                 bool& same) {
        same = (reuse || track) && valid_ && ring == ring_ && last_.size() == n && std::memcmp(last_.data(), p, n) == 0;
        if (same && reuse) {
            off = off_;
            return true;
        }
        uint8_t* cpu = nullptr;
        if (!upload(off, cpu)) return false;
        std::memcpy(cpu, p, n);
        if (reuse || track) {
            last_.assign(static_cast<const uint8_t*>(p), static_cast<const uint8_t*>(p) + n);
            off_ = off;
            ring_ = ring;
            valid_ = true;
        }
        return true;
    }
    void Forget() { valid_ = false; }

private:
    std::vector<uint8_t> last_;
    uint64_t off_ = 0, ring_ = 0;
    bool valid_ = false;
};

// a descriptor set's views, samplers and the layouts the views are read in (four of each), as handles and numbers
struct SetKey {
    uint64_t h[12] = {};
    bool operator==(const SetKey& o) const { return std::memcmp(h, o.h, sizeof(h)) == 0; }
    uint64_t Hash() const {
        uint64_t x = 1469598103934665603ull;
        for (uint64_t v : h) {
            x ^= v + 0x9E3779B97F4A7C15ull + (x << 6) + (x >> 2);
            x *= 1099511628211ull;
        }
        return x;
    }
};

// the sets made this frame (command buffer), by what they hold: the draw before's first, then the others; cleared with the pool.
// Set is the API's handle (a pointer or a number; a value-initialised one is none) or any number in a check.
enum class SetHit : uint8_t { New, Last, Frame };
template <class Set>
class SetCache {
public:
    // reuse: look for one; make(key) makes a new one, or returns none. Without reuse a new set every time, as ever.
    template <class MakeFn>
    Set Resolve(const SetKey& k, bool reuse, MakeFn&& make, SetHit& hit) {
        if (reuse) {
            if (last_valid_ && last_key_ == k) {
                hit = SetHit::Last;
                return last_set_;
            }
            auto it = map_.find(k.Hash());
            if (it != map_.end() && it->second.key == k) {
                hit = SetHit::Frame;
                last_key_ = k;
                last_set_ = it->second.set;
                last_valid_ = true;
                return last_set_;
            }
        }
        hit = SetHit::New;
        Set set = make(k);
        if (set != Set{}) {
            if (reuse) map_[k.Hash()] = Entry{k, set};
            last_key_ = k;
            last_set_ = set;
            last_valid_ = true;
        }
        return set;
    }
    void Clear() {
        map_.clear();
        last_valid_ = false;
    }
    size_t size() const { return map_.size(); }

private:
    struct Entry {
        SetKey key;
        Set set{};
    };
    std::unordered_map<uint64_t, Entry> map_;
    SetKey last_key_;
    Set last_set_{};
    bool last_valid_ = false;
};

}  // namespace gpu::vkreuse
