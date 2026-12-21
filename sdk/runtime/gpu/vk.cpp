// The Vulkan backend ([graphics] renderer = 1), phase 1 of notes/vulkan-plan.md: instance, device, swapchain, a frame
// ring, render targets by console address, Clear, and Present showing the front buffer. Draws are not done yet: every
// other call is a safe no-op, logged once.
// Init failing (no Vulkan, no 1.2 device, no swapchain) leaves the game on Direct3D 12 (xdk/d3d8.cpp).
#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <array>
#include <atomic>
#include <cctype>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <string>
#include <type_traits>
#include <unordered_map>
#include <unordered_set>
#include <vector>

#include "gpu/vk_loader.h"  // first: the platform define before vulkan.h is read
#if defined(_WIN32) || defined(XBE_HOST_VULKAN)  // the in-game menu: not in a build with neither window
#define VK_HAS_UI 1
#ifndef IMGUI_IMPL_VULKAN_NO_PROTOTYPES
#define IMGUI_IMPL_VULKAN_NO_PROTOTYPES
#endif
#include <imgui.h>
#include <backends/imgui_impl_vulkan.h>
#ifdef _WIN32
#include <backends/imgui_impl_win32.h>
#endif
#endif

#include "app/app.h"
#include "core/log.h"
#include "gpu/ao.h"
#include "gpu/backend.h"
#include "gpu/common.h"
#include "gpu/mips.h"
#include "gpu/msaa.h"
#include "gpu/perf.h"
#include "gpu/shaders.h"
#include "gpu/shadow.h"
#include "gpu/spirv.h"
#include "gpu/vertex.h"
#include "gpu/vk_reuse.h"
#include "gpu/texture.h"
#include "gpu/texture_pack.h"
#include "gpu/vk_loader.h"
#include "kernel/kernel.h"
#include "kernel/memory.h"
#include "third_party/smaa/AreaTex.h"
#include "third_party/smaa/SearchTex.h"

namespace gpu {

namespace {

using namespace gpu::vk;

constexpr uint32_t kFrames = 2;  // frames in flight
constexpr uint32_t kUploadRings = 2;  // upload rings a frame in flight may have (VkBackend::NextRing)

// perf (gpu/perf.h): Direct3D 12's counters, filled where the work is the same so the two logs read line by line, and
// what only Vulkan does. The counts are always kept; the clocks are PerfScope's (one pair of reads per event) except
// on the per draw paths, which read DrawClock and so only run with XBE_PERF.
struct VkPerf : Perf {
    // milliseconds
    double nested = 0;       // slot turnover taken inside another timed scope, which leaves it out of its own total
    double reset = 0;        // the slot's command pool, descriptor pool and retired images reset (in present, as wait is)
    double acquire = 0;      // vkAcquireNextImageKHR; with queue present, the swap above
    double qpresent = 0;     // vkQueuePresentKHR
    double submit = 0;       // vkQueueSubmit
    double submit_wait = 0;  // a Submit that waited for the GPU: a read-back, a full ring, a target made again
    double v_desc = 0, v_begin = 0, v_rec = 0, v_barrier = 0;  // per draw: descriptors, begin rendering, recording, barriers
    uint64_t fence_waits = 0, submit_waits = 0, submits = 0;
    uint64_t pipe_lookups = 0, pipe_binds = 0, pipe_changes = 0;
    uint64_t set_allocs = 0, set_writes = 0, set_binds = 0, dyn_cmds = 0, geo_binds = 0;
    uint64_t barriers = 0, copies = 0, render_begins = 0, render_ends = 0;
    uint64_t mem_allocs = 0, buf_creates = 0, img_creates = 0, ring_calls = 0;
    uint64_t ring_seconds = 0;  // frames' uploads that went on in a second ring (NextRing)
    // the reuse (vk_reuse.h): how each draw went, and what was skipped
    uint64_t why[size_t(vkreuse::Why::kCount)] = {};     // the repeat path taken, or why not (the first reason)
    uint64_t set_last = 0, set_frame = 0;                 // a descriptor set the draw before's, or from the frame's cache
    uint64_t set_bind_skips = 0, pipe_bind_skips = 0;     // binds left out: the set and offsets, the pipeline, already bound
    uint64_t vsc_reused = 0, dc_reused = 0;               // constants already in the ring from an earlier draw
    uint64_t tex_skipped = 0;                             // draws that did not look up their four textures (the repeat path)
    uint64_t marks = 0;                                   // clock reads by the draw's part timer (XBE_PERF)
    double d_cmp = 0;   // XBE_PERF: the compare of constants and the lookup of sets, inside the constants and views parts
    double d_gap = 0;   // XBE_PERF: the draw's time less the sum of its parts
    double d_tail = 0;  // XBE_PERF: after the draw call: what the draw before is remembered by
};
VkPerf g_perf;

// a top level timed scope (a draw, clear, copy, read-back, the present): its time less the slot turnover that fell inside it
struct TopScope {
    double& acc;
    PerfClock::time_point t;
    double nested0 = g_perf.nested;
    explicit TopScope(double& a, bool timed = true) : acc(a), t(timed ? PerfClock::now() : PerfClock::time_point{}) {}
    ~TopScope() {
        if (t != PerfClock::time_point{}) acc += PerfMs(t) - (g_perf.nested - nested0);
    }
};
// a draw's parts in order (XBE_PERF only, 0 otherwise): Mark is the time since the last, less the slot turnover in it
struct PartTimer {
    PerfClock::time_point t = DrawClock::now();
    double nested0 = g_perf.nested;
    double sum = 0;  // the parts so far, for the draw's gap: its time in no part
    uint32_t marks = 0;
    // one clock read a mark: the time since the last, less the slot turnover in it, and the next part starts at once. (It once read the
    // clock twice, to measure and to start the next, which left the time between the two in no part: about 13 reads a draw)
    double Mark() {
        if (!g_draw_timing) return 0.0;
        PerfClock::time_point n = PerfClock::now();
        double ms = std::chrono::duration<double, std::milli>(n - t).count() - (g_perf.nested - nested0);
        t = n;
        nested0 = g_perf.nested;
        sum += ms;
        marks++;
        return ms;
    }
};
// the draw's time less its parts, at the end of the draw, and the clock reads the parts took (XBE_PERF only)
struct DrawGap {
    PartTimer& part;
    PerfClock::time_point t = DrawClock::now();
    double nested0 = g_perf.nested;
    explicit DrawGap(PartTimer& p) : part(p) {}
    ~DrawGap() {
        if (!g_draw_timing) return;
        g_perf.d_gap += PerfMs(t) - (g_perf.nested - nested0) - part.sum;
        g_perf.marks += part.marks;
    }
};

#ifdef _WIN32
constexpr const char* kWindowSurfaceExtension = VK_KHR_WIN32_SURFACE_EXTENSION_NAME;
#elif defined(__ANDROID__)
constexpr const char* kWindowSurfaceExtension = VK_KHR_ANDROID_SURFACE_EXTENSION_NAME;
#else
constexpr const char* kWindowSurfaceExtension = VK_EXT_METAL_SURFACE_EXTENSION_NAME;
#endif

bool HasExtension(const std::vector<VkExtensionProperties>& list, const char* name) {
    for (const VkExtensionProperties& e : list)
        if (std::strcmp(e.extensionName, name) == 0) return true;
    return false;
}

const char* ResultName(VkResult r) {
    switch (r) {
        case VK_SUCCESS: return "VK_SUCCESS";
        case VK_NOT_READY: return "VK_NOT_READY";
        case VK_TIMEOUT: return "VK_TIMEOUT";
        case VK_SUBOPTIMAL_KHR: return "VK_SUBOPTIMAL_KHR";
        case VK_ERROR_OUT_OF_HOST_MEMORY: return "VK_ERROR_OUT_OF_HOST_MEMORY";
        case VK_ERROR_OUT_OF_DEVICE_MEMORY: return "VK_ERROR_OUT_OF_DEVICE_MEMORY";
        case VK_ERROR_INITIALIZATION_FAILED: return "VK_ERROR_INITIALIZATION_FAILED";
        case VK_ERROR_DEVICE_LOST: return "VK_ERROR_DEVICE_LOST";
        case VK_ERROR_EXTENSION_NOT_PRESENT: return "VK_ERROR_EXTENSION_NOT_PRESENT";
        case VK_ERROR_FEATURE_NOT_PRESENT: return "VK_ERROR_FEATURE_NOT_PRESENT";
        case VK_ERROR_INCOMPATIBLE_DRIVER: return "VK_ERROR_INCOMPATIBLE_DRIVER";
        case VK_ERROR_SURFACE_LOST_KHR: return "VK_ERROR_SURFACE_LOST_KHR";
        case VK_ERROR_NATIVE_WINDOW_IN_USE_KHR: return "VK_ERROR_NATIVE_WINDOW_IN_USE_KHR";
        case VK_ERROR_OUT_OF_DATE_KHR: return "VK_ERROR_OUT_OF_DATE_KHR";
        default: return "VkResult";
    }
}

// a Vulkan handle as a number (a pointer on 64 bit builds, a number on 32 bit ones)
template <class H>
uint64_t HandleNumber(H h) {
    if constexpr (std::is_pointer_v<H>) return uint64_t(reinterpret_cast<uintptr_t>(h));
    else return uint64_t(h);
}

class VkBackend;
// the pipeline cache file's lock, and the backend whose cache it is (null once that is destroyed): a save from the thread that relaunches
// or ends the run must not meet the backend's own destruction
std::mutex g_pipe_lock;
VkBackend* g_pipe_owner = nullptr;

class VkBackend final : public Backend {
public:
    ~VkBackend() override { Destroy(); }

    bool Init(uint32_t width, uint32_t height) override;
    const char* InitError() const override { return error_.empty() ? nullptr : error_.c_str(); }

    void Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
               uint32_t stencil) override;
    void Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) override;
    void Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points) override;
    void Present(const Surface& front) override;
    void Sync(uint32_t data, uint32_t size) override;
    // a NOOVERWRITE lock: read back at once (D3D12 hands over a finished copy a frame old instead)
    void SyncLate(uint32_t data) override { Sync(data, 0); }
    void Flush() override;
    void ResetResources() override;
    bool SupportsReset() const override { return true; }
    void SetGamma(const uint8_t* ramp) override;
    // ambient occlusion over the finished scene (gpu/ao.h)
    void SceneDone(const State& s, const SceneProjection& p) override;
    // the game's shadow fade quad is about to be drawn (alpha) or has been (0): soft shadow edges (gpu/shadow.h)
    void ShadowFade(const State& s, uint32_t alpha, const SceneProjection& p) override;
    // queries, fences and busy checks: the Backend defaults (none counted, so every test reads as visible; never behind)

private:
    bool Fail(const std::string& why) {
        error_ = why;
        LOGR("vulkan: %s", why.c_str());
        return false;
    }
    bool Fail(const char* what, VkResult r) { return Fail(std::string(what) + " failed (" + ResultName(r) + ")"); }

    bool CreateInstance();
    bool CreateSurface();
    bool PickDevice();
    bool CreateDevice();
    bool CreateSwapchain();
    void DestroySwapchain();
    bool CreateFrames();
    void Destroy();
    bool PickDepthFormat();
    bool CreateDrawResources();
    struct Frame;
    const char* MakeRing(Frame& f, uint32_t i, VkResult& r);
    void DestroyRing(Frame& f, uint32_t i);
    bool NextRing();

    // an image with its own memory and one view
    struct Image {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkImageView view0 = VK_NULL_HANDLE;  // a guest texture given a generated chain: a view of its level 0 alone (2D draws read it)
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        uint32_t levels = 1, layers = 1;
        uint32_t w = 0, h = 0;
    };
    // device_local_only: no fallback to other memory (anti-aliasing's twins: a count that does not fit in the card's memory is stepped down)
    bool MakeImage(Image& im, const VkImageCreateInfo& ci, VkImageViewType view, VkImageAspectFlags view_aspect, bool device_local_only = false);
    void DestroyImage(Image& im);
    void Retire(Image& im);
    bool CreateDummy(Image& im, VkImageType type, VkImageViewType view, VkFormat fmt, uint32_t layers);
    void Barrier(VkImage image, const VkImageSubresourceRange& range, VkImageLayout& cur, VkImageLayout want);
    bool Upload(VkDeviceSize size, VkDeviceSize align, bool may_flush, VkDeviceSize& off, uint8_t*& cpu);

    // a console surface drawn into: a colour or depth image at the surface's console size (render scale comes later)
    struct Target {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE;
        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        bool depth = false;
        uint32_t gw = 0, gh = 0;  // the console's size
        uint32_t w = 0, h = 0;    // drawn at render scale
        uint32_t data = 0, bytes = 0;  // guest memory under it
        uint64_t epoch = 0, sig = 0;   // the last lock seen, its memory as last matched
        bool drawn = false;            // the GPU wrote it since the last read-back
        VkImageView sample_view = VK_NULL_HANDLE;  // a depth target read by a shader: its depth alone
        Image fb;  // the copy a draw reads of the target it draws into
        // anti-aliasing: the multisampled twin draws go to, for the targets at the frame's size (WantMs); the plain image above is what
        // everything else reads, resolved from the twin when ms_new, and written past it (uploads, copies, passes) when res_new
        Image ms;
        bool ms_new = false;   // the twin holds draws the plain image lacks
        bool res_new = false;  // the plain image holds writes the twin lacks
    };
    Target* EnsureTarget(const Surface& s, bool depth);
    uint64_t SizedTargetKey(uint32_t data, bool depth, uint32_t gw, uint32_t gh) const;
    Target* FindTarget(const Surface& s, bool depth);
    void DestroyTarget(Target& t);
    // anti-aliasing ([graphics] anti_aliasing). The notes are at WantMs. Draws, clears and the passes that change the picture go to a target's
    // twin when every target of the draw has one (UseMs); everything that reads or partly writes the plain image calls ReadyRes first, and a
    // draw into the twin calls ReadyMs
    bool QuerySamples();
    uint32_t PickSamples();
    bool WantMs(const Target& t) const;
    bool MakeMs(Target& t);
    bool MsFits(const Target& t) const;
    void MsWritten(bool depth);  // a barrier after writes made outside a draw, into an image that stays an attachment
    bool UseMs(const Target* rt, const Target* ds) const { return (rt || ds) && (!rt || rt->ms.image) && (!ds || ds->ms.image); }
    void ReadyRes(Target& t);
    void ReadyMs(Target& t);
    void ClearMsStencil(Target& t);
    void ResWritten(Target& t) {
        if (t.ms.image) t.res_new = true;
    }
    // a console rect in the target's own pixels, clamped to it
    static VkRect2D ScaledRect(const Target& t, int32_t x0, int32_t y0, int32_t x1, int32_t y1);
    void MaskedClear(const State& s, Target& t, uint32_t count, const uint8_t* rects, uint32_t color, uint32_t mask);
    bool CpuWrote(Target& t);
    void UploadTarget(Target& t);
    bool FindMemory(uint32_t bits, VkMemoryPropertyFlags want, uint32_t& index) const;

    // recording: one command buffer per frame, open from the first command to Present (or Flush)
    VkCommandBuffer Cmd();
    void Submit(bool wait);
    void ToLayout(VkImage image, bool depth, VkImageLayout& cur, VkImageLayout want);
    // dynamic rendering (or, without it, a render pass) into rt / ds (either may be null), kept open across draws until a transfer needs it closed
    bool BeginRendering(Target* rt, Target* ds);
    void EndRendering();
    // The render pass path (no dynamic rendering). Every attachment is in its attachment layout through a pass, initial and final: the
    // layout the tracker (ToLayout) holds for it while it is drawn into, so the passes change no layout and the tracker needs no knowledge
    // of them. The depth buffer's depth and stencil are always loaded and stored. A pass is made for a colour format, a depth format (either
    // may be none), a sample count and the colour's load op; a framebuffer for a pass, its views and a size. Framebuffers are dropped with the
    // views they hold (ForgetFramebuffers, from DestroyImage, DestroyTarget and DestroySwapchain, which already wait for the GPU as they
    // destroy the view), both kinds at Destroy.
    VkRenderPass RenderPassFor(VkFormat color, VkFormat depth, uint32_t samples, VkAttachmentLoadOp color_load);
    VkFramebuffer FramebufferFor(VkRenderPass pass, VkImageView color, VkImageView depth, VkExtent2D size);
    void ForgetFramebuffers(VkImageView view);
    bool BeginPass(VkCommandBuffer cb, VkFormat color_fmt, VkImageView color, VkFormat depth_fmt, VkImageView depth, VkExtent2D size,
                   VkAttachmentLoadOp color_load);
    void EndPass(VkCommandBuffer cb) {
        if (dynamic_rendering_) vkCmdEndRenderingKHR(cb);
        else vkCmdEndRenderPass(cb);
    }
    bool CanBeginPass() const { return dynamic_rendering_ ? vkCmdBeginRenderingKHR != nullptr : vkCmdBeginRenderPass != nullptr; }
    std::map<std::array<uint64_t, 4>, VkRenderPass> render_passes_;
    std::map<std::array<uint64_t, 5>, VkFramebuffer> framebuffers_;
    std::unordered_map<VkPipeline, VkFormat> pass_formats_;  // the output format of each pass pipeline (PassPipeline), for RunPass's render pass
    void BlitToScreen(VkCommandBuffer cb, Target* front, uint32_t index);
    // the gamma ramp as a 256 x 1 lookup, as D3D12's: only a ramp that changes something leaves the plain blit
    uint8_t Brighten(uint8_t v) const;
    void UploadGammaRamp();
    // the picture's way to the window when anything changes it: averaged down when drawn larger than shown, SMAA, then
    // sharpening, the ramp and the colour look (kBlitHlsl)
    struct PassArea {
        VkImageView target;
        VkExtent2D size;     // the target's
        int32_t x, y, w, h;  // where the picture goes in it
    };
    // multiply: the colour blended as dst * src (ambient occlusion's grey); the same shader serves with and without
    // stencil_mask: the pass is drawn with the depth buffer's stencil attached, where it is not 0 (the stencil set to 0 there)
    // samples: the sample count of the image it draws into (anti-aliasing's twin), 1 for the plain one
    VkPipeline PassPipeline(const char* hlsl, uint32_t id, const char* entry, VkFormat fmt, bool multiply = false, bool stencil_mask = false,
                            uint32_t samples = 1);
    bool PassImage(Image& im, VkFormat fmt, uint32_t w, uint32_t h);
    // depth_in: the inputs (bit i for t_i) that are the depth buffer's depth view, read in its read only layout. stencil: the depth buffer's
    // view (depth and stencil, in its attachment layout) to draw with, for a pipeline made with stencil_mask
    bool RunPass(VkCommandBuffer cb, VkPipeline pipe, const void* constants, uint32_t bytes, const VkImageView (&in)[3],
                 const PassArea& area, VkAttachmentLoadOp load, uint32_t depth_in = 0, VkImageView stencil = VK_NULL_HANDLE);
    bool DrawPicture(VkCommandBuffer cb, Target& front, uint32_t index, const PassArea& area, float sharpen, bool smaa);
    bool SmaaTables();
    const Image* Smaa(VkCommandBuffer cb, VkImageView src, uint32_t w, uint32_t h);
    Image shown_;  // the frame averaged down to the size it is shown
    Image smaa_area_, smaa_search_, smaa_edges_, smaa_weights_, smaa_out_;
    // ambient occlusion (SceneDone): the occlusion and its blur, at the scene's size; the frame it last ran in (once a frame), what
    // it needs (AoWanted: the setting and the ' key; XBE_AO_DEBUG=1 shows the term alone, 2 as applied)
    Image ao_a_, ao_b_;
    uint64_t ao_frame_ = ~0ull;
    bool ao_failed_ = false;
    bool AoWanted() const;
    // soft shadow edges (ShadowFade, SoftShadowFade): the shadow's mask and its blur, at the scene's size; the fade the game has begun
    // (its alpha, 1 to 255, and the camera; 0 when none is), and whether the passes failed to be made
    Image soft_a_, soft_b_;
    uint32_t fade_alpha_ = 0;
    SceneProjection fade_proj_;
    bool soft_failed_ = false;
    bool SoftShadowFade(const State& s, uint32_t count);
    bool smaa_failed_ = false;
    float point_max_ = 1.0f;  // the largest point the device draws
    VkSampler point_sampler_ = VK_NULL_HANDLE;  // point and clamped: the lookup and SMAA's point reads
    uint8_t ramp_[768] = {};  // red, green, blue
    bool ramp_set_ = false, ramp_dirty_ = false;
    bool gamma_ = false;      // the lookup changes something
    float brightness_ = 1.0f;  // the brightness the lookup was last made with
    Image lut_;
    VkSampler screen_sampler_ = VK_NULL_HANDLE;  // linear and clamped, as the plain blit reads the front buffer
    bool InitUi();
    void RenderUi(VkCommandBuffer cb, uint32_t index);
    void* UiPicture(const std::filesystem::path& file);  // app::g_ui_picture
    struct UiPictureEntry {
        Image image;
        VkDescriptorSet set = VK_NULL_HANDLE;  // stays null for a file that can't be read
    };
    std::unordered_map<std::string, UiPictureEntry> ui_pictures_;
    void CountFps();
    bool ui_ = false;  // ImGui's Vulkan backend is set up
    bool can_shoot_ = false;  // the swapchain can be copied from
    void PictureRect(int32_t& x, int32_t& y, int32_t& w, int32_t& h) const;
    bool EnsureReadback(VkDeviceSize bytes);
    bool ShotCopy(VkCommandBuffer cb, uint32_t index, uint32_t& w, uint32_t& h);
    void ShotSave(uint32_t w, uint32_t h);
    VkDescriptorPool ui_pool_ = VK_NULL_HANDLE;
    double fps_ = 0;
    uint64_t fps_frames_ = 0;
    uint64_t fps_start_ = 0;

    // draws
    struct Tex {
        Image img;
        TextureDesc d;
        uint32_t levels = 1, host_w = 0, host_h = 0;
        bool mips = false;  // levels below the game's one are made here (WantsGeneratedMips); d.levels stays the game's
        uint64_t sig = 0, frame = 0, palette = 0;
        // texture packs: the hash of its contents (0 until asked), and the picture drawn in its place
        bool packable = false, repl_asked = false;
        uint64_t pack_hash = 0;
        const Image* repl = nullptr;
    };
    struct StageBind {
        VkImageView view = VK_NULL_HANDLE;
        VkImageView view0 = VK_NULL_HANDLE;  // the same texture's level 0 alone, when it has a generated chain

        VkImageLayout layout = VK_IMAGE_LAYOUT_UNDEFINED;
        bool target = false;
        uint32_t width = 1, height = 1;        // the console's, for its texture coordinates
        uint32_t bound_w = 1, bound_h = 1;     // of the picture bound: a texture pack's may be larger
        float wide = 0;                        // kTexWide: host texels per console texel of the target read into a smaller one
    };
    struct PipeKey {
        VkShaderModule vs, ps;
        uint32_t regs, buffers, strides[16], elements[16];
        uint32_t topo, strip, has_rt, has_ds;
        uint32_t blend, src, dst, op, wmask;
        uint32_t zen, zwrite, zfunc, sten, sfunc, smask, swmask, sfail, szfail, spass;
        uint32_t cull, ccw, fill;
        int32_t zbias;
        float zslope;
        uint32_t samples;   // anti-aliasing: the targets' sample count, 1 without
        uint32_t render_pass;  // 1 on the render pass path (made against a render pass), 0 with dynamic rendering; the key is hashed as bytes, so it has no padding (the assert below)
    };
    static_assert(sizeof(PipeKey) == 2 * sizeof(VkShaderModule) + 4 * (2 + 16 + 16 + 4 + 5 + 10 + 3 + 2 + 2), "PipeKey has padding, which is hashed");
    VkShaderModule ShaderModule(uint64_t key, const std::string& hlsl, spirv::Stage stage, const char* entry = "main");
    void BindTexture(const State& s, int i, Target* rt, Target* ds, StageBind& sb, TexInfo& info);
    VkImageView GuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi, StageBind& sb);
    void UploadTexture(Tex& tx, const uint8_t* p, const uint32_t* colours);
    void TexturePack(Tex& tx, const uint8_t* p, const uint32_t* colours);
    const Image* PackImage(uint64_t hash);
    bool LoadPackImage(const std::filesystem::path& file, Image& out);
    VkSampler StageSampler(const State& s, int i, const TexInfo& info, bool target, float extra_bias);
    pack::Library pack_lib_;
    std::unordered_map<uint64_t, Image> pack_cache_;  // by hash; shared by every texture with those contents
    std::unordered_set<uint64_t> dumped_, hud_logged_;
    VkPipeline Pipeline(const PipeKey& k);
    // the draw before's pipeline, views and samplers, kept with XBE_PERF only, for the perf line "draws like the one before" (its constants
    // are the reuse's: vsc_cache_, dc_cache_); bound_pipe_ is the pipeline last bound in this command buffer
    struct LastDraw {
        bool valid = false;
        VkPipeline pipe = VK_NULL_HANDLE;
        VkImageView views[4] = {};
        VkSampler samplers[4] = {};
    } last_draw_;
    VkPipeline bound_pipe_ = VK_NULL_HANDLE;
    // reuse (vk_reuse.h). reuse_ is off with XBE_VK_NO_REUSE: every draw goes the whole way, with a descriptor set of its own, its
    // constants uploaded, and every bind and state command recorded (the dynamic offsets of the layout stay, as the draw's layouts do)
    bool reuse_ = std::getenv("XBE_VK_NO_REUSE") == nullptr;
    // the constants kept in the ring have a switch of their own, XBE_VK_NO_CONST_REUSE (the compare of 3 KB is not cheaper than the copy it
    // saves on every machine: its gain is ring bytes and a set bind left out), to compare on a ring and a card
    bool reuse_consts_ = reuse_ && std::getenv("XBE_VK_NO_CONST_REUSE") == nullptr;
    bool draw_done_ = true;  // the last Draw went to its end (as a repeat or the whole way); false: it stopped short
    uint64_t rec_ = 0;  // command buffers begun: counts frames, and ring and pool resets
    uint64_t gen_ = 0;  // counts what was recorded besides the draws' own commands
    // every command that is not a draw's own (barrier, rendering begun or ended, clear, copy, upload, pass, menu) calls this
    // (tools/checks/check_vk_reuse.sh checks that each function of this file that records one does)
    void Recorded() {
        gen_++;
        bound_.Forget();
    }
    vkreuse::Repeat rep_;
    vkreuse::Bound bound_;
    vkreuse::Constants vsc_cache_, dc_cache_;
    bool read_own_target_ = false;  // a stage of the draw read the target it draws into (a copy of it is recorded for the draw)
    // the draw's palettes (a P8 stage's colours, read from the guest's memory at each bind): a value for each stage that has one, and
    // which stages
    uint64_t stage_pal_[4] = {};
    uint32_t pal_stages_ = 0;
    bool last_prog_ = false;        // the draw before had a vertex program (the perf line counts the repeats' too)
    vkreuse::Settings ReadSettings() const;
    bool RepeatDraw(const Assembled& a);
    VkDescriptorSetLayout draw_set_layout_ = VK_NULL_HANDLE;  // the draws' set: b0 and b1 as dynamic uniform buffers
    VkPipelineLayout draw_pipe_layout_ = VK_NULL_HANDLE;
    bool PresentFrame(const Surface& front);
#ifdef __ANDROID__
    bool EnsureSurface();
#endif
    void LogFrame();

    std::string error_;
    VkInstance instance_ = VK_NULL_HANDLE;
    VkSurfaceKHR surface_ = VK_NULL_HANDLE;
#ifdef __ANDROID__
    bool surface_lost_ = false;   // acquire or present said VK_ERROR_SURFACE_LOST_KHR: the window's surface is gone
    bool surface_stale_ = false;  // the app was away (no window, or in the background) since the surface was made: it is made again
#endif
    VkPhysicalDevice gpu_ = VK_NULL_HANDLE;
    VkDevice device_ = VK_NULL_HANDLE;
    VkQueue queue_ = VK_NULL_HANDLE;
    uint32_t family_ = 0;
    bool dynamic_rendering_ = false;  // VK_KHR_dynamic_rendering (core in 1.3); else render passes and framebuffers (XBE_VK_RENDER_PASSES=1 forces them)
    bool timeline_ = false;           // VK 1.2 timeline semaphores (a 1.1 device goes without: nothing waits on one yet)
    uint32_t api_ = VK_API_VERSION_1_2;  // the version the instance was asked for: 1.2, or 1.1 on a 1.1 loader

    VkSwapchainKHR swap_ = VK_NULL_HANDLE;
    VkFormat swap_fmt_ = VK_FORMAT_UNDEFINED;
    VkExtent2D extent_{};
    bool vsync_ = true;
    std::vector<VkImage> images_;
    std::vector<VkImageView> image_views_;  // the menu draws into them
    std::vector<VkSemaphore> rendered_;  // one per swapchain image: presentation waits on it

    struct Frame {
        VkCommandPool pool = VK_NULL_HANDLE;
        VkCommandBuffer cmd = VK_NULL_HANDLE;
        VkFence done = VK_NULL_HANDLE;
        VkSemaphore acquired = VK_NULL_HANDLE;
        // Upload's ring. upload, upload_cpu and used are the one in use: rings[0], made at the start, or a second one, made when a frame
        // fills the first (NextRing) and destroyed when no frame of this slot has needed it for kRingIdleFrames
        VkBuffer upload = VK_NULL_HANDLE;
        uint8_t* upload_cpu = nullptr;
        VkDeviceSize used = 0;
        VkBuffer rings[kUploadRings] = {};
        VkDeviceMemory ring_mem[kUploadRings] = {};
        uint8_t* ring_cpu[kUploadRings] = {};
        uint32_t ring = 0;       // which of them is in use
        uint32_t ring_idle = 0;  // uses of this slot since the second ring was last needed
        VkDescriptorPool sets = VK_NULL_HANDLE;
        vkreuse::SetCache<VkDescriptorSet> set_cache;  // the draws' sets of this command buffer, by what they hold (cleared with the pool)
        std::vector<Image> garbage;  // destroyed when the slot comes round again
    };
    static constexpr VkDeviceSize kUploadSize = 64ull << 20;
    static constexpr VkDeviceSize kUploadReserve = 16ull << 20;
    static constexpr uint32_t kRingIdleFrames = 600;
    // how full the first ring is when a draw moves on to the next. XBE_VK_RING_MARK_MB=<n> lowers it, to try the second ring in every
    // scene (a draw that reads the wrong ring's constants or vertices shows at once)
    VkDeviceSize first_mark_ = [] {
        const char* e = std::getenv("XBE_VK_RING_MARK_MB");
        VkDeviceSize mb = e ? std::strtoull(e, nullptr, 10) : 0;
        return mb && (mb << 20) < kUploadSize - kUploadReserve ? mb << 20 : kUploadSize - kUploadReserve;
    }();
    static constexpr uint32_t kSetsPerFrame = 8192;
    Frame frames_[kFrames];
    uint32_t frame_ = 0;
    bool lost_ = false;
    bool recording_ = false;  // frames_[frame_].cmd is open

    VkPhysicalDeviceMemoryProperties mem_props_{};
    VkFormat depth_fmt_ = VK_FORMAT_D24_UNORM_S8_UINT;
    std::unordered_map<uint64_t, Target> targets_;  // by SizedTargetKey: console address << 1 | depth, and for some surfaces their size
    Target* render_rt_ = nullptr;  // what the open dynamic rendering draws into
    Target* render_ds_ = nullptr;
    bool rendering_ = false;
    uint64_t presents_ = 0;
    // generated mip chains ([graphics] generate_mips): what they cost and where draws read them (texture.h LogMipStats); a draw
    // counted here went the whole way, not the repeat path
    MipStats mips_;
    // the first frame presented without an error (logged, app/vulkan_check.cpp), and since when acquire or present has failed
    // before it; started_ is Init's start
    bool first_presented_ = false;
    PerfClock::time_point started_{}, failing_since_{};
    void PresentFailed(const char* why);
    // render scale ([display] render_percent of the window's height), wider by xmul_ for a game with wide targets
    float scale_ = 1.0f, xmul_ = 1.0f;
    uint32_t guest_w_ = 640, guest_h_ = 480;
    // anti-aliasing: the sample count draws use (1 off), what the card takes for the frame's targets (a mask of counts, msaa::Supported), the
    // most a twin was made for (a twin that could not be made lowers it to the next count down, and the next check makes the targets again;
    // the setting or the render scale changing lifts it), and the setting last seen
    uint32_t samples_ = 1, ms_supported_ = 0, ms_logged_ = ~0u, ms_cap_ = 8, ms_asked_ = 0;
    void PickScale();
    bool ScaleChanged();
    uint32_t scratch_w_ = 0, scratch_h_ = 0;
    Image scratch_;  // console sized: read-backs shrink into it, CPU pixels are enlarged from it
    bool EnsureScratch(uint32_t w, uint32_t h);

    VkDescriptorSetLayout set_layout_ = VK_NULL_HANDLE;
    VkPipelineLayout pipe_layout_ = VK_NULL_HANDLE;
    VkPipelineCache pipe_cache_ = VK_NULL_HANDLE;
    // the pipeline cache's file (vulkan-pipelines.bin in the shader cache folder), so that the pipelines one run built are hits in the next, the
    // level's new process included. Loaded when the cache is made, if its header is this card's and driver's; saved (a temporary file, then
    // renamed) after a burst of new pipelines has been quiet for a moment, before a relaunch or the end of the run (SavePipelineCacheNow).
    // pipes_new_ counts the pipelines made since the last save (any thread that draws); the save itself is g_pipe_lock's. XBE_VK_NO_PIPELINE_FILE=1: no file.
    std::atomic<uint32_t> pipes_new_{0};
    std::atomic<int64_t> pipe_first_ns_{0}, pipe_last_ns_{0};  // steady clock: the first and the latest of those
    bool pipe_file_ = false;                                    // saving on (g_pipe_lock)
    std::filesystem::path pipe_path_;
    size_t pipe_saved_size_ = 0;
    uint64_t pipe_saved_hash_ = 0;
    std::vector<uint8_t> PipelineFileData(const VkPhysicalDeviceProperties& p);
    void NotePipelineMade();
    void MaybeSavePipelineCache();
    void SavePipelineCache(const char* why);  // g_pipe_lock held
    static void SavePipelineCacheNow();       // kernel::g_save_gpu_caches: Relaunch and Shutdown call it, from any thread
    VkPipelineLayout clear_layout_ = VK_NULL_HANDLE;  // MaskedClear's: the colour as a push constant
    VkPipeline clear_pipes_[4][16] = {};              // by sample count (1, 2, 4, 8) and colour write mask
    VkDeviceSize ubo_align_ = 256;
    bool anisotropy_ = false;  // the card's samplerAnisotropy, asked for at device creation
    bool fill_lines_ = false;  // fillModeNonSolid: wireframe
    bool decode_bc_ = false;   // the card can't sample BC1 to BC3 (or XBE_VK_DECODE_BC=1): the game's DXT textures are decoded to RGBA8 on upload
    Image dummy_[4];           // 2D, cube, 3D, depth
    VkBuffer readback_ = VK_NULL_HANDLE;  // Sync's, host visible, grown as needed
    VkDeviceMemory readback_mem_ = VK_NULL_HANDLE;
    uint8_t* readback_cpu_ = nullptr;
    VkDeviceSize readback_size_ = 0;
    VkSampler plain_sampler_ = VK_NULL_HANDLE, compare_sampler_ = VK_NULL_HANDLE;
    std::unordered_map<uint64_t, VkShaderModule> modules_;
    std::unordered_map<uint64_t, VkPipeline> pipelines_;
    std::unordered_map<uint64_t, VkSampler> samplers_;
    std::unordered_map<uint64_t, Tex> textures_;
    Assembled asm_;
};

constexpr VkFormat kColorFormat = VK_FORMAT_B8G8R8A8_UNORM;  // the console's A8R8G8B8, as D3D12's B8G8R8A8

// what a dumped or replaced texture is held as; Unknown for the formats a file can't hold
pack::Format PackFormat(Host h) {
    switch (h) {
        case Host::BGRA8: return pack::Format::BGRA8;
        case Host::BC1: return pack::Format::BC1;
        case Host::BC2: return pack::Format::BC2;
        case Host::BC3: return pack::Format::BC3;
        default: return pack::Format::Unknown;
    }
}

VkFormat PackVkFormat(pack::Format f) {
    switch (f) {
        case pack::Format::RGBA8: return VK_FORMAT_R8G8B8A8_UNORM;
        case pack::Format::BGRA8: return VK_FORMAT_B8G8R8A8_UNORM;
        case pack::Format::BC1: return VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case pack::Format::BC2: return VK_FORMAT_BC2_UNORM_BLOCK;
        case pack::Format::BC3: return VK_FORMAT_BC3_UNORM_BLOCK;
        case pack::Format::BC7: return VK_FORMAT_BC7_UNORM_BLOCK;
        default: return VK_FORMAT_UNDEFINED;
    }
}

// a DXT level as DecodeLevel gives it (block rows, every depth slice) replaced by w x h texels of 8 bit R, G, B, A, rows packed, the
// pixels of a BC1 to BC3 image; a slice that is short of bytes is left transparent black
void DecodeBcLevel(Host host, uint32_t w, uint32_t h, uint32_t depth, std::vector<uint8_t>& px) {
    const pack::Format pf = PackFormat(host);
    const size_t slice = size_t(pack::RowBytes(pf, w)) * pack::Rows(pf, h), texels = size_t(w) * h * 4;
    std::vector<uint8_t> out(texels * depth), one;
    for (uint32_t z = 0; z < depth; z++)
        if (px.size() >= slice * (z + 1) && pack::ToRgba(pf, w, h, px.data() + slice * z, slice, one))
            std::memcpy(&out[texels * z], one.data(), texels);
    px.swap(out);
}

uint64_t TargetKey(uint32_t data, bool depth) { return uint64_t(data) << 1 | (depth ? 1 : 0); }

// a sized surface's console size, above the address bits (as d3d12.cpp)
constexpr int kKeyWidthShift = 34;
constexpr int kKeyHeightShift = 48;

// a surface hashed whole up to 64 KB, a bigger one as 64 evenly spaced samples of 64 bytes
uint64_t MemSig(uint32_t data, uint32_t total) {
    const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(data));
    uint64_t sig = Hash(&total, sizeof(total));
    g_perf.sigs++;
    g_perf.sig_bytes += total <= 65536 ? total : 64 * 64;
    if (total <= 65536) return Hash(p, total, sig);
    for (uint32_t i = 0; i < 64; i++) sig = Hash(p + uint64_t(total - 64) * i / 63, 64, sig);
    return sig;
}

bool VkBackend::Init(uint32_t width, uint32_t height) {
    started_ = PerfClock::now();
    guest_w_ = width;
    guest_h_ = height;
    PickScale();
    const char* why = nullptr;
    if (!OpenLibrary(&why)) return Fail(why ? why : "no Vulkan loader");
    if (!CreateInstance() || !CreateSurface() || !PickDevice() || !CreateDevice() || !CreateSwapchain() ||
        !CreateFrames() || !PickDepthFormat() || !CreateDrawResources() || !InitUi()) {
        Destroy();  // nothing left holding the window, so Direct3D 12 can take it
        return false;
    }
    QuerySamples();
    ms_asked_ = app::Get().msaa;
    samples_ = PickSamples();
    g_colour_look = std::min(app::Get().colour_look, kColourLooks - 1);
    // scanned even with [textures] replace off, so the menu can turn it on
    pack_lib_.Scan(app::TextureDir(), "dump");
    if (pack_lib_.Size()) LOGR("texture pack: %zu replacement files under %s", pack_lib_.Size(), app::TextureDir().string().c_str());
    return true;
}

bool VkBackend::CreateInstance() {
    uint32_t version = VK_API_VERSION_1_0;
    if (vkEnumerateInstanceVersion) vkEnumerateInstanceVersion(&version);
    if (version < VK_API_VERSION_1_1)
        return Fail("the Vulkan loader is " + std::to_string(VK_API_VERSION_MAJOR(version)) + "." +
                    std::to_string(VK_API_VERSION_MINOR(version)) + ", 1.1 is needed");
    api_ = version >= VK_API_VERSION_1_2 ? VK_API_VERSION_1_2 : VK_API_VERSION_1_1;
    uint32_t n = 0;
    vkEnumerateInstanceExtensionProperties(nullptr, &n, nullptr);
    std::vector<VkExtensionProperties> ext(n);
    vkEnumerateInstanceExtensionProperties(nullptr, &n, ext.data());
    ext.resize(n);
    for (const char* need : {VK_KHR_SURFACE_EXTENSION_NAME, kWindowSurfaceExtension})
        if (!HasExtension(ext, need)) return Fail(std::string("the instance has no ") + need);
    std::vector<const char*> names = {VK_KHR_SURFACE_EXTENSION_NAME, kWindowSurfaceExtension};
    VkApplicationInfo app_info{VK_STRUCTURE_TYPE_APPLICATION_INFO};
    app_info.pApplicationName = app::kGame.log;
    app_info.pEngineName = "taxbox";
    app_info.apiVersion = api_;
    VkInstanceCreateInfo ci{VK_STRUCTURE_TYPE_INSTANCE_CREATE_INFO};
    ci.pApplicationInfo = &app_info;
    // a Vulkan loader chosen with XBE_VK_LOADER shows a portability driver (MoltenVK) only to an instance that asks, where the loader offers it
    if (CustomLoader() && HasExtension(ext, VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME)) {
        names.push_back(VK_KHR_PORTABILITY_ENUMERATION_EXTENSION_NAME);
        ci.flags |= VK_INSTANCE_CREATE_ENUMERATE_PORTABILITY_BIT_KHR;
    }
    ci.enabledExtensionCount = uint32_t(names.size());
    ci.ppEnabledExtensionNames = names.data();
    VkResult r = vkCreateInstance(&ci, nullptr, &instance_);
    if (r != VK_SUCCESS) return Fail("vkCreateInstance", r);
    LoadInstance(instance_);
#ifdef _WIN32
    if (!vkCreateWin32SurfaceKHR) return Fail("the instance functions could not be loaded");
#elif defined(__ANDROID__)
    if (!vkCreateAndroidSurfaceKHR) return Fail("the instance functions could not be loaded");
#else
    if (!vkCreateMetalSurfaceEXT) return Fail("the instance functions could not be loaded");
#endif
    if (!vkEnumeratePhysicalDevices || !vkGetDeviceProcAddr)
        return Fail("the instance functions could not be loaded");
    return true;
}

bool VkBackend::CreateSurface() {
#ifdef __ANDROID__
    VkAndroidSurfaceCreateInfoKHR ai{VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR};
    ai.window = static_cast<ANativeWindow*>(app::AndroidWindow());
    if (!ai.window) return Fail("the game window has no native window");
    VkResult ar = vkCreateAndroidSurfaceKHR(instance_, &ai, nullptr, &surface_);
    if (ar != VK_SUCCESS) return Fail("vkCreateAndroidSurfaceKHR", ar);
    return true;
#elif !defined(_WIN32)
    VkMetalSurfaceCreateInfoEXT mi{VK_STRUCTURE_TYPE_METAL_SURFACE_CREATE_INFO_EXT};
    mi.pLayer = static_cast<const CAMetalLayer*>(app::MetalLayer());
    if (!mi.pLayer) return Fail("the game window has no Metal layer");
    VkResult mr = vkCreateMetalSurfaceEXT(instance_, &mi, nullptr, &surface_);
    if (mr != VK_SUCCESS) return Fail("vkCreateMetalSurfaceEXT", mr);
    return true;
#else
    VkWin32SurfaceCreateInfoKHR ci{VK_STRUCTURE_TYPE_WIN32_SURFACE_CREATE_INFO_KHR};
    ci.hinstance = ::GetModuleHandleW(nullptr);
    ci.hwnd = static_cast<HWND>(app::Window());
    if (!ci.hwnd) return Fail("there is no game window");
    VkResult r = vkCreateWin32SurfaceKHR(instance_, &ci, nullptr, &surface_);
    if (r != VK_SUCCESS) return Fail("vkCreateWin32SurfaceKHR", r);
    return true;
#endif
}

bool VkBackend::PickDevice() {
    uint32_t n = 0;
    vkEnumeratePhysicalDevices(instance_, &n, nullptr);
    std::vector<VkPhysicalDevice> list(n);
    if (n) vkEnumeratePhysicalDevices(instance_, &n, list.data());
    list.resize(n);
    if (list.empty()) return Fail("no Vulkan graphics card");
    // XBE_VK_GPU picks the card: its number in the "vulkan: GPU n" lines, or a piece of its name in any case. For testing a PC
    // with two graphics cards on the one the usual choice passes over; a card that can't run the game is still skipped.
    auto lower = [](std::string s) {
        for (char& c : s) c = char(std::tolower(static_cast<unsigned char>(c)));
        return s;
    };
    const char* want_env = std::getenv("XBE_VK_GPU");
    const std::string want = want_env ? lower(want_env) : std::string();
    const bool want_number = !want.empty() && std::all_of(want.begin(), want.end(), [](char c) { return c >= '0' && c <= '9'; });
    bool want_found = false;
    int best_score = -1;
    std::string skipped;
    for (uint32_t index = 0; index < list.size(); index++) {
        VkPhysicalDevice d = list[index];
        VkPhysicalDeviceProperties p{};
        vkGetPhysicalDeviceProperties(d, &p);
        LOGR("vulkan: GPU %u: %s (%s)", index, p.deviceName,
             p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? "dedicated"
             : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? "integrated"
             : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU            ? "CPU"
                                                                      : "other");
        auto skip = [&](const char* why) {
            LOGR("vulkan: %s skipped: %s", p.deviceName, why);
            if (skipped.empty()) skipped = std::string(p.deviceName) + ": " + why;
        };
        if (p.apiVersion < VK_API_VERSION_1_1) {
            skip("Vulkan 1.1 is needed");
            continue;
        }
        uint32_t en = 0;
        vkEnumerateDeviceExtensionProperties(d, nullptr, &en, nullptr);
        std::vector<VkExtensionProperties> ext(en);
        vkEnumerateDeviceExtensionProperties(d, nullptr, &en, ext.data());
        ext.resize(en);
        if (!HasExtension(ext, VK_KHR_SWAPCHAIN_EXTENSION_NAME)) {
            skip("no swapchain");
            continue;
        }
        uint32_t qn = 0;
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, nullptr);
        std::vector<VkQueueFamilyProperties> qf(qn);
        vkGetPhysicalDeviceQueueFamilyProperties(d, &qn, qf.data());
        int family = -1;
        for (uint32_t i = 0; i < qn && family < 0; i++) {
            VkBool32 present = VK_FALSE;
            vkGetPhysicalDeviceSurfaceSupportKHR(d, i, surface_, &present);
            if ((qf[i].queueFlags & VK_QUEUE_GRAPHICS_BIT) && present) family = int(i);
        }
        if (family < 0) {
            skip("no queue that draws and presents to the game window");
            continue;
        }
        int score = p.deviceType == VK_PHYSICAL_DEVICE_TYPE_DISCRETE_GPU     ? 3
                    : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_INTEGRATED_GPU ? 2
                    : p.deviceType == VK_PHYSICAL_DEVICE_TYPE_CPU            ? 0
                                                                              : 1;
        if (!want.empty() && (want_number ? want == std::to_string(index) : lower(p.deviceName).find(want) != std::string::npos)) {
            score = 10;  // above every type, so the first card that matches wins
            want_found = true;
        }
        if (score > best_score) {
            best_score = score;
            gpu_ = d;
            family_ = uint32_t(family);
        }
    }
    if (!gpu_) return Fail(skipped.empty() ? std::string("no usable graphics card") : skipped);
    if (!want.empty())
        LOGR("vulkan: XBE_VK_GPU=%s %s", want_env,
             want_found ? "chose the card" : "matched no card that can run the game, so the usual choice instead");
    VkPhysicalDeviceProperties p{};
    vkGetPhysicalDeviceProperties(gpu_, &p);
    LOGR("vulkan: %s, Vulkan %u.%u.%u, driver %08X", p.deviceName, VK_API_VERSION_MAJOR(p.apiVersion),
         VK_API_VERSION_MINOR(p.apiVersion), VK_API_VERSION_PATCH(p.apiVersion), p.driverVersion);
    return true;
}

bool VkBackend::CreateDevice() {
    VkPhysicalDeviceProperties p{};
    vkGetPhysicalDeviceProperties(gpu_, &p);
    uint32_t en = 0;
    vkEnumerateDeviceExtensionProperties(gpu_, nullptr, &en, nullptr);
    std::vector<VkExtensionProperties> ext(en);
    vkEnumerateDeviceExtensionProperties(gpu_, nullptr, &en, ext.data());
    ext.resize(en);

    // what the card has: timeline semaphores (1.2 core) and dynamic rendering (1.3 core or the KHR extension). The version that counts is
    // the lower of the card's and the instance's; a 1.1 one has no VkPhysicalDeviceVulkan12Features (invalid to chain before 1.2), and its
    // KHR extensions' dependencies that 1.2 made core are asked for by name
    const bool v12 = std::min(p.apiVersion, api_) >= VK_API_VERSION_1_2;
    VkPhysicalDeviceDynamicRenderingFeatures dr_have{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
    VkPhysicalDeviceVulkan12Features v12_have{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    bool dr_ext = HasExtension(ext, VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    bool dr_core = p.apiVersion >= VK_API_VERSION_1_3;
    // anti-aliasing resolves the twin's depth and stencil as the end of a rendering (core in 1.2; asked for by name where it is listed too,
    // with the renderpass2 it needs on a 1.1 device). Dynamic rendering needs it
    const bool dsr_ext = HasExtension(ext, VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME) &&
                         (v12 || HasExtension(ext, VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME));
    VkPhysicalDeviceFeatures2 have{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    if (v12) {
        v12_have.pNext = (dr_ext || dr_core) ? &dr_have : nullptr;
        have.pNext = &v12_have;
    } else {
        have.pNext = dr_ext ? &dr_have : nullptr;
    }
    if (vkGetPhysicalDeviceFeatures2) vkGetPhysicalDeviceFeatures2(gpu_, &have);
    // a 1.3 device on our 1.2 instance: the extension is the safe way to ask for it
    dynamic_rendering_ = dr_ext && dr_have.dynamicRendering && (v12 || dsr_ext);
    // XBE_VK_RENDER_PASSES=1: render passes and framebuffers on any card, to test that path where dynamic rendering exists
    const char* force_passes = std::getenv("XBE_VK_RENDER_PASSES");
    const bool forced_passes = force_passes && std::strcmp(force_passes, "1") == 0;
    if (forced_passes) dynamic_rendering_ = false;
    timeline_ = v12 && v12_have.timelineSemaphore;

    VkPhysicalDeviceDynamicRenderingFeatures dr_on{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DYNAMIC_RENDERING_FEATURES};
    dr_on.dynamicRendering = VK_TRUE;
    VkPhysicalDeviceVulkan12Features v12_on{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES};
    v12_on.timelineSemaphore = timeline_ ? VK_TRUE : VK_FALSE;
    v12_on.pNext = dynamic_rendering_ ? &dr_on : nullptr;
    VkPhysicalDeviceFeatures2 on{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_FEATURES_2};
    on.pNext = v12 ? static_cast<void*>(&v12_on) : dynamic_rendering_ ? static_cast<void*>(&dr_on) : nullptr;
    anisotropy_ = have.features.samplerAnisotropy;
    fill_lines_ = have.features.fillModeNonSolid;
    // DXT textures: held as BC1 to BC3 when the card samples and copies into all three (and has textureCompressionBC), else decoded to RGBA8
    // on the CPU when uploaded. XBE_VK_DECODE_BC=1 decodes on any card, to test that path where BC exists
    {
        const char* force = std::getenv("XBE_VK_DECODE_BC");
        constexpr VkFormatFeatureFlags need = VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT | VK_FORMAT_FEATURE_SAMPLED_IMAGE_FILTER_LINEAR_BIT |
                                              VK_FORMAT_FEATURE_TRANSFER_DST_BIT;
        const struct { VkFormat format; const char* name; } bc[3] = {{VK_FORMAT_BC1_RGBA_UNORM_BLOCK, "BC1_RGBA_UNORM"},
                                                                     {VK_FORMAT_BC2_UNORM_BLOCK, "BC2_UNORM"},
                                                                     {VK_FORMAT_BC3_UNORM_BLOCK, "BC3_UNORM"}};
        std::string why;
        if (force && std::strcmp(force, "1") == 0) why = "XBE_VK_DECODE_BC=1";
        else if (!have.features.textureCompressionBC) why = "textureCompressionBC is off";
        for (const auto& f : bc) {
            VkFormatProperties fp{};
            vkGetPhysicalDeviceFormatProperties(gpu_, f.format, &fp);
            if ((fp.optimalTilingFeatures & need) != need && why.empty()) why = std::string(f.name) + " can't be sampled or copied into";
        }
        decode_bc_ = !why.empty();
        LOGI("vulkan: DXT textures %s", decode_bc_ ? ("are decoded to RGBA8 on the CPU (" + why + ")").c_str() : "are uploaded as BC1, BC2 and BC3");
    }
    on.features.samplerAnisotropy = have.features.samplerAnisotropy;
    on.features.fillModeNonSolid = have.features.fillModeNonSolid;
    on.features.textureCompressionBC = have.features.textureCompressionBC;
    on.features.largePoints = have.features.largePoints;
    point_max_ = have.features.largePoints ? p.limits.pointSizeRange[1] : 1.0f;
    ubo_align_ = std::max<VkDeviceSize>(p.limits.minUniformBufferOffsetAlignment, 16);
    // the draws' two constant buffers are dynamic uniform buffers; the specification guarantees 8 a set
    LOGR("vulkan: dynamic uniform buffers a set %u (2 used), offset alignment %llu, draw reuse %s, constants kept in the ring %s",
         p.limits.maxDescriptorSetUniformBuffersDynamic, (unsigned long long)ubo_align_,
         reuse_ ? "on" : "off (XBE_VK_NO_REUSE)", reuse_consts_ ? "on" : "off");
    if (p.limits.maxDescriptorSetUniformBuffersDynamic < 2) return Fail("the card has fewer than 2 dynamic uniform buffers a set");

    std::vector<const char*> names = {VK_KHR_SWAPCHAIN_EXTENSION_NAME};
    if (dynamic_rendering_) names.push_back(VK_KHR_DYNAMIC_RENDERING_EXTENSION_NAME);
    if (dsr_ext) {
        if (!v12) names.push_back(VK_KHR_CREATE_RENDERPASS_2_EXTENSION_NAME);
        names.push_back(VK_KHR_DEPTH_STENCIL_RESOLVE_EXTENSION_NAME);
    }
    // a device that lacks parts of Vulkan (MoltenVK) says so with this, and must then have it turned on
    if (HasExtension(ext, "VK_KHR_portability_subset")) names.push_back("VK_KHR_portability_subset");

    float priority = 1.0f;
    VkDeviceQueueCreateInfo qi{VK_STRUCTURE_TYPE_DEVICE_QUEUE_CREATE_INFO};
    qi.queueFamilyIndex = family_;
    qi.queueCount = 1;
    qi.pQueuePriorities = &priority;
    VkDeviceCreateInfo ci{VK_STRUCTURE_TYPE_DEVICE_CREATE_INFO};
    ci.pNext = vkGetPhysicalDeviceFeatures2 ? &on : nullptr;
    ci.queueCreateInfoCount = 1;
    ci.pQueueCreateInfos = &qi;
    ci.enabledExtensionCount = uint32_t(names.size());
    ci.ppEnabledExtensionNames = names.data();
    VkResult r = vkCreateDevice(gpu_, &ci, nullptr, &device_);
    if (r != VK_SUCCESS) return Fail("vkCreateDevice", r);
    LoadDevice(device_);
    if (!vkCreateSwapchainKHR || !vkQueueSubmit || !vkCmdClearColorImage || !vkCmdPipelineBarrier)
        return Fail("the device functions could not be loaded");
    vkGetDeviceQueue(device_, family_, 0, &queue_);
    LOGR("vulkan: dynamic rendering %s, timeline semaphores %s", dynamic_rendering_ ? "on" : forced_passes ? "off (render passes, XBE_VK_RENDER_PASSES)" : "off (render passes)",
         timeline_ ? "on" : "off");
    return true;
}

bool VkBackend::CreateSwapchain() {
    VkSurfaceCapabilitiesKHR caps{};
    VkResult r = vkGetPhysicalDeviceSurfaceCapabilitiesKHR(gpu_, surface_, &caps);
    if (r != VK_SUCCESS) return Fail("vkGetPhysicalDeviceSurfaceCapabilitiesKHR", r);
    VkExtent2D ext = caps.currentExtent;
#ifdef __ANDROID__
    // what the panel's compositor wants: the picture is drawn upright (preTransform below is identity when the surface allows it), so a panel
    // turned from the landscape the app is locked to is rotated by the compositor, which says so on every present with VK_SUBOPTIMAL_KHR
    static bool surface_logged = false;
    if (!std::exchange(surface_logged, true))
        LOGR("vulkan: surface currentTransform 0x%x supportedTransforms 0x%x currentExtent %ux%u (min %ux%u, max %ux%u)", unsigned(caps.currentTransform),
             unsigned(caps.supportedTransforms), caps.currentExtent.width, caps.currentExtent.height, caps.minImageExtent.width,
             caps.minImageExtent.height, caps.maxImageExtent.width, caps.maxImageExtent.height);
#endif
    if (ext.width == 0xFFFFFFFFu) {
#ifdef _WIN32
        RECT rc{};
        ::GetClientRect(static_cast<HWND>(app::Window()), &rc);
        ext = {uint32_t(std::max<LONG>(rc.right - rc.left, 1)), uint32_t(std::max<LONG>(rc.bottom - rc.top, 1))};
#else
        app::Mode out = app::Output();
        ext = {std::max(out.width, 1u), std::max(out.height, 1u)};
#endif
        ext.width = std::clamp(ext.width, caps.minImageExtent.width, caps.maxImageExtent.width);
        ext.height = std::clamp(ext.height, caps.minImageExtent.height, caps.maxImageExtent.height);
    }
    if (ext.width == 0 || ext.height == 0) {  // minimised: none until the next Present finds a size
        DestroySwapchain();
        extent_ = ext;
        return true;
    }
    if (!(caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_DST_BIT))
        return Fail("the swapchain images can't be cleared (no transfer destination use)");

    if (swap_fmt_ == VK_FORMAT_UNDEFINED) {
        uint32_t n = 0;
        vkGetPhysicalDeviceSurfaceFormatsKHR(gpu_, surface_, &n, nullptr);
        std::vector<VkSurfaceFormatKHR> fmts(n);
        if (n) vkGetPhysicalDeviceSurfaceFormatsKHR(gpu_, surface_, &n, fmts.data());
        fmts.resize(n);
        if (fmts.empty()) return Fail("the window has no surface formats");
        swap_fmt_ = fmts[0].format;
        for (const VkSurfaceFormatKHR& f : fmts)
            if ((f.format == VK_FORMAT_B8G8R8A8_UNORM || f.format == VK_FORMAT_R8G8B8A8_UNORM) &&
                f.colorSpace == VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
                swap_fmt_ = f.format;
                break;
            }
    }

    vsync_ = app::Get().vsync;
    VkPresentModeKHR mode = VK_PRESENT_MODE_FIFO_KHR;  // always there
    if (!vsync_) {
        uint32_t n = 0;
        vkGetPhysicalDeviceSurfacePresentModesKHR(gpu_, surface_, &n, nullptr);
        std::vector<VkPresentModeKHR> modes(n);
        if (n) vkGetPhysicalDeviceSurfacePresentModesKHR(gpu_, surface_, &n, modes.data());
        modes.resize(n);
        if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_IMMEDIATE_KHR) != modes.end())
            mode = VK_PRESENT_MODE_IMMEDIATE_KHR;
        else if (std::find(modes.begin(), modes.end(), VK_PRESENT_MODE_MAILBOX_KHR) != modes.end())
            mode = VK_PRESENT_MODE_MAILBOX_KHR;
    }

    uint32_t count = std::max(caps.minImageCount + 1, 3u);
    if (caps.maxImageCount) count = std::min(count, caps.maxImageCount);
    VkSwapchainKHR old = swap_;
    VkSwapchainCreateInfoKHR ci{VK_STRUCTURE_TYPE_SWAPCHAIN_CREATE_INFO_KHR};
    ci.surface = surface_;
    ci.minImageCount = count;
    ci.imageFormat = swap_fmt_;
    ci.imageColorSpace = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    ci.imageExtent = ext;
    ci.imageArrayLayers = 1;
    ci.imageUsage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    can_shoot_ = caps.supportedUsageFlags & VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    if (can_shoot_) ci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT;  // screenshots
    ci.imageSharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.preTransform = (caps.supportedTransforms & VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR)
                          ? VK_SURFACE_TRANSFORM_IDENTITY_BIT_KHR
                          : caps.currentTransform;
    ci.compositeAlpha = VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR;
    if (!(caps.supportedCompositeAlpha & VK_COMPOSITE_ALPHA_OPAQUE_BIT_KHR))
        for (VkCompositeAlphaFlagBitsKHR a : {VK_COMPOSITE_ALPHA_INHERIT_BIT_KHR, VK_COMPOSITE_ALPHA_PRE_MULTIPLIED_BIT_KHR,
                                              VK_COMPOSITE_ALPHA_POST_MULTIPLIED_BIT_KHR})
            if (caps.supportedCompositeAlpha & a) {
                ci.compositeAlpha = a;
                break;
            }
    ci.presentMode = mode;
    ci.clipped = VK_TRUE;
    ci.oldSwapchain = old;
    VkSwapchainKHR made = VK_NULL_HANDLE;
    r = vkCreateSwapchainKHR(device_, &ci, nullptr, &made);
    DestroySwapchain();  // the old one (retired by oldSwapchain either way) and its per-image semaphores
    if (r != VK_SUCCESS) return Fail("vkCreateSwapchainKHR", r);
    swap_ = made;
    extent_ = ext;
#if !defined(_WIN32) && !defined(__ANDROID__)
    app::KeepScreenHeadroom();  // again for each swapchain: MoltenVK sets the layer up for its colours
#endif

    uint32_t n = 0;
    vkGetSwapchainImagesKHR(device_, swap_, &n, nullptr);
    images_.resize(n);
    vkGetSwapchainImagesKHR(device_, swap_, &n, images_.data());
    images_.resize(n);
    rendered_.assign(n, VK_NULL_HANDLE);
    image_views_.assign(n, VK_NULL_HANDLE);
    for (uint32_t i = 0; i < n; i++) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = images_[i];
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = swap_fmt_;
        vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        r = vkCreateImageView(device_, &vi, nullptr, &image_views_[i]);
        if (r != VK_SUCCESS) return Fail("vkCreateImageView (swapchain)", r);
    }
#ifdef VK_HAS_UI
    if (ui_) ImGui_ImplVulkan_SetMinImageCount(std::max(caps.minImageCount, 2u));
#endif
    VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
    for (VkSemaphore& s : rendered_) {
        r = vkCreateSemaphore(device_, &si, nullptr, &s);
        if (r != VK_SUCCESS) return Fail("vkCreateSemaphore", r);
    }
    LOGI("vulkan: swapchain %ux%u, %u images, %s", ext.width, ext.height, n,
         mode == VK_PRESENT_MODE_FIFO_KHR ? "v-sync" : mode == VK_PRESENT_MODE_MAILBOX_KHR ? "mailbox" : "immediate");
    return true;
}

// the swapchain and its semaphores; the device must be idle
void VkBackend::DestroySwapchain() {
    for (VkSemaphore s : rendered_)
        if (s) vkDestroySemaphore(device_, s, nullptr);
    rendered_.clear();
    for (VkImageView v : image_views_)
        if (v) {
            ForgetFramebuffers(v);
            vkDestroyImageView(device_, v, nullptr);
        }
    image_views_.clear();
    images_.clear();
    if (swap_) vkDestroySwapchainKHR(device_, swap_, nullptr);
    swap_ = VK_NULL_HANDLE;
}

bool VkBackend::CreateFrames() {
    for (Frame& f : frames_) {
        VkCommandPoolCreateInfo pi{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        pi.flags = VK_COMMAND_POOL_CREATE_TRANSIENT_BIT;
        pi.queueFamilyIndex = family_;
        VkResult r = vkCreateCommandPool(device_, &pi, nullptr, &f.pool);
        if (r != VK_SUCCESS) return Fail("vkCreateCommandPool", r);
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = f.pool;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        r = vkAllocateCommandBuffers(device_, &ai, &f.cmd);
        if (r != VK_SUCCESS) return Fail("vkAllocateCommandBuffers", r);
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        fi.flags = VK_FENCE_CREATE_SIGNALED_BIT;
        r = vkCreateFence(device_, &fi, nullptr, &f.done);
        if (r != VK_SUCCESS) return Fail("vkCreateFence", r);
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        r = vkCreateSemaphore(device_, &si, nullptr, &f.acquired);
        if (r != VK_SUCCESS) return Fail("vkCreateSemaphore", r);
    }
    return true;
}

void VkBackend::Destroy() {
    if (device_) {
        vkDeviceWaitIdle(device_);
        {
            std::lock_guard lock(g_pipe_lock);
            if (g_pipe_owner == this) {
                SavePipelineCache("exit");
                g_pipe_owner = nullptr;
            }
            pipe_file_ = false;
        }
#ifdef VK_HAS_UI
        if (ui_) ImGui_ImplVulkan_Shutdown();
        app::g_ui_picture = nullptr;
#endif
        for (auto& [file, picture] : ui_pictures_) DestroyImage(picture.image);  // their sets go with the pool
        ui_pictures_.clear();
        ui_ = false;
        if (ui_pool_) vkDestroyDescriptorPool(device_, ui_pool_, nullptr);
        ui_pool_ = VK_NULL_HANDLE;
        for (Frame& f : frames_) {
            if (f.acquired) vkDestroySemaphore(device_, f.acquired, nullptr);
            if (f.done) vkDestroyFence(device_, f.done, nullptr);
            if (f.pool) vkDestroyCommandPool(device_, f.pool, nullptr);  // frees its command buffer
            f.acquired = VK_NULL_HANDLE;
            f.done = VK_NULL_HANDLE;
            f.pool = VK_NULL_HANDLE;
            f.cmd = VK_NULL_HANDLE;
        }
        for (auto& [key, m] : modules_)
            if (m) vkDestroyShaderModule(device_, m, nullptr);
        modules_.clear();
        for (auto& [key, pl] : pipelines_)
            if (pl) vkDestroyPipeline(device_, pl, nullptr);
        pipelines_.clear();
        for (auto& [key, sm] : samplers_) vkDestroySampler(device_, sm, nullptr);
        samplers_.clear();
        for (auto& [key, tx] : textures_) DestroyImage(tx.img);
        textures_.clear();
        for (auto& [key, im] : pack_cache_) DestroyImage(im);
        pack_cache_.clear();
        for (Image* im : {&shown_, &smaa_area_, &smaa_search_, &smaa_edges_, &smaa_weights_, &smaa_out_, &ao_a_, &ao_b_, &soft_a_, &soft_b_}) DestroyImage(*im);
        if (point_sampler_) vkDestroySampler(device_, point_sampler_, nullptr);
        point_sampler_ = VK_NULL_HANDLE;
        for (Image& im : dummy_) DestroyImage(im);
        DestroyImage(lut_);
        if (screen_sampler_) vkDestroySampler(device_, screen_sampler_, nullptr);
        screen_sampler_ = VK_NULL_HANDLE;
        DestroyImage(scratch_);
        if (readback_) vkDestroyBuffer(device_, readback_, nullptr);
        if (readback_mem_) vkFreeMemory(device_, readback_mem_, nullptr);
        readback_ = VK_NULL_HANDLE;
        readback_mem_ = VK_NULL_HANDLE;
        readback_cpu_ = nullptr;
        readback_size_ = 0;
        if (plain_sampler_) vkDestroySampler(device_, plain_sampler_, nullptr);
        if (compare_sampler_) vkDestroySampler(device_, compare_sampler_, nullptr);
        plain_sampler_ = compare_sampler_ = VK_NULL_HANDLE;
        if (pipe_cache_) vkDestroyPipelineCache(device_, pipe_cache_, nullptr);
        if (pipe_layout_) vkDestroyPipelineLayout(device_, pipe_layout_, nullptr);
        if (draw_pipe_layout_) vkDestroyPipelineLayout(device_, draw_pipe_layout_, nullptr);
        draw_pipe_layout_ = VK_NULL_HANDLE;
        for (auto& row : clear_pipes_)
            for (VkPipeline& cp : row) {
                if (cp) vkDestroyPipeline(device_, cp, nullptr);
                cp = VK_NULL_HANDLE;
            }
        if (clear_layout_) vkDestroyPipelineLayout(device_, clear_layout_, nullptr);
        clear_layout_ = VK_NULL_HANDLE;
        if (set_layout_) vkDestroyDescriptorSetLayout(device_, set_layout_, nullptr);
        if (draw_set_layout_) vkDestroyDescriptorSetLayout(device_, draw_set_layout_, nullptr);
        draw_set_layout_ = VK_NULL_HANDLE;
        pipe_cache_ = VK_NULL_HANDLE;
        pipe_layout_ = VK_NULL_HANDLE;
        set_layout_ = VK_NULL_HANDLE;
        for (Frame& f : frames_) {
            for (Image& im : f.garbage) DestroyImage(im);
            f.garbage.clear();
            if (f.sets) vkDestroyDescriptorPool(device_, f.sets, nullptr);
            for (uint32_t i = 0; i < kUploadRings; i++) DestroyRing(f, i);
            f.sets = VK_NULL_HANDLE;
            f.upload = VK_NULL_HANDLE;
            f.upload_cpu = nullptr;
            f.ring = 0;
        }
        for (auto& [key, t] : targets_) DestroyTarget(t);
        targets_.clear();
        render_rt_ = render_ds_ = nullptr;
        rendering_ = recording_ = false;
        DestroySwapchain();
        for (auto& [key, fb] : framebuffers_) vkDestroyFramebuffer(device_, fb, nullptr);
        framebuffers_.clear();
        for (auto& [key, rp] : render_passes_) vkDestroyRenderPass(device_, rp, nullptr);
        render_passes_.clear();
        pass_formats_.clear();
        vkDestroyDevice(device_, nullptr);
        device_ = VK_NULL_HANDLE;
    }
    if (surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
    surface_ = VK_NULL_HANDLE;
    if (instance_) vkDestroyInstance(instance_, nullptr);
    instance_ = VK_NULL_HANDLE;
    gpu_ = VK_NULL_HANDLE;
}

// D24S8 as the console's depth buffer; AMD cards lack it as an attachment, D32S8 then
bool VkBackend::PickDepthFormat() {
    vkGetPhysicalDeviceMemoryProperties(gpu_, &mem_props_);
    for (VkFormat f : {VK_FORMAT_D24_UNORM_S8_UINT, VK_FORMAT_D32_SFLOAT_S8_UINT}) {
        VkFormatProperties fp{};
        vkGetPhysicalDeviceFormatProperties(gpu_, f, &fp);
        if (fp.optimalTilingFeatures & VK_FORMAT_FEATURE_DEPTH_STENCIL_ATTACHMENT_BIT) {
            depth_fmt_ = f;
            LOGI("vulkan: depth buffers %s", f == VK_FORMAT_D24_UNORM_S8_UINT ? "D24S8" : "D32S8");
            return true;
        }
    }
    return Fail("no depth and stencil format the card can draw into");
}

bool VkBackend::FindMemory(uint32_t bits, VkMemoryPropertyFlags want, uint32_t& index) const {
    for (uint32_t i = 0; i < mem_props_.memoryTypeCount; i++)
        if ((bits & (1u << i)) && (mem_props_.memoryTypes[i].propertyFlags & want) == want) {
            index = i;
            return true;
        }
    return false;
}

void VkBackend::DestroyTarget(Target& t) {
    ForgetFramebuffers(t.view);
    if (t.sample_view) vkDestroyImageView(device_, t.sample_view, nullptr);
    DestroyImage(t.fb);
    DestroyImage(t.ms);
    if (t.view) vkDestroyImageView(device_, t.view, nullptr);
    if (t.image) vkDestroyImage(device_, t.image, nullptr);
    if (t.memory) vkFreeMemory(device_, t.memory, nullptr);
    t = Target{};
}

// A depth surface that is not the screen's size is a target of its own at each size, as in d3d12.cpp: Sudeki lays four 512 x 512 shadow
// maps on the memory of its 1024 x 1024 one, so the first of them has the big map's address. So is a colour surface with no memory: those
// shadow passes bind one (data 0, colour writes off) at the size of the depth map in use. Under one key the sizes took turns, each change
// a wait for the GPU and a new image, four times a frame in the scenes that use both maps.
uint64_t VkBackend::SizedTargetKey(uint32_t data, bool depth, uint32_t gw, uint32_t gh) const {
    uint64_t key = TargetKey(data, depth);
    bool sized = depth ? (gw != guest_w_ || gh != guest_h_) : data == mem::VirtualFromPhysical(0);
    if (!sized) return key;
    return key | uint64_t(gw) << kKeyWidthShift | uint64_t(gh) << kKeyHeightShift;
}

VkBackend::Target* VkBackend::FindTarget(const Surface& s, bool depth) {
    if (!s.header) return nullptr;
    uint32_t gw, gh;
    SurfaceSize(s, gw, gh);
    auto it = targets_.find(SizedTargetKey(mem::VirtualFromPhysical(s.data), depth, gw, gh));
    if (it == targets_.end() || it->second.gw != gw || it->second.gh != gh) return nullptr;
    return &it->second;
}

// the surface's target, made again when its size changed; new targets start cleared (black, depth 1)
VkBackend::Target* VkBackend::EnsureTarget(const Surface& s, bool depth) {
    if (!s.header || lost_) return nullptr;
    uint32_t gw, gh;
    SurfaceSize(s, gw, gh);
    uint64_t key = SizedTargetKey(mem::VirtualFromPhysical(s.data), depth, gw, gh);
    auto it = targets_.find(key);
    if (it != targets_.end()) {
        if (it->second.gw == gw && it->second.gh == gh) return &it->second;
        // the GPU may still read the old one: finish what is recorded first
        LOG_FIRST(16, "vulkan: %s target %08X made again: %ux%u, was %ux%u", depth ? "depth" : "colour", mem::VirtualFromPhysical(s.data),
                  gw, gh, it->second.gw, it->second.gh);
        Submit(true);
        DestroyTarget(it->second);
        targets_.erase(it);
    }
    PerfScope perf_create{g_perf.create};
    g_perf.targets++;
    g_perf.img_creates++;
    g_perf.mem_allocs++;
    Target t;
    t.depth = depth;
    t.gw = gw;
    t.gh = gh;
    t.w = std::max(1u, uint32_t(std::lround(float(gw) * scale_ * xmul_)));
    t.h = std::max(1u, uint32_t(std::lround(float(gh) * scale_)));
    t.data = mem::VirtualFromPhysical(s.data);
    t.bytes = depth ? gw * gh * 4 : GuestPitch(gw) * gh;
    t.epoch = DirtyEpoch(t.data);
    t.sig = MemSig(t.data, t.bytes);
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = depth ? depth_fmt_ : kColorFormat;
    ci.extent = {t.w, t.h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT |
               (depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT);
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    VkResult r = vkCreateImage(device_, &ci, nullptr, &t.image);
    if (r != VK_SUCCESS) {
        LOG_FIRST(4, "vulkan: a %ux%u target could not be made (%s)", gw, gh, ResultName(r));
        return nullptr;
    }
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, t.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    if (!FindMemory(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, ai.memoryTypeIndex) &&
        !FindMemory(req.memoryTypeBits, 0, ai.memoryTypeIndex)) {
        DestroyTarget(t);
        return nullptr;
    }
    r = vkAllocateMemory(device_, &ai, nullptr, &t.memory);
    if (r == VK_SUCCESS) r = vkBindImageMemory(device_, t.image, t.memory, 0);
    if (r == VK_SUCCESS) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = t.image;
        vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
        vi.format = ci.format;
        vi.subresourceRange = {VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT
                                                        : VK_IMAGE_ASPECT_COLOR_BIT),
                               0, 1, 0, 1};
        r = vkCreateImageView(device_, &vi, nullptr, &t.view);
        if (r == VK_SUCCESS && depth) {
            vi.subresourceRange.aspectMask = VK_IMAGE_ASPECT_DEPTH_BIT;
            r = vkCreateImageView(device_, &vi, nullptr, &t.sample_view);
        }
    }
    if (r != VK_SUCCESS) {
        LOG_FIRST(4, "vulkan: a %ux%u target's memory could not be set up (%s)", gw, gh, ResultName(r));
        DestroyTarget(t);
        return nullptr;
    }
    // cleared as D3D12 clears its new targets
    VkCommandBuffer cb = Cmd();
    if (!cb) {
        DestroyTarget(t);
        return nullptr;
    }
    EndRendering();
    ToLayout(t.image, depth, t.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    Recorded();
    g_perf.copies++;
    if (depth) {
        VkClearDepthStencilValue v{1.0f, 0};
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT, 0, 1, 0, 1};
        vkCmdClearDepthStencilImage(cb, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &v, 1, &range);
    } else {
        VkClearColorValue v{};
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        vkCmdClearColorImage(cb, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &v, 1, &range);
    }
    // a twin, cleared the same (a target the twin could not be made for goes on without it, and the count is lowered at the next check)
    if (WantMs(t) && !MakeMs(t)) {
        // the next count down is tried, from the next check on (ScaleChanged makes the targets again); this one goes on without a twin
        const uint32_t lower = samples_ >= 8 ? 4 : samples_ >= 4 ? 2 : 1;
        LOGR("vulkan: anti-aliasing %ux: a %ux%u target's twin could not be made (card memory or limits): %s", samples_, t.w, t.h,
             lower >= 2 ? "trying the next count down" : "anti-aliasing goes off");
        ms_cap_ = lower;
    }
    LOG_FIRST(16, "vulkan: %s target %08X %ux%u, drawn at %ux%u%s", depth ? "depth" : "colour", mem::VirtualFromPhysical(s.data),
              gw, gh, t.w, t.h, t.ms.image ? ", with a twin for anti-aliasing" : "");
    return &(targets_[key] = t);
}

// the frame's command buffer, begun on first use (after the GPU finished the last use of this frame slot)
VkCommandBuffer VkBackend::Cmd() {
    if (lost_ || !device_) return VK_NULL_HANDLE;
    Frame& f = frames_[frame_];
    if (recording_) return f.cmd;
    // the slot turnover, once a frame: waiting for the GPU to finish this slot's last frame is Direct3D 12's wait (in
    // present there); it and the resets are counted there and left out of the scope they fell in
    auto perf_wait = PerfClock::now();
    VkResult r = vkWaitForFences(device_, 1, &f.done, VK_TRUE, UINT64_MAX);
    double waited = PerfMs(perf_wait);
    g_perf.wait += waited;
    g_perf.present += waited;
    g_perf.nested += waited;
    g_perf.fence_waits++;
    if (r == VK_ERROR_DEVICE_LOST) {
        lost_ = true;
        app::Fail(app::kExitGpuLost, L"The graphics driver stopped responding (Vulkan device lost).");
        return VK_NULL_HANDLE;
    }
    auto perf_reset = PerfClock::now();
    vkResetCommandPool(device_, f.pool, 0);
    // the slot's last use is done: its ring, descriptor sets and retired images are free again
    f.used = 0;
    if (f.sets) vkResetDescriptorPool(device_, f.sets, 0);
    // back to the first ring. A second one that this slot has not needed for a while is given back (nothing reads it now: the GPU is
    // done with the slot and the sets that named it went with the pool)
    if (f.ring) {
        f.ring_idle = 0;
    } else if (f.rings[1] && ++f.ring_idle > kRingIdleFrames) {
        DestroyRing(f, 1);
        LOGR("vulkan: the second upload ring of a frame slot given back (not needed for %u frames)", kRingIdleFrames);
    }
    f.ring = 0;
    f.upload = f.rings[0];
    f.upload_cpu = f.ring_cpu[0];
    for (Image& im : f.garbage) DestroyImage(im);
    f.garbage.clear();
    double reset = PerfMs(perf_reset);
    g_perf.reset += reset;
    g_perf.present += reset;
    g_perf.nested += reset;
    VkCommandBufferBeginInfo bi{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
    bi.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
    vkBeginCommandBuffer(f.cmd, &bi);
    recording_ = true;
    // a new command buffer: the ring and the pool start over, so the sets and the constants of the frame are gone, and nothing is bound
    rec_++;
    bound_pipe_ = VK_NULL_HANDLE;
    f.set_cache.Clear();
    vsc_cache_.Forget();
    dc_cache_.Forget();
    Recorded();
    return f.cmd;
}

// what is recorded goes to the GPU without a present; wait: until it is done (a lock that reads results)
void VkBackend::Submit(bool wait) {
    if (!recording_ || lost_) return;
    EndRendering();
    Recorded();
    Frame& f = frames_[frame_];
    vkEndCommandBuffer(f.cmd);
    recording_ = false;
    // the buffer is over: until the next one begins (Cmd) its ring and pool are not to be taken from, though they are not reset yet
    f.set_cache.Clear();
    vsc_cache_.Forget();
    dc_cache_.Forget();
    vkResetFences(device_, 1, &f.done);
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.commandBufferCount = 1;
    si.pCommandBuffers = &f.cmd;
    auto perf_submit = PerfClock::now();
    VkResult r = vkQueueSubmit(queue_, 1, &si, f.done);
    g_perf.submit += PerfMs(perf_submit);
    g_perf.submits++;
    if (r != VK_SUCCESS) {
        lost_ = true;  // the fence was reset and never submitted: waiting on it would never end
        if (r == VK_ERROR_DEVICE_LOST)
            app::Fail(app::kExitGpuLost, L"The graphics driver stopped responding (Vulkan device lost).");
        LOG_FIRST(4, "vulkan: vkQueueSubmit failed (%s)", ResultName(r));
        return;
    }
    if (wait) {
        PerfScope perf_submit_wait{g_perf.submit_wait};
        g_perf.submit_waits++;
        vkWaitForFences(device_, 1, &f.done, VK_TRUE, UINT64_MAX);
    } else {
        frame_ = (frame_ + 1) % kFrames;
    }
}

void VkBackend::Flush() { Submit(true); }

// a rewind put the guest's memory back: what was made from it, textures by address and targets by address, is made again on
// the next draw (as ScaleChanged does for the targets)
void VkBackend::ResetResources() {
    if (!device_ || lost_) return;
    Submit(true);
    Recorded();
    vkDeviceWaitIdle(device_);
    render_rt_ = render_ds_ = nullptr;
    for (auto& [key, t] : targets_) DestroyTarget(t);
    targets_.clear();
    for (auto& [key, tx] : textures_) DestroyImage(tx.img);
    textures_.clear();
}

// a full barrier between any earlier use and the next: simple and always right; finer stages come with profiling
void VkBackend::ToLayout(VkImage image, bool depth, VkImageLayout& cur, VkImageLayout want) {
    if (cur == want) {
        // a transfer layout is asked for before a copy, blit or clear, which no render pass or dynamic rendering may hold: the caller's
        // next command is one even when the image is already in it (the rendering of another target may be open)
        if (want == VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL || want == VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL) EndRendering();
        return;
    }
    EndRendering();  // no barriers inside a rendering
    VkCommandBuffer cb = Cmd();
    if (!cb) return;
    auto perf_barrier = DrawClock::now();
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = cur;
    b.newLayout = want;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = {VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT
                                                   : VK_IMAGE_ASPECT_COLOR_BIT),
                          0, 1, 0, 1};
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &b);
    Recorded();
    cur = want;
    g_perf.barriers++;
    g_perf.v_barrier += PerfMs(perf_barrier);
}

bool VkBackend::BeginRendering(Target* rt, Target* ds) {
    if (!CanBeginPass()) return false;
    if (rt && ds && (rt->w != ds->w || rt->h != ds->h)) ds = nullptr;
    if (!rt && !ds) return false;
    if (rendering_ && rt == render_rt_ && ds == render_ds_) return true;
    EndRendering();
    VkCommandBuffer cb = Cmd();
    if (!cb) return false;
    // anti-aliasing: the draw goes to the twins when every target has one, else to the plain images (a pair with only one twin is a twin that
    // could not be made); each is made as new as the image drawn into first
    const bool ms = UseMs(rt, ds);
    for (Target* t : {rt, ds}) {
        if (!t) continue;
        if (ms) ReadyMs(*t);
        else ReadyRes(*t);
    }
    if (rt) ToLayout(ms ? rt->ms.image : rt->image, false, ms ? rt->ms.layout : rt->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (ds) ToLayout(ms ? ds->ms.image : ds->image, true, ms ? ds->ms.layout : ds->layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    Target* size = rt ? rt : ds;
    if (dynamic_rendering_) {
        VkRenderingAttachmentInfoKHR ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
        VkRenderingAttachmentInfoKHR da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
        if (rt) {
            ca.imageView = ms ? rt->ms.view : rt->view;
            ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
            ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        }
        if (ds) {
            da.imageView = ms ? ds->ms.view : ds->view;
            da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
            da.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
            da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        }
        VkRenderingInfoKHR ri{VK_STRUCTURE_TYPE_RENDERING_INFO_KHR};
        ri.renderArea = {{0, 0}, {size->w, size->h}};
        ri.layerCount = 1;
        ri.colorAttachmentCount = rt ? 1 : 0;
        ri.pColorAttachments = rt ? &ca : nullptr;
        ri.pDepthAttachment = ds ? &da : nullptr;
        ri.pStencilAttachment = ds ? &da : nullptr;
        vkCmdBeginRenderingKHR(cb, &ri);
    } else if (!BeginPass(cb, rt ? kColorFormat : VK_FORMAT_UNDEFINED, rt ? rt->view : VK_NULL_HANDLE, ds ? depth_fmt_ : VK_FORMAT_UNDEFINED,
                          ds ? ds->view : VK_NULL_HANDLE, {size->w, size->h}, VK_ATTACHMENT_LOAD_OP_LOAD)) {
        return false;
    }
    Recorded();
    g_perf.render_begins++;
    rendering_ = true;
    for (Target* t : {rt, ds}) {
        if (!t) continue;
        t->drawn = true;
        if (ms) t->ms_new = true;
        else ResWritten(*t);
    }
    render_rt_ = rt;
    render_ds_ = ds;
    return true;
}

void VkBackend::EndRendering() {
    if (!rendering_) return;
    VkCommandBuffer cb = frames_[frame_].cmd;
    EndPass(cb);
    // The next rendering often opens the same images again (the game turns Z off and on, so the depth attachment comes and goes, and each change
    // is a new rendering): ToLayout makes no barrier when the layout is already right, and two renderings are not ordered without one. A tiler
    // may then let the later one load, draw and store a tile before the earlier one's store lands, and the earlier tile wins (Mali-G715: a 32
    // pixel square of the sky over the hill in front of it, T143). Attachment writes are ordered before the next attachment loads and writes.
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                      VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    const VkPipelineStageFlags stages =
        VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    vkCmdPipelineBarrier(cb, stages, stages, 0, 1, &b, 0, nullptr, 0, nullptr);
    g_perf.barriers++;
    Recorded();
    g_perf.render_ends++;
    rendering_ = false;
    render_rt_ = render_ds_ = nullptr;
}

// the render pass for the attachments (the notes are at BeginPass's declaration): every attachment keeps the attachment layout it is in
VkRenderPass VkBackend::RenderPassFor(VkFormat color, VkFormat depth, uint32_t samples, VkAttachmentLoadOp color_load) {
    const std::array<uint64_t, 4> key{uint64_t(color), uint64_t(depth), samples, uint64_t(color_load)};
    if (auto it = render_passes_.find(key); it != render_passes_.end()) return it->second;
    VkAttachmentDescription at[2]{};
    VkAttachmentReference cref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
    VkAttachmentReference dref{0, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL};
    VkSubpassDescription sub{};
    sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
    uint32_t n = 0;
    if (color != VK_FORMAT_UNDEFINED) {
        at[n].format = color;
        at[n].samples = VkSampleCountFlagBits(samples);
        at[n].loadOp = color_load;
        at[n].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        at[n].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        at[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        at[n].initialLayout = at[n].finalLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        cref.attachment = n++;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &cref;
    }
    if (depth != VK_FORMAT_UNDEFINED) {
        at[n].format = depth;
        at[n].samples = VkSampleCountFlagBits(samples);
        at[n].loadOp = at[n].stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        at[n].storeOp = at[n].stencilStoreOp = VK_ATTACHMENT_STORE_OP_STORE;
        at[n].initialLayout = at[n].finalLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        dref.attachment = n++;
        sub.pDepthStencilAttachment = &dref;
    }
    // what the earlier passes wrote to an attachment, and the draws that follow another into the same target (no layout change between
    // them, so no barrier of ToLayout's) see it: attachment writes before attachment reads and writes. Everything else is ordered by the
    // barriers before the pass; the layouts stay, so none is needed after
    constexpr VkPipelineStageFlags kStages = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                             VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT;
    VkSubpassDependency dep{};
    dep.srcSubpass = VK_SUBPASS_EXTERNAL;
    dep.dstSubpass = 0;
    dep.srcStageMask = dep.dstStageMask = kStages;
    dep.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                        VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    VkRenderPassCreateInfo ci{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
    ci.attachmentCount = n;
    ci.pAttachments = at;
    ci.subpassCount = 1;
    ci.pSubpasses = &sub;
    ci.dependencyCount = 1;
    ci.pDependencies = &dep;
    VkRenderPass pass = VK_NULL_HANDLE;
    VkResult r = vkCreateRenderPass(device_, &ci, nullptr, &pass);
    if (r != VK_SUCCESS) {
        LOG_FIRST(4, "vulkan: a render pass could not be made (%s)", ResultName(r));
        return VK_NULL_HANDLE;
    }
    render_passes_[key] = pass;
    return pass;
}

VkFramebuffer VkBackend::FramebufferFor(VkRenderPass pass, VkImageView color, VkImageView depth, VkExtent2D size) {
    const std::array<uint64_t, 5> key{HandleNumber(pass), HandleNumber(color), HandleNumber(depth), size.width, size.height};
    if (auto it = framebuffers_.find(key); it != framebuffers_.end()) return it->second;
    VkImageView views[2];
    uint32_t n = 0;
    if (color) views[n++] = color;
    if (depth) views[n++] = depth;
    VkFramebufferCreateInfo ci{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
    ci.renderPass = pass;
    ci.attachmentCount = n;
    ci.pAttachments = views;
    ci.width = size.width;
    ci.height = size.height;
    ci.layers = 1;
    VkFramebuffer fb = VK_NULL_HANDLE;
    VkResult r = vkCreateFramebuffer(device_, &ci, nullptr, &fb);
    if (r != VK_SUCCESS) {
        LOG_FIRST(4, "vulkan: a framebuffer could not be made (%s)", ResultName(r));
        return VK_NULL_HANDLE;
    }
    framebuffers_[key] = fb;
    return fb;
}

// the framebuffers that hold a view that is about to be destroyed
void VkBackend::ForgetFramebuffers(VkImageView view) {
    if (!view || framebuffers_.empty()) return;
    const uint64_t v = HandleNumber(view);
    for (auto it = framebuffers_.begin(); it != framebuffers_.end();) {
        if (it->first[1] == v || it->first[2] == v) {
            vkDestroyFramebuffer(device_, it->second, nullptr);
            it = framebuffers_.erase(it);
        } else {
            ++it;
        }
    }
}

// begins the render pass for the attachments (a colour view, a depth and stencil view, or one of them), all at size
bool VkBackend::BeginPass(VkCommandBuffer cb, VkFormat color_fmt, VkImageView color, VkFormat depth_fmt, VkImageView depth, VkExtent2D size,
                          VkAttachmentLoadOp color_load) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    VkRenderPass pass = RenderPassFor(color_fmt, depth_fmt, 1, color_load);
    VkFramebuffer fb = pass ? FramebufferFor(pass, color, depth, size) : VK_NULL_HANDLE;
    if (!fb) return false;
    VkClearValue clear[2]{};  // a colour that is cleared is cleared to 0 (the depth is never cleared by a pass)
    VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
    bi.renderPass = pass;
    bi.framebuffer = fb;
    bi.renderArea = {{0, 0}, size};
    bi.clearValueCount = (color ? 1u : 0u) + (depth ? 1u : 0u);
    bi.pClearValues = clear;
    vkCmdBeginRenderPass(cb, &bi, VK_SUBPASS_CONTENTS_INLINE);
    return true;
}

// ---- anti-aliasing
//
// [graphics] anti_aliasing (0, 2, 4, 8 samples), as Direct3D 12 does it (d3d12.cpp PickSamples, WantMs, ReadyRes, ReadyMs), in Vulkan terms:
//  - A target at the frame's size (the console's back buffer size, colour and depth) has a twin, an image of the same size with N samples;
//    the others (shadow maps, water, glows: render to texture passes of other sizes) keep one sample. The twin is made with the target,
//    cleared as it is, made again when the render scale or the sample count changes (ScaleChanged).
//  - Draws, clears and the multiply passes of contact shading and soft shadow edges go to the twins when every target of the draw has one
//    (UseMs, BeginRendering); the pipelines are made for the count (PipeKey::samples, PassPipeline, MaskedClear).
//  - The plain image is what everything else reads. It is resolved from the twin when it is read or partly written, not at the end of
//    each rendering: ReadyRes does it, lazily, flagged by ms_new. Colour is vkCmdResolveImage. Depth and stencil go through a rendering
//    with nothing drawn that stores the twin and resolves it (resolveMode SAMPLE_ZERO, VK_KHR_depth_stencil_resolve): the first sample of
//    each pixel, as Direct3D 12's depth resolve takes, and the stencil with it, which D3D12 leaves behind. Callers: BindTexture (a stage
//    reading a target, and the copy a draw takes of the target it draws into), Copy, Sync, BlitToScreen (the front buffer: the picture
//    pass, SMAA and the upscale down read the resolved image), SceneDone and SoftShadowFade (the depth they read).
//  - What was written into the plain image (the CPU's pixels, a copy, the passes in a mixed pair) is carried into the twin before a draw
//    goes there (ReadyMs, flagged by res_new): colour by a pass that gives every sample of a pixel the plain pixel (msaa::kUpHlsl).
//    Depth is not carried: nothing writes a plain depth image outside a draw into it, short of a twin that failed to be made.
//  - Contact shading and soft shadow edges (Vulkan only; Direct3D 12 has neither) read the resolved depth, and their multiply pass is drawn
//    into the colour twin, so the picture keeps its samples. Soft shadows' stencil mask runs on the resolved stencil, then the twin's
//    stencil is cleared (the mask pass sets every set stencil to 0), which leaves both as the game's fade quad would.
//  - The count is the setting lowered to what the card takes for colour, depth and stencil framebuffers and for the formats (QuerySamples,
//    msaa::Pick); logged once for each choice. Not mapped from Direct3D 12: alpha to coverage for cut-outs (g_alpha_edges: no game sets it
//    here), the upscaler's exclusion (Vulkan has no upscaler), and the occlusion query's sample ratio (no queries).

// the counts this card takes for the frame's targets, said once in the log
bool VkBackend::QuerySamples() {
    ms_supported_ = 0;
    if (!dynamic_rendering_) {  // the twins' depth resolve is the end of a dynamic rendering: no anti-aliasing on render passes
        LOGR("vulkan: anti-aliasing is not available: it needs dynamic rendering");
        return false;
    }
    VkPhysicalDeviceProperties p{};
    vkGetPhysicalDeviceProperties(gpu_, &p);
    VkPhysicalDeviceDepthStencilResolveProperties dsr{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_DEPTH_STENCIL_RESOLVE_PROPERTIES};
    VkPhysicalDeviceProperties2 p2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2};
    p2.pNext = &dsr;
    if (vkGetPhysicalDeviceProperties2) vkGetPhysicalDeviceProperties2(gpu_, &p2);
    // the depth and stencil resolve is the end of a rendering with nothing drawn: sample zero for both, with the dynamic rendering the
    // renderer draws with
    if (!vkGetPhysicalDeviceProperties2 || !(dsr.supportedDepthResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT) ||
        !(dsr.supportedStencilResolveModes & VK_RESOLVE_MODE_SAMPLE_ZERO_BIT)) {
        LOGR("vulkan: anti-aliasing is not available: the card cannot resolve depth and stencil buffers by their first sample");
        return false;
    }
    auto format_counts = [&](VkFormat f, VkImageUsageFlags usage) {
        VkImageFormatProperties ip{};
        if (!vkGetPhysicalDeviceImageFormatProperties ||
            vkGetPhysicalDeviceImageFormatProperties(gpu_, f, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0, &ip) != VK_SUCCESS)
            return 0u;
        return uint32_t(ip.sampleCounts);
    };
    ms_supported_ = msaa::Supported(p.limits.framebufferColorSampleCounts, p.limits.framebufferDepthSampleCounts,
                                    p.limits.framebufferStencilSampleCounts,
                                    format_counts(kColorFormat, VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT),
                                    format_counts(depth_fmt_, VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT));
    LOGR("vulkan: anti-aliasing: the card takes %s%s%s%s", ms_supported_ & 2 ? "2x " : "", ms_supported_ & 4 ? "4x " : "", ms_supported_ & 8 ? "8x" : "",
         ms_supported_ ? "" : "no count");
    return ms_supported_ != 0;
}

// the setting's sample count, lowered to what the card takes (1: off); logged when the choice changes
uint32_t VkBackend::PickSamples() {
    const uint32_t want = app::Get().msaa;
    // the counts the card takes, up to the most a twin was made for
    const uint32_t allowed = ms_supported_ & (ms_cap_ >= 8 ? 14u : ms_cap_ >= 4 ? 6u : ms_cap_ >= 2 ? 2u : 0u);
    const uint32_t n = msaa::Pick(want, allowed);
    const bool capped = n != msaa::Pick(want, ms_supported_);
    const uint32_t id = want << 8 | n;
    if (id != ms_logged_) {
        ms_logged_ = id;
        if (n >= 2 && n == want) LOGR("vulkan: anti-aliasing %ux", n);
        else if (n >= 2) LOGR("vulkan: anti-aliasing %ux (%ux is not %s)", n, want, capped ? "possible in this graphics card's memory" : "supported by this graphics card");
        else if (want >= 2) LOGR("vulkan: anti-aliasing is not %s", capped ? "possible in this graphics card's memory" : "supported by this graphics card");
    }
    return n;
}

// the frame's own targets (the console's back buffer size) and the depth drawn with them
bool VkBackend::WantMs(const Target& t) const { return samples_ >= 2 && samples_ <= ms_cap_ && t.gw == guest_w_ && t.gh == guest_h_; }

// the twin, cleared like the plain target (black, depth 1, stencil 0) by a rendering that clears it
bool VkBackend::MakeMs(Target& t) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    if (!MsFits(t)) return false;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = t.depth ? depth_fmt_ : kColorFormat;
    ci.extent = {t.w, t.h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VkSampleCountFlagBits(samples_);
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = t.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT : VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT;
    ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (!MakeImage(t.ms, ci, VK_IMAGE_VIEW_TYPE_2D,
                   t.depth ? VkImageAspectFlags(VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT) : VkImageAspectFlags(VK_IMAGE_ASPECT_COLOR_BIT),
                   true))  // card memory only: a twin in host memory would be slower than no anti-aliasing
        return false;
    VkCommandBuffer cb = Cmd();
    if (!cb) {
        DestroyImage(t.ms);
        return false;
    }
    EndRendering();
    ToLayout(t.ms.image, t.depth, t.ms.layout, t.depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL : VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfoKHR a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
    a.imageView = t.ms.view;
    a.imageLayout = t.ms.layout;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    if (t.depth) a.clearValue.depthStencil = {1.0f, 0};
    VkRenderingInfoKHR ri{VK_STRUCTURE_TYPE_RENDERING_INFO_KHR};
    ri.renderArea = {{0, 0}, {t.w, t.h}};
    ri.layerCount = 1;
    ri.colorAttachmentCount = t.depth ? 0 : 1;
    ri.pColorAttachments = t.depth ? nullptr : &a;
    ri.pDepthAttachment = t.depth ? &a : nullptr;
    ri.pStencilAttachment = t.depth ? &a : nullptr;
    vkCmdBeginRenderingKHR(cb, &ri);
    vkCmdEndRenderingKHR(cb);
    g_perf.copies++;
    MsWritten(t.depth);
    return true;
}

// whether the card can make the twin at this size and count: the size within the format's limits for this count
bool VkBackend::MsFits(const Target& t) const {
    VkImageFormatProperties ip{};
    if (!vkGetPhysicalDeviceImageFormatProperties) return false;
    const VkImageUsageFlags usage = t.depth ? VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT
                                            : VkImageUsageFlags(VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
    if (vkGetPhysicalDeviceImageFormatProperties(gpu_, t.depth ? depth_fmt_ : kColorFormat, VK_IMAGE_TYPE_2D, VK_IMAGE_TILING_OPTIMAL, usage, 0,
                                                 &ip) != VK_SUCCESS)
        return false;
    // the bytes it takes, at most: 4 for colour, 8 for depth with stencil (D32S8 pads), for every sample
    const uint64_t bytes = uint64_t(t.w) * t.h * samples_ * (t.depth ? 8 : 4);
    return (ip.sampleCounts & samples_) && t.w <= ip.maxExtent.width && t.h <= ip.maxExtent.height && bytes <= ip.maxResourceSize;
}

// writes made outside a draw (a clear, the carry-over pass) into an image that stays an attachment: its layout does not change, so ToLayout
// would record nothing before the next rendering loads it; this orders the writes before that rendering's loads and writes (a memory
// barrier, which covers every image: nothing here changes a layout)
void VkBackend::MsWritten(bool depth) {
    VkCommandBuffer cb = Cmd();
    if (!cb) return;
    EndRendering();
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    const VkPipelineStageFlags stages = depth ? VkPipelineStageFlags(VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT | VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT)
                                              : VkPipelineStageFlags(VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT);
    VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
    if (depth) {
        b.srcAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT | VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT;
    } else {
        b.srcAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
    }
    vkCmdPipelineBarrier(cb, stages, stages, 0, 1, &b, 0, nullptr, 0, nullptr);
    g_perf.barriers++;
}

// the plain image as new as the twin: before anything but a draw into the twin reads or partly writes it
void VkBackend::ReadyRes(Target& t) {
    if (!t.ms.image || !t.ms_new) return;
    VkCommandBuffer cb = Cmd();
    if (!cb) return;
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    EndRendering();
    t.ms_new = false;
    g_perf.copies++;
    if (!t.depth) {
        ToLayout(t.ms.image, false, t.ms.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        ToLayout(t.image, false, t.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageResolve r{};
        r.srcSubresource = r.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        r.extent = {t.w, t.h, 1};
        vkCmdResolveImage(cb, t.ms.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &r);
        // the plain image stays in TRANSFER_DST for what follows (a copy's partial blit, the CPU's upload): its writes ordered first
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
        g_perf.barriers++;
        return;
    }
    // depth and stencil: a rendering that draws nothing, loads and stores the twin and resolves it into the plain image by its first sample
    ToLayout(t.ms.image, true, t.ms.layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    ToLayout(t.image, true, t.layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfoKHR a{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
    a.imageView = t.ms.view;
    a.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    a.resolveMode = VK_RESOLVE_MODE_SAMPLE_ZERO_BIT;
    a.resolveImageView = t.view;
    a.resolveImageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    a.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingInfoKHR ri{VK_STRUCTURE_TYPE_RENDERING_INFO_KHR};
    ri.renderArea = {{0, 0}, {t.w, t.h}};
    ri.layerCount = 1;
    ri.pDepthAttachment = &a;
    ri.pStencilAttachment = &a;
    vkCmdBeginRenderingKHR(cb, &ri);
    vkCmdEndRenderingKHR(cb);
    MsWritten(true);  // both are written by it (the twin stored, the plain image resolved), and stay attachments
}

// the twin as new as the plain image: before a draw into the twin
void VkBackend::ReadyMs(Target& t) {
    if (!t.ms.image || !t.res_new) return;
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    if (t.depth) {
        t.res_new = false;
        // only a draw writes a plain depth image outside its twin's pair, and that is a twin that was not made: this frame's depth in it is lost
        LOG_FIRST(2, "vulkan: anti-aliasing: depth %08X written outside its twin, not carried over", t.data);
        return;
    }
    VkPipeline pipe = PassPipeline(msaa::kUpHlsl, 10, "psmain", kColorFormat, false, false, samples_);
    VkCommandBuffer cb = Cmd();
    if (!pipe || !cb) {
        LOG_FIRST(2, "vulkan: anti-aliasing: the pass that carries a target over to its twin could not be made");
        return;
    }
    EndRendering();
    ToLayout(t.image, false, t.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    ToLayout(t.ms.image, false, t.ms.layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    const float none[4] = {};
    const VkImageView in[3] = {t.view, VK_NULL_HANDLE, VK_NULL_HANDLE};
    g_perf.copies++;
    if (!RunPass(cb, pipe, none, sizeof(none), in, {t.ms.view, {t.w, t.h}, 0, 0, int32_t(t.w), int32_t(t.h)}, VK_ATTACHMENT_LOAD_OP_DONT_CARE)) {
        LOG_FIRST(2, "vulkan: anti-aliasing: the pass that carries a target over to its twin could not be recorded");
        return;  // res_new stays: the next draw into the twin tries again
    }
    t.res_new = false;
    MsWritten(false);
}

// the twin's stencil back to 0 over the whole target, its depth as it is (soft shadow edges: the mask pass did it in the plain image)
void VkBackend::ClearMsStencil(Target& t) {
    VkCommandBuffer cb = Cmd();
    if (!cb || !t.ms.image) return;
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    EndRendering();
    ToLayout(t.ms.image, true, t.ms.layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    VkRenderingAttachmentInfoKHR depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
    depth.imageView = t.ms.view;
    depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
    depth.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
    depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    VkRenderingAttachmentInfoKHR stencil = depth;
    stencil.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    stencil.clearValue.depthStencil = {1.0f, 0};
    VkRenderingInfoKHR ri{VK_STRUCTURE_TYPE_RENDERING_INFO_KHR};
    ri.renderArea = {{0, 0}, {t.w, t.h}};
    ri.layerCount = 1;
    ri.pDepthAttachment = &depth;
    ri.pStencilAttachment = &stencil;
    vkCmdBeginRenderingKHR(cb, &ri);
    vkCmdEndRenderingKHR(cb);
    MsWritten(true);
}

// some colour channels cleared: a full-screen triangle with that write mask, scissored to each rect
constexpr const char* kMaskedClearHlsl = R"(
[[vk::push_constant]] cbuffer P { float4 col; };
float4 vs(uint id : SV_VertexID) : SV_Position {
    float2 p = float2((id << 1) & 2, id & 2);
    return float4(p * 2 - 1, 0, 1);
}
float4 ps() : SV_Target { return col; }
)";

void VkBackend::MaskedClear(const State& s, Target& t, uint32_t count, const uint8_t* rects, uint32_t color,
                            uint32_t mask) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    mask &= 0xF;
    if (!mask) return;
    if (!clear_layout_) {
        VkPushConstantRange pr{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 16};
        VkPipelineLayoutCreateInfo li{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        li.pushConstantRangeCount = 1;
        li.pPushConstantRanges = &pr;
        if (vkCreatePipelineLayout(device_, &li, nullptr, &clear_layout_) != VK_SUCCESS) return;
    }
    // for the sample count of the targets the clear goes to (BeginRendering below chooses the same way)
    const uint32_t samples = UseMs(&t, nullptr) ? samples_ : 1;
    VkPipeline& clear_pipe = clear_pipes_[samples >= 8 ? 3 : samples >= 4 ? 2 : samples >= 2 ? 1 : 0][mask];
    if (!clear_pipe) {
        VkShaderModule vs = ShaderModule(0xC1EA5000ull, kMaskedClearHlsl, spirv::Stage::Vertex, "vs");
        VkShaderModule ps = ShaderModule(0xC1EA5001ull, kMaskedClearHlsl, spirv::Stage::Pixel, "ps");
        if (!vs || !ps) return;
        VkPipelineShaderStageCreateInfo st[2]{};
        st[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "vs", nullptr};
        st[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, ps, "ps", nullptr};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount = vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VkSampleCountFlagBits(samples);
        VkPipelineColorBlendAttachmentState cb{};
        cb.colorWriteMask = mask;
        VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        bs.attachmentCount = 1;
        bs.pAttachments = &cb;
        VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dy.dynamicStateCount = 2;
        dy.pDynamicStates = dyn;
        VkFormat color_fmt = kColorFormat;
        VkPipelineRenderingCreateInfoKHR ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};
        ri.colorAttachmentCount = 1;
        ri.pColorAttachmentFormats = &color_fmt;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        if (dynamic_rendering_) {
            pi.pNext = &ri;
        } else {  // against a render pass of its colour attachment alone (compatible with the one BeginPass makes for the target)
            pi.renderPass = RenderPassFor(kColorFormat, VK_FORMAT_UNDEFINED, samples, VK_ATTACHMENT_LOAD_OP_LOAD);
            if (!pi.renderPass) return;
        }
        pi.stageCount = 2;
        pi.pStages = st;
        pi.pVertexInputState = &vi;
        pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vp;
        pi.pRasterizationState = &rs;
        pi.pMultisampleState = &ms;
        pi.pColorBlendState = &bs;
        pi.pDynamicState = &dy;
        pi.layout = clear_layout_;
        if (vkCreateGraphicsPipelines(device_, pipe_cache_, 1, &pi, nullptr, &clear_pipe) != VK_SUCCESS) {
            clear_pipe = VK_NULL_HANDLE;
            return;
        }
        NotePipelineMade();
    }
    std::vector<VkRect2D> rs;
    auto add = [&](int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
        VkRect2D r = ScaledRect(t, x0, y0, x1, y1);
        if (r.extent.width && r.extent.height) rs.push_back(r);
    };
    if (count && rects) {
        for (uint32_t i = 0; i < count; i++) {
            int32_t r[4];
            std::memcpy(r, rects + size_t(i) * sizeof(r), sizeof(r));
            add(r[0], r[1], r[2], r[3]);
        }
    } else {
        add(int32_t(s.viewport.x), int32_t(s.viewport.y), int32_t(s.viewport.x + s.viewport.w),
            int32_t(s.viewport.y + s.viewport.h));
    }
    if (rs.empty() || !BeginRendering(&t, nullptr)) return;
    VkCommandBuffer cb = Cmd();
    float col[4] = {float((color >> 16) & 0xFF) / 255.0f, float((color >> 8) & 0xFF) / 255.0f, float(color & 0xFF) / 255.0f,
                    float(color >> 24) / 255.0f};
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, clear_pipe);
    vkCmdPushConstants(cb, clear_layout_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(col), col);
    VkViewport v{0, 0, float(t.w), float(t.h), 0, 1};
    vkCmdSetViewport(cb, 0, 1, &v);
    for (const VkRect2D& r : rs) {
        vkCmdSetScissor(cb, 0, 1, &r);
        vkCmdDraw(cb, 3, 1, 0, 0);
    }
    LOG_FIRST(2, "vulkan: a clear of colour channels %X drawn", mask);
}

// rects: count D3DRECTs, else the viewport; colour channels other than all four are not cleared yet (logged)
void VkBackend::Clear(const State& s, uint32_t count, const uint8_t* rects, uint32_t flags, uint32_t color, float z,
                      uint32_t stencil) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    TopScope perf_clear{g_perf.clear};
    g_perf.copies++;
    Target* rt = (flags & kClearTarget) ? EnsureTarget(s.rt, false) : nullptr;
    Target* ds = (flags & (kClearZ | kClearStencil)) ? EnsureTarget(s.zs, true) : nullptr;
    if (rt && CpuWrote(*rt)) UploadTarget(*rt);  // what the CPU wrote goes in first, the clear goes over it
    if (rt && (flags & kClearTarget) != kClearTarget) {
        // vkCmdClearAttachments writes every channel: The Two Towers clears only alpha between drawing the world and
        // its lighting passes, which would wipe the picture; drawn instead with that channel mask
        MaskedClear(s, *rt, count, rects, color, (flags & kClearTarget) >> 4);
        rt = nullptr;
    }
    if (!rt && !ds) return;
    Target* size = rt ? rt : ds;
    std::vector<VkClearRect> rs;
    auto add = [&](int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
        VkRect2D r = ScaledRect(*size, x0, y0, x1, y1);
        if (r.extent.width && r.extent.height) rs.push_back({r, 0, 1});
    };
    if (count && rects) {
        for (uint32_t i = 0; i < count; i++) {
            int32_t r[4];
            std::memcpy(r, rects + size_t(i) * sizeof(r), sizeof(r));
            add(r[0], r[1], r[2], r[3]);
        }
    } else {
        const Viewport& v = s.viewport;
        add(int32_t(v.x), int32_t(v.y), int32_t(v.x + v.w), int32_t(v.y + v.h));
    }
    if (rs.empty()) return;

    VkClearAttachment at[2]{};
    uint32_t n = 0;
    if (rt) {
        at[n].aspectMask = VK_IMAGE_ASPECT_COLOR_BIT;
        at[n].colorAttachment = 0;
        // D3DCOLOR ARGB to rgba
        at[n].clearValue.color.float32[0] = float((color >> 16) & 0xFF) / 255.0f;
        at[n].clearValue.color.float32[1] = float((color >> 8) & 0xFF) / 255.0f;
        at[n].clearValue.color.float32[2] = float(color & 0xFF) / 255.0f;
        at[n].clearValue.color.float32[3] = float(color >> 24) / 255.0f;
        n++;
    }
    if (ds) {
        at[n].aspectMask = VkImageAspectFlags(((flags & kClearZ) ? VK_IMAGE_ASPECT_DEPTH_BIT : 0) |
                                              ((flags & kClearStencil) ? VK_IMAGE_ASPECT_STENCIL_BIT : 0));
        at[n].clearValue.depthStencil = {std::clamp(z, 0.0f, 1.0f), stencil & 0xFF};
        n++;
    }
    // the clear goes into the targets bound as they are: a depth buffer of another size is cleared on its own
    if (rt && ds && (rt->w != ds->w || rt->h != ds->h)) {
        if (BeginRendering(rt, nullptr)) vkCmdClearAttachments(Cmd(), 1, &at[0], uint32_t(rs.size()), rs.data());
        rt = nullptr;
        size = ds;
        at[0] = at[1];
        n = 1;
        rs.clear();
        add(0, 0, int32_t(ds->gw), int32_t(ds->gh));
    }
    if (BeginRendering(rt, ds)) {
        vkCmdClearAttachments(Cmd(), n, at, uint32_t(rs.size()), rs.data());
        return;
    }
    LOG_FIRST(1, "vulkan: a clear could not begin its rendering");
}

// ---- phase 1b: draws

// D3DBLEND (GL values) as a Vulkan factor; alpha: for the alpha channel, where colour factors read alpha
VkBlendFactor VkBlend(uint32_t v, bool alpha) {
    switch (v) {
        case 0: return VK_BLEND_FACTOR_ZERO;
        case 1: return VK_BLEND_FACTOR_ONE;
        case 0x300: return alpha ? VK_BLEND_FACTOR_SRC_ALPHA : VK_BLEND_FACTOR_SRC_COLOR;
        case 0x301: return alpha ? VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_SRC_COLOR;
        case 0x302: return VK_BLEND_FACTOR_SRC_ALPHA;
        case 0x303: return VK_BLEND_FACTOR_ONE_MINUS_SRC_ALPHA;
        case 0x304: return VK_BLEND_FACTOR_DST_ALPHA;
        case 0x305: return VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA;
        case 0x306: return alpha ? VK_BLEND_FACTOR_DST_ALPHA : VK_BLEND_FACTOR_DST_COLOR;
        case 0x307: return alpha ? VK_BLEND_FACTOR_ONE_MINUS_DST_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_DST_COLOR;
        case 0x308: return VK_BLEND_FACTOR_SRC_ALPHA_SATURATE;
        case 0x8001: return alpha ? VK_BLEND_FACTOR_CONSTANT_ALPHA : VK_BLEND_FACTOR_CONSTANT_COLOR;
        case 0x8002: return alpha ? VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA : VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_COLOR;
        // the constant colour's alpha in every channel: Vulkan has the factor D3D12 lacks
        case 0x8003: return VK_BLEND_FACTOR_CONSTANT_ALPHA;
        case 0x8004: return VK_BLEND_FACTOR_ONE_MINUS_CONSTANT_ALPHA;
        default: return VK_BLEND_FACTOR_ONE;
    }
}

VkBlendOp VkBlendOpOf(uint32_t v) {
    switch (v) {
        case 0x800A: return VK_BLEND_OP_SUBTRACT;
        case 0x800B: return VK_BLEND_OP_REVERSE_SUBTRACT;
        case 0x8007: return VK_BLEND_OP_MIN;
        case 0x8008: return VK_BLEND_OP_MAX;
        default: return VK_BLEND_OP_ADD;
    }
}

// D3DCMP_NEVER 0x200 .. ALWAYS 0x207: the same order as VkCompareOp
VkCompareOp VkCmp(uint32_t v) { return VkCompareOp(v >= 0x200 && v <= 0x207 ? v - 0x200 : 7); }

VkStencilOp VkStencil(uint32_t v) {
    switch (v) {
        case 0: return VK_STENCIL_OP_ZERO;
        case 0x1E01: return VK_STENCIL_OP_REPLACE;
        case 0x1E02: return VK_STENCIL_OP_INCREMENT_AND_CLAMP;
        case 0x1E03: return VK_STENCIL_OP_DECREMENT_AND_CLAMP;
        case 0x150A: return VK_STENCIL_OP_INVERT;
        case 0x8507: return VK_STENCIL_OP_INCREMENT_AND_WRAP;
        case 0x8508: return VK_STENCIL_OP_DECREMENT_AND_WRAP;
        default: return VK_STENCIL_OP_KEEP;
    }
}

// D3DTADDRESS: 1 wrap, 2 mirror, 3 clamp, 4 border, 5 clamp to edge
VkSamplerAddressMode VkAddress(uint32_t v) {
    switch (v) {
        case 2: return VK_SAMPLER_ADDRESS_MODE_MIRRORED_REPEAT;
        case 3: case 5: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        case 4: return VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
        default: return VK_SAMPLER_ADDRESS_MODE_REPEAT;
    }
}

// the DXGI formats vertex.cpp hands its elements over in (numbers, as DXGI defines them)
VkFormat VkVertexFormat(uint32_t dxgi) {
    switch (dxgi) {
        case 2: return VK_FORMAT_R32G32B32A32_SFLOAT;
        case 6: return VK_FORMAT_R32G32B32_SFLOAT;
        case 13: return VK_FORMAT_R16G16B16A16_SNORM;
        case 14: return VK_FORMAT_R16G16B16A16_SINT;
        case 16: return VK_FORMAT_R32G32_SFLOAT;
        case 28: return VK_FORMAT_R8G8B8A8_UNORM;
        case 37: return VK_FORMAT_R16G16_SNORM;
        case 38: return VK_FORMAT_R16G16_SINT;
        case 41: return VK_FORMAT_R32_SFLOAT;
        case 42: return VK_FORMAT_R32_UINT;
        case 49: return VK_FORMAT_R8G8_UNORM;
        case 58: return VK_FORMAT_R16_SNORM;
        case 59: return VK_FORMAT_R16_SINT;
        case 61: return VK_FORMAT_R8_UNORM;
        case 87: return VK_FORMAT_B8G8R8A8_UNORM;
        default: return VK_FORMAT_UNDEFINED;
    }
}

// decode_bc: the DXT formats are held as 8 bit RGBA texels, decoded when uploaded (VkBackend::decode_bc_)
VkFormat VkTextureFormat(Host h, bool decode_bc) {
    switch (h) {
        case Host::BC1: return decode_bc ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_BC1_RGBA_UNORM_BLOCK;
        case Host::BC2: return decode_bc ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_BC2_UNORM_BLOCK;
        case Host::BC3: return decode_bc ? VK_FORMAT_R8G8B8A8_UNORM : VK_FORMAT_BC3_UNORM_BLOCK;
        case Host::R32F: return VK_FORMAT_R32_SFLOAT;
        case Host::R16Unorm: return VK_FORMAT_R16_UNORM;
        default: return VK_FORMAT_B8G8R8A8_UNORM;
    }
}

constexpr uint32_t kFillWireframe = 0x1B01;  // D3DFILL_WIREFRAME
constexpr uint32_t kCullCw = 0x900;          // D3DCULL_CW
constexpr float kDepth24Max = 16777215.0f;
constexpr uint64_t kPixelKeySalt = 0x9E3779B97F4A7C15ull;


// Upload's ring: a draw's constants, vertices, indices and texture levels, host visible. Returns what failed (r: with which result,
// VK_SUCCESS when it was no call), or null; nothing of a ring that failed is left
const char* VkBackend::MakeRing(Frame& f, uint32_t i, VkResult& r) {
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = kUploadSize;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_SRC_BIT | VK_BUFFER_USAGE_UNIFORM_BUFFER_BIT | VK_BUFFER_USAGE_VERTEX_BUFFER_BIT |
               VK_BUFFER_USAGE_INDEX_BUFFER_BIT;
    bi.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
    const char* failed = nullptr;
    r = vkCreateBuffer(device_, &bi, nullptr, &f.rings[i]);
    if (r != VK_SUCCESS) {
        f.rings[i] = VK_NULL_HANDLE;
        return "vkCreateBuffer (upload ring)";
    }
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, f.rings[i], &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    void* p = nullptr;
    if (!FindMemory(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, ai.memoryTypeIndex)) {
        failed = "no host visible memory for the upload ring";
    } else if ((r = vkAllocateMemory(device_, &ai, nullptr, &f.ring_mem[i])) != VK_SUCCESS) {
        f.ring_mem[i] = VK_NULL_HANDLE;
        failed = "vkAllocateMemory (upload ring)";
    } else if ((r = vkBindBufferMemory(device_, f.rings[i], f.ring_mem[i], 0)) != VK_SUCCESS) {
        failed = "vkBindBufferMemory (upload ring)";
    } else if ((r = vkMapMemory(device_, f.ring_mem[i], 0, VK_WHOLE_SIZE, 0, &p)) != VK_SUCCESS) {
        failed = "vkMapMemory (upload ring)";
    }
    if (failed) {
        DestroyRing(f, i);
        return failed;
    }
    f.ring_cpu[i] = static_cast<uint8_t*>(p);
    return nullptr;
}

void VkBackend::DestroyRing(Frame& f, uint32_t i) {
    if (f.rings[i]) vkDestroyBuffer(device_, f.rings[i], nullptr);
    if (f.ring_mem[i]) vkFreeMemory(device_, f.ring_mem[i], nullptr);  // unmapped with it
    f.rings[i] = VK_NULL_HANDLE;
    f.ring_mem[i] = VK_NULL_HANDLE;
    f.ring_cpu[i] = nullptr;
}

// The frame's ring is full: its uploads go on in a second one, made here the first time. What the commands recorded so far read
// stays where it is, in the first, so nothing is submitted and nothing waits for the GPU (a bigger ring would do the same for every
// game and scene; this one costs its memory only where a frame uploads more than one ring holds). What was remembered of the old
// ring is forgotten as for a new command buffer: the constants' places are in it and the frame's sets name it. False when there is
// no further ring (the frame filled them all, or the memory was refused): the caller submits and waits, as before.
bool VkBackend::NextRing() {
    Frame& f = frames_[frame_];
    const uint32_t next = f.ring + 1;
    if (next >= kUploadRings) return false;
    if (!f.rings[next]) {
        VkResult r = VK_SUCCESS;
        if (const char* failed = MakeRing(f, next, r)) {
            LOG_FIRST(4, "vulkan: no second upload ring: %s (%s)", failed, ResultName(r));
            return false;
        }
        LOGR("vulkan: a second upload ring made for a frame slot (%llu MB)", (unsigned long long)(kUploadSize >> 20));
    }
    f.ring = next;
    f.upload = f.rings[next];
    f.upload_cpu = f.ring_cpu[next];
    f.used = 0;
    f.ring_idle = 0;
    rec_++;
    f.set_cache.Clear();
    vsc_cache_.Forget();
    dc_cache_.Forget();
    Recorded();
    g_perf.ring_seconds++;
    return true;
}

bool VkBackend::CreateDrawResources() {
    for (Frame& f : frames_) {
        VkResult r = VK_SUCCESS;
        if (const char* failed = MakeRing(f, 0, r)) return r == VK_SUCCESS ? Fail(failed) : Fail(failed, r);
        f.ring = 0;
        f.upload = f.rings[0];
        f.upload_cpu = f.ring_cpu[0];

        // the draws' sets take the dynamic type, the passes' (RunPass) the plain one
        VkDescriptorPoolSize sizes[] = {{VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, kSetsPerFrame * 2},
                                        {VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC, kSetsPerFrame * 2},
                                        {VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, kSetsPerFrame * 4},
                                        {VK_DESCRIPTOR_TYPE_SAMPLER, kSetsPerFrame * 4}};
        VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        pi.maxSets = kSetsPerFrame;
        pi.poolSizeCount = 4;
        pi.pPoolSizes = sizes;
        r = vkCreateDescriptorPool(device_, &pi, nullptr, &f.sets);
        if (r != VK_SUCCESS) return Fail("vkCreateDescriptorPool", r);
    }

    // set 0: b0 b1 (uniform buffers), t0..t3 at 8..11, s0..s3 at 16..19, as gpu/spirv.cpp maps them
    VkDescriptorSetLayoutBinding b[10]{};
    for (uint32_t i = 0; i < 2; i++) b[i] = {i, VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER, 1, VK_SHADER_STAGE_ALL_GRAPHICS, nullptr};
    for (uint32_t i = 0; i < 4; i++) {
        b[2 + i] = {8 + i, VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
        b[6 + i] = {16 + i, VK_DESCRIPTOR_TYPE_SAMPLER, 1, VK_SHADER_STAGE_FRAGMENT_BIT, nullptr};
    }
    VkDescriptorSetLayoutCreateInfo li{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
    li.bindingCount = 10;
    li.pBindings = b;
    VkResult r = vkCreateDescriptorSetLayout(device_, &li, nullptr, &set_layout_);
    if (r != VK_SUCCESS) return Fail("vkCreateDescriptorSetLayout", r);
    VkPipelineLayoutCreateInfo pl{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    pl.setLayoutCount = 1;
    pl.pSetLayouts = &set_layout_;
    r = vkCreatePipelineLayout(device_, &pl, nullptr, &pipe_layout_);
    if (r != VK_SUCCESS) return Fail("vkCreatePipelineLayout", r);
    // the draws' own: the same bindings with b0 and b1 as dynamic uniform buffers, so a set holds the views and samplers alone and the
    // constants it reads are named when it is bound (the offset in the ring): a draw with other constants and the same textures
    // needs no set of its own
    VkDescriptorSetLayoutBinding db[10]{};
    for (uint32_t i = 0; i < 10; i++) db[i] = b[i];
    for (uint32_t i = 0; i < 2; i++) db[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
    li.pBindings = db;
    r = vkCreateDescriptorSetLayout(device_, &li, nullptr, &draw_set_layout_);
    if (r != VK_SUCCESS) return Fail("vkCreateDescriptorSetLayout (draws)", r);
    pl.pSetLayouts = &draw_set_layout_;
    r = vkCreatePipelineLayout(device_, &pl, nullptr, &draw_pipe_layout_);
    if (r != VK_SUCCESS) return Fail("vkCreatePipelineLayout (draws)", r);
    VkPipelineCacheCreateInfo ci{VK_STRUCTURE_TYPE_PIPELINE_CACHE_CREATE_INFO};
    VkPhysicalDeviceProperties cache_props{};
    vkGetPhysicalDeviceProperties(gpu_, &cache_props);
    const std::vector<uint8_t> initial = PipelineFileData(cache_props);
    ci.initialDataSize = initial.size();
    ci.pInitialData = initial.empty() ? nullptr : initial.data();
    VkResult cache_r = vkCreatePipelineCache(device_, &ci, nullptr, &pipe_cache_);
    if (cache_r != VK_SUCCESS && !initial.empty()) {  // the driver took the file's data for damaged after all: empty then
        LOGR("vulkan: pipeline cache file: not used: the driver refused it (%s)", ResultName(cache_r));
        pipe_saved_size_ = 0;
        ci.initialDataSize = 0;
        ci.pInitialData = nullptr;
        pipe_cache_ = VK_NULL_HANDLE;
        cache_r = vkCreatePipelineCache(device_, &ci, nullptr, &pipe_cache_);
    }
    if (cache_r != VK_SUCCESS) pipe_cache_ = VK_NULL_HANDLE, pipe_file_ = false;
    if (pipe_file_ && pipe_cache_) {
        std::lock_guard lock(g_pipe_lock);
        g_pipe_owner = this;
        kernel::g_save_gpu_caches = &VkBackend::SavePipelineCacheNow;
    }

    // what a stage without a texture reads: 1x1 black of each kind, and a depth texel for a shadow stage
    if (!CreateDummy(dummy_[0], VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, kColorFormat, 1) ||
        !CreateDummy(dummy_[1], VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_CUBE, kColorFormat, 6) ||
        !CreateDummy(dummy_[2], VK_IMAGE_TYPE_3D, VK_IMAGE_VIEW_TYPE_3D, kColorFormat, 1) ||
        !CreateDummy(dummy_[3], VK_IMAGE_TYPE_2D, VK_IMAGE_VIEW_TYPE_2D, depth_fmt_, 1))
        return Fail("the empty stage textures could not be made");
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.maxLod = VK_LOD_CLAMP_NONE;
    r = vkCreateSampler(device_, &si, nullptr, &plain_sampler_);
    if (r != VK_SUCCESS) return Fail("vkCreateSampler", r);
    si.compareEnable = VK_TRUE;
    si.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
    r = vkCreateSampler(device_, &si, nullptr, &compare_sampler_);
    if (r != VK_SUCCESS) return Fail("vkCreateSampler", r);

    VkImageCreateInfo lut{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    lut.imageType = VK_IMAGE_TYPE_2D;
    lut.format = kColorFormat;
    lut.extent = {256, 1, 1};
    lut.mipLevels = 1;
    lut.arrayLayers = 1;
    lut.samples = VK_SAMPLE_COUNT_1_BIT;
    lut.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!MakeImage(lut_, lut, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT))
        return Fail("the gamma lookup could not be made");
    VkSamplerCreateInfo ss{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    ss.magFilter = ss.minFilter = VK_FILTER_LINEAR;
    ss.addressModeU = ss.addressModeV = ss.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    r = vkCreateSampler(device_, &ss, nullptr, &screen_sampler_);
    if (r != VK_SUCCESS) return Fail("vkCreateSampler", r);
    ss.magFilter = ss.minFilter = VK_FILTER_NEAREST;
    r = vkCreateSampler(device_, &ss, nullptr, &point_sampler_);
    if (r != VK_SUCCESS) return Fail("vkCreateSampler", r);
    return true;
}

bool VkBackend::CreateDummy(Image& im, VkImageType type, VkImageViewType view, VkFormat fmt, uint32_t layers) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    bool depth = fmt == depth_fmt_;
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.flags = view == VK_IMAGE_VIEW_TYPE_CUBE ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
    ci.imageType = type;
    ci.format = fmt;
    ci.extent = {1, 1, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = layers;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!MakeImage(im, ci, view, depth ? VK_IMAGE_ASPECT_DEPTH_BIT : VK_IMAGE_ASPECT_COLOR_BIT)) return false;
    VkCommandBuffer cb = Cmd();
    if (!cb) return false;
    VkImageSubresourceRange range{VkImageAspectFlags(depth ? VK_IMAGE_ASPECT_DEPTH_BIT | VK_IMAGE_ASPECT_STENCIL_BIT
                                                           : VK_IMAGE_ASPECT_COLOR_BIT),
                                  0, 1, 0, layers};
    Barrier(im.image, range, im.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    if (depth) {
        VkClearDepthStencilValue v{1.0f, 0};
        vkCmdClearDepthStencilImage(cb, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &v, 1, &range);
    } else {
        VkClearColorValue v{};
        vkCmdClearColorImage(cb, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &v, 1, &range);
    }
    Barrier(im.image, range, im.layout,
            depth ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return true;
}

// an image with its own memory and one view; view_aspect: what the view reads
bool VkBackend::MakeImage(Image& im, const VkImageCreateInfo& ci, VkImageViewType view, VkImageAspectFlags view_aspect, bool device_local_only) {
    g_perf.img_creates++;
    g_perf.mem_allocs++;
    VkResult r = vkCreateImage(device_, &ci, nullptr, &im.image);
    if (r != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, im.image, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    if (!FindMemory(req.memoryTypeBits, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, ai.memoryTypeIndex) &&
        (device_local_only || !FindMemory(req.memoryTypeBits, 0, ai.memoryTypeIndex))) {
        DestroyImage(im);
        return false;
    }
    r = vkAllocateMemory(device_, &ai, nullptr, &im.memory);
    if (r == VK_SUCCESS) r = vkBindImageMemory(device_, im.image, im.memory, 0);
    if (r == VK_SUCCESS) {
        VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        vi.image = im.image;
        vi.viewType = view;
        vi.format = ci.format;
        vi.subresourceRange = {view_aspect, 0, ci.mipLevels, 0, ci.arrayLayers};
        r = vkCreateImageView(device_, &vi, nullptr, &im.view);
    }
    if (r != VK_SUCCESS) {
        DestroyImage(im);
        return false;
    }
    im.levels = ci.mipLevels;
    im.layers = ci.arrayLayers;
    im.w = ci.extent.width;
    im.h = ci.extent.height;
    im.layout = VK_IMAGE_LAYOUT_UNDEFINED;
    return true;
}

void VkBackend::DestroyImage(Image& im) {
    ForgetFramebuffers(im.view);
    if (im.view0) vkDestroyImageView(device_, im.view0, nullptr);
    if (im.view) vkDestroyImageView(device_, im.view, nullptr);
    if (im.image) vkDestroyImage(device_, im.image, nullptr);
    if (im.memory) vkFreeMemory(device_, im.memory, nullptr);
    im = Image{};
}

// an image destroyed once the frames in flight are done with it
void VkBackend::Retire(Image& im) {
    if (im.image) frames_[frame_].garbage.push_back(im);
    im = Image{};
}

void VkBackend::Barrier(VkImage image, const VkImageSubresourceRange& range, VkImageLayout& cur, VkImageLayout want) {
    EndRendering();
    VkCommandBuffer cb = Cmd();
    if (!cb || cur == want) return;
    auto perf_barrier = DrawClock::now();
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = VK_ACCESS_MEMORY_WRITE_BIT;
    b.dstAccessMask = VK_ACCESS_MEMORY_READ_BIT | VK_ACCESS_MEMORY_WRITE_BIT;
    b.oldLayout = cur;
    b.newLayout = want;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = range;
    vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr, 0,
                         nullptr, 1, &b);
    Recorded();
    cur = want;
    g_perf.barriers++;
    g_perf.v_barrier += PerfMs(perf_barrier);
}

// size bytes in this frame's upload ring; may_flush: when it is full, the uploads go on in the frame's next ring, or with none
// left the recorded work is finished first and the ring starts over (only safe before anything of the current draw sits in the ring)
bool VkBackend::Upload(VkDeviceSize size, VkDeviceSize align, bool may_flush, VkDeviceSize& off, uint8_t*& cpu) {
    if (!Cmd()) return false;
    g_perf.ring_calls++;
    g_perf.upload += size;
    VkDeviceSize at = (frames_[frame_].used + align - 1) & ~(align - 1);
    if (at + size > kUploadSize) {
        if (!may_flush || size > kUploadSize) return false;
        if (!NextRing()) {
            PerfScope perf_flush{g_perf.flush};
            g_perf.flushes++;
            Submit(true);
            if (!Cmd()) return false;
        }
        at = 0;
    }
    Frame& f = frames_[frame_];
    off = at;
    cpu = f.upload_cpu + at;
    f.used = at + size;
    return true;
}

VkShaderModule VkBackend::ShaderModule(uint64_t key, const std::string& hlsl, spirv::Stage stage, const char* entry) {
    auto it = modules_.find(key);
    if (it != modules_.end()) return it->second;
    PerfScope perf_compile{g_perf.compile};  // HLSL to SPIR-V and the module; the HLSL text is made by the caller
    g_perf.shaders++;
    std::vector<uint32_t> code;
    std::string error;
    VkShaderModule m = VK_NULL_HANDLE;
    if (!spirv::Compile(hlsl, entry, stage, code, error)) {
        LOG_FIRST(8, "vulkan: a %s shader did not compile: %s", stage == spirv::Stage::Vertex ? "vertex" : "pixel",
                  error.c_str());
    } else {
        VkShaderModuleCreateInfo ci{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        ci.codeSize = code.size() * 4;
        ci.pCode = code.data();
        if (vkCreateShaderModule(device_, &ci, nullptr, &m) != VK_SUCCESS) m = VK_NULL_HANDLE;
    }
    modules_[key] = m;  // a failure is remembered, not compiled again every draw
    return m;
}

// a stage's texture: a target the GPU drew (a copy when the draw draws into it), else the guest texture uploaded
void VkBackend::BindTexture(const State& s, int i, Target* rt, Target* ds, StageBind& sb, TexInfo& info) {
    info = {};
    sb = {};
    TextureDesc d;
    if (!s.textures[size_t(i)] || !Describe(s.textures[size_t(i)], d)) return;
    const FormatInfo& fi = Format(d.format);
    info.kind = TextureKind(d);
    info.rect = d.linear;
    sb.width = sb.bound_w = d.width;
    sb.height = sb.bound_h = d.height;
    auto tit = targets_.find(SizedTargetKey(d.data, fi.depth, d.width, d.height));
    if (tit != targets_.end() && tit->second.gw == d.width && tit->second.gh == d.height && !d.cube && d.depth == 1 &&
        !fi.compressed) {
        Target& t = tit->second;
        if (&t == ds) return;  // the depth buffer being drawn with: not read, as D3D12 does
        ReadyRes(t);  // anti-aliasing: what the stage reads is the plain image, resolved from the twin
        info.kind = kTex2D;
        sb.target = true;
        if (t.depth) {
            info.shadow = (d.format == 0x2C || d.format == 0x30) ? 2 : 1;  // D16, LIN_D16
            ToLayout(t.image, true, t.layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
            sb.view = t.sample_view;
            sb.layout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL;
            return;
        }
        if (&t == rt) {
            // the console reads the pixels it is about to overwrite: the draw reads a copy
            if (!t.fb.image) {
                VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
                ci.imageType = VK_IMAGE_TYPE_2D;
                ci.format = kColorFormat;
                ci.extent = {t.w, t.h, 1};
                ci.mipLevels = 1;
                ci.arrayLayers = 1;
                ci.samples = VK_SAMPLE_COUNT_1_BIT;
                ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
                if (!MakeImage(t.fb, ci, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT)) return;
            }
            VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            ToLayout(t.image, false, t.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
            Barrier(t.fb.image, range, t.fb.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            // a copy of the target for this draw alone, recorded again for every draw that reads it: such a draw is never repeated
            read_own_target_ = true;
            Recorded();
            g_perf.copies++;
            VkImageCopy c{};
            c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
            c.extent = {t.w, t.h, 1};
            vkCmdCopyImage(Cmd(), t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.fb.image,
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
            Barrier(t.fb.image, range, t.fb.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            sb.view = t.fb.view;
            sb.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            return;
        }
        // a pass shrinking an upscaled target (the glow chain) averages each tap over a console texel (D3D12's kTexWide: BindTargetTexture),
        // else taps one console texel apart land on single pixels and skip the rest: exact at 2x, ghosting above it
        const float up = float(t.w) / float(t.gw);
        if (rt && up > kUpscaledMin && (t.gw > rt->gw || t.gh > rt->gh)) {
            sb.wide = up;
            info.flags |= kTexWide;
            LOG_FIRST(1, "vulkan: wide taps on a target read into a smaller one (%ux%u at %.2fx into %ux%u)", t.gw, t.gh, up, rt->gw, rt->gh);
        }
        ToLayout(t.image, false, t.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        sb.view = t.view;
        sb.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        return;
    }
    if (fi.depth) info.shadow = (d.format == 0x2C || d.format == 0x30) ? 2 : 1;
    if (fi.host == Host::None) return;
    sb.view = GuestTexture(s, i, d, fi, sb);
    sb.layout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    // no view: the stage reads the empty texture of its kind (Draw)
}

// a stage's palette (D3DPalette): where its colours are, the colours (256, fewer by the size code in the top two bits) and their hash
uint64_t ReadPalette(const State& s, int stage, uint32_t (&colours)[256], uint32_t& va) {
    uint32_t header = s.palettes[size_t(stage)];
    va = mem::VirtualFromPhysical(kernel::R32(header + 4));
    size_t bytes = (256u >> (kernel::R32(header) >> 30)) * sizeof(uint32_t);
    std::memcpy(colours, kernel::HostPtr(va), bytes);
    return Hash(colours, sizeof(uint32_t) * 256);
}

// a stage's palette as one value: where it is and what it holds
uint64_t PaletteValue(uint32_t va, uint64_t hash) { return Hash(&va, sizeof(va), hash); }

// the values of the stages in the mask, as one
uint64_t PaletteValues(const uint64_t (&value)[4], uint32_t stages) {
    uint64_t sig = 0;
    for (uint32_t i = 0; i < 4; i++)
        if ((stages >> i) & 1) sig = Hash(&value[i], sizeof(value[i]), sig + i + 1);
    return sig;
}

// the palettes of the stages in the mask as they are in memory now: the draw before's, which the next draw is compared with
uint64_t PalettesNow(const State& s, uint32_t stages) {
    uint64_t value[4] = {};
    for (int i = 0; i < 4; i++) {
        if (!((stages >> i) & 1) || !s.palettes[size_t(i)]) continue;
        uint32_t colours[256] = {}, va = 0;
        const uint64_t hash = ReadPalette(s, i, colours, va);
        value[i] = PaletteValue(va, hash);
    }
    return PaletteValues(value, stages);
}

// a texture in guest memory: made again when its layout changed, uploaded again when its bytes did
VkImageView VkBackend::GuestTexture(const State& s, int stage, const TextureDesc& d, const FormatInfo& fi, StageBind& sb) {
    // a P8 texture's colours
    uint32_t colours[256] = {};
    uint32_t pal_va = 0;
    uint64_t pal_hash = 0;
    if (d.format == 0x0B && s.palettes[size_t(stage)]) {
        pal_hash = ReadPalette(s, stage, colours, pal_va);
        pal_stages_ |= 1u << stage;
        stage_pal_[stage] = PaletteValue(pal_va, pal_hash);
    }
    uint64_t key = uint64_t(pal_va) << 32 | d.data;
    Tex& tx = textures_[key];
    // [graphics] generate_mips: a texture of one level gets the rest of a chain, made when it is uploaded
    const bool want_mips = app::Get().generate_mips && WantsGeneratedMips(d);
    bool same = tx.img.image && tx.d.format == d.format && tx.d.width == d.width && tx.d.height == d.height &&
                tx.d.depth == d.depth && tx.d.levels == d.levels && tx.d.cube == d.cube && tx.d.pitch == d.pitch &&
                tx.mips == want_mips;
    if (!same) {
        PerfScope perf_create{g_perf.create};
        g_perf.newtex++;
        Retire(tx.img);
        tx = Tex{};
        tx.d = d;
        bool bc = fi.compressed && !decode_bc_;  // a decoded texture is plain texels: no whole blocks to round up to
        uint32_t w = d.width, h = d.height;
        tx.levels = d.levels;
        tx.mips = want_mips;
        if (tx.mips) tx.levels = MipLevelCount(w, h);
        if (bc && ((w & 3) || (h & 3))) {
            w = (w + 3) & ~3u;
            h = (h + 3) & ~3u;
            tx.levels = 1;
        }
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.flags = d.cube ? VK_IMAGE_CREATE_CUBE_COMPATIBLE_BIT : 0;
        ci.imageType = d.depth > 1 ? VK_IMAGE_TYPE_3D : VK_IMAGE_TYPE_2D;
        ci.format = VkTextureFormat(fi.host, decode_bc_);
        ci.extent = {w, h, d.depth};
        ci.mipLevels = tx.levels;
        ci.arrayLayers = d.cube ? 6 : 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        VkImageViewType vt = d.cube ? VK_IMAGE_VIEW_TYPE_CUBE : d.depth > 1 ? VK_IMAGE_VIEW_TYPE_3D : VK_IMAGE_VIEW_TYPE_2D;
        if (!MakeImage(tx.img, ci, vt, VK_IMAGE_ASPECT_COLOR_BIT)) {
            LOG_FIRST(8, "vulkan: a %ux%u texture (format %X) could not be made", w, h, d.format);
            textures_.erase(key);
            return VK_NULL_HANDLE;
        }
        if (tx.mips) {
            // the chain's level 0 alone, for the draws that must not read the rest (2D pictures: see Draw)
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = tx.img.image;
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = ci.format;
            vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
            if (vkCreateImageView(device_, &vi, nullptr, &tx.img.view0) != VK_SUCCESS) {
                LOG_FIRST(4, "vulkan: a %ux%u texture's level 0 view could not be made", w, h);
                DestroyImage(tx.img);
                textures_.erase(key);
                return VK_NULL_HANDLE;
            }
        }
        tx.host_w = w;
        tx.host_h = h;
        tx.packable = !d.cube && d.depth == 1 && !d.linear && PackFormat(fi.host) != pack::Format::Unknown;
    }
    // change check once per frame: lock epochs plus the bytes (fonts the CPU draws into, hashed whole)
    if (tx.frame != presents_ + 1 || !same || tx.palette != pal_hash) {
        tx.frame = presents_ + 1;
        tx.palette = pal_hash;
        uint32_t total = TotalSize(d);
        const uint8_t* p = static_cast<const uint8_t*>(kernel::HostPtr(d.data));
        bool font_cache = (d.format == 0x19 || d.format == 0x1F) && total <= (1u << 20);
        auto perf_t = DrawClock::now();
        uint64_t sig = (font_cache ? Hash(p, total, total) : MemSig(d.data, total)) ^ DirtyEpoch(d.data) ^ pal_hash;
        g_perf.sig += PerfMs(perf_t);
        if (sig != tx.sig || !same) {
            PerfScope perf_up{g_perf.texup};
            g_perf.texups++;
            g_perf.texup_bytes += total;
            tx.sig = sig;
            if (tx.mips) (same ? mips_.remade : mips_.made)++;
            UploadTexture(tx, p, pal_va ? colours : nullptr);
        } else if (tx.packable && app::Get().texture_dump && !dumped_.count(tx.pack_hash)) {
            TexturePack(tx, p, pal_va ? colours : nullptr);  // dumping just turned on in the menu
        }
    }
    sb.bound_w = tx.host_w;
    sb.bound_h = tx.host_h;
    sb.view0 = tx.mips ? tx.img.view0 : VK_NULL_HANDLE;
    // dumping: the first screen space draw of each texture names its file, to find a HUD's pieces by
    if (tx.pack_hash && app::Get().texture_dump && g_screen_space_test && !hud_logged_.count(tx.pack_hash) &&
        g_screen_space_test(s)) {
        hud_logged_.insert(tx.pack_hash);
        LOGR("texture pack: drawn in 2D (HUD, menu, text): %s", pack::PngName(d.width, d.height, tx.pack_hash).c_str());
    }
    if (tx.pack_hash && app::Get().texture_replace && !g_pack_off) {
        if (!tx.repl_asked) {
            tx.repl_asked = true;
            tx.repl = PackImage(tx.pack_hash);
        }
        if (tx.repl) {
            sb.bound_w = tx.repl->w;
            sb.bound_h = tx.repl->h;
            sb.view0 = VK_NULL_HANDLE;  // the pack's picture is drawn as it is, with its own levels
            return tx.repl->view;
        }
    }
    return tx.img.view;
}

// the texture's contents hashed (with its format, size and a P8 texture's colours, as D3D12 does, so packs and dumps
// serve both): written to textures/dump with [textures] dump on, and a file of that name under textures/ drawn instead
void VkBackend::TexturePack(Tex& tx, const uint8_t* p, const uint32_t* colours) {
    const TextureDesc& d = tx.d;
    const bool dump = app::Get().texture_dump;
    if (!tx.packable || (!dump && !pack_lib_.Size())) return;
    uint64_t seed = uint64_t(d.format) | uint64_t(d.width) << 8 | uint64_t(d.height) << 24 | uint64_t(d.levels) << 40;
    uint64_t h = Hash(p, TotalSize(d), seed);
    if (colours) h = Hash(colours, 256 * sizeof(uint32_t), h);
    tx.pack_hash = h;
    if (!dump || !dumped_.insert(h).second) return;
    std::filesystem::path file = app::TextureDir() / "dump" / pack::PngName(d.width, d.height, h);
    std::error_code ec;
    if (std::filesystem::exists(file, ec)) return;
    // level 0 as decoded, rows tightly packed, as a PNG written on the pack thread
    pack::Format pf = PackFormat(Format(d.format).host);
    std::vector<uint8_t> px, rgba;
    uint32_t pitch = 0;
    DecodeLevel(d, 0, 0, p, colours, px, pitch);
    uint32_t rb = pack::RowBytes(pf, d.width), rows = pack::Rows(pf, d.height);
    std::vector<uint8_t> packed(size_t(rb) * rows);
    for (uint32_t y = 0; y < rows && size_t(y + 1) * pitch <= px.size(); y++)
        std::memcpy(&packed[size_t(y) * rb], &px[size_t(y) * pitch], std::min(rb, pitch));
    if (pack::ToRgba(pf, d.width, d.height, packed, rgba))
        pack::WritePngLater(file, d.width, d.height, std::move(rgba));
    else
        LOG_FIRST(4, "texture pack: %s is in a format a PNG does not take", file.filename().string().c_str());
}

// the pack's picture for these contents, loaded the first time it is asked for; null when there is none
const VkBackend::Image* VkBackend::PackImage(uint64_t hash) {
    auto [it, fresh] = pack_cache_.try_emplace(hash);
    if (fresh) {
        if (const std::filesystem::path* file = pack_lib_.Find(hash); file && !LoadPackImage(*file, it->second))
            LOGW("texture pack: %s is not a PNG or DDS file the renderer takes", file->string().c_str());
    }
    return it->second.image ? &it->second : nullptr;
}

// a PNG or DDS file into an image of its own size: a DDS file's mip levels, or ones made for a PNG
bool VkBackend::LoadPackImage(const std::filesystem::path& file, Image& out) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    pack::Image img;
    std::string ext = file.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), [](unsigned char c) { return char(std::tolower(c)); });
    if (!(ext == ".png" ? pack::ReadPng(file, img) : pack::ReadDds(file, img))) return false;
    const bool block = img.format != pack::Format::BGRA8 && img.format != pack::Format::RGBA8;
    if (block && ((img.width & 3) || (img.height & 3))) return false;  // BC level 0 must be whole blocks
    const VkFormat fmt = PackVkFormat(img.format);
    VkFormatProperties fp{};
    vkGetPhysicalDeviceFormatProperties(gpu_, fmt, &fp);
    if (!(fp.optimalTilingFeatures & VK_FORMAT_FEATURE_SAMPLED_IMAGE_BIT)) {
        LOGW("texture pack: this graphics card can't read %s's format", file.filename().string().c_str());
        return false;
    }
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = fmt;
    ci.extent = {img.width, img.height, 1};
    ci.mipLevels = uint32_t(img.levels.size());
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!MakeImage(out, ci, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT)) return false;
    VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, ci.mipLevels, 0, 1};
    const uint32_t block_h = block ? 4 : 1;
    for (uint32_t l = 0; l < ci.mipLevels; l++) {
        const uint32_t lw = std::max(img.width >> l, 1u), lh = std::max(img.height >> l, 1u);
        const uint32_t rb = pack::RowBytes(img.format, lw), rows = pack::Rows(img.format, lh);
        const std::vector<uint8_t>& level = img.levels[l];
        if (level.size() < size_t(rb) * rows) return false;
        // in bands that fit the upload ring, as a pack's picture may be larger than the whole of it
        const uint32_t band = std::max<uint32_t>(uint32_t(kUploadSize / 4 / rb), 1);
        for (uint32_t y = 0; y < rows; y += band) {
            const uint32_t n = std::min(rows - y, band);
            VkDeviceSize off;
            uint8_t* cpu;
            if (!Upload(VkDeviceSize(rb) * n, 16, true, off, cpu)) return false;
            std::memcpy(cpu, &level[size_t(y) * rb], size_t(n) * rb);
            VkBufferImageCopy c{};
            c.bufferOffset = off;
            c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, 0, 1};
            c.imageOffset = {0, int32_t(y * block_h), 0};
            c.imageExtent = {lw, std::min(lh - y * block_h, n * block_h), 1};
            // the upload may have finished the frame and begun another: barriers again in the new command buffer
            Barrier(out.image, all, out.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            vkCmdCopyBufferToImage(Cmd(), frames_[frame_].upload, out.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        }
    }
    Barrier(out.image, all, out.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    LOG_FIRST(16, "texture pack: %s, %ux%u, %u levels", file.filename().string().c_str(), img.width, img.height, ci.mipLevels);
    return true;
}

void VkBackend::UploadTexture(Tex& tx, const uint8_t* p, const uint32_t* colours) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    const TextureDesc& d = tx.d;
    const FormatInfo& fi = Format(d.format);
    VkImageSubresourceRange all{VK_IMAGE_ASPECT_COLOR_BIT, 0, tx.levels, 0, d.cube ? 6u : 1u};
    Barrier(tx.img.image, all, tx.img.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    std::vector<uint8_t> px;
    std::vector<std::vector<uint8_t>> chain;  // a generated chain's levels, from level 1 (tx.mips)
    for (uint32_t f = 0; f < (d.cube ? 6u : 1u); f++) {
        for (uint32_t l = 0; l < tx.levels; l++) {
            uint32_t pitch = 0;
            const bool blocks = fi.compressed && !decode_bc_;  // the level is uploaded as BC blocks, else as texels
            if (tx.mips && l > 0) {
                pitch = std::max(tx.host_w >> l, 1u) * 4;  // the level is a tightly packed 4 byte texel picture (gpu/mips.h)
            } else {
                DecodeLevel(d, l, f, p, colours, px, pitch);
                if (fi.compressed && decode_bc_) {
                    DecodeBcLevel(fi.host, std::max(tx.host_w >> l, 1u), std::max(tx.host_h >> l, 1u), std::max(d.depth >> l, 1u), px);
                    pitch = std::max(tx.host_w >> l, 1u) * 4;
                }
                if (tx.mips) {
                    auto perf_m = PerfClock::now();
                    BuildMipChain(px.data(), tx.host_w, tx.host_h, chain);
                    const double ms = PerfMs(perf_m);
                    mips_.ms += ms;
                    mips_.ms_max = std::max(mips_.ms_max, ms);
                    mips_.levels += chain.size();
                }
            }
            const std::vector<uint8_t>& lv = tx.mips && l > 0 ? chain[l - 1] : px;
            uint32_t lw = std::max(tx.host_w >> l, 1u), lh = std::max(tx.host_h >> l, 1u);
            uint32_t ld = std::max(d.depth >> l, 1u);
            // the copy's rows as Vulkan reads them: whole blocks for BC, texels otherwise
            uint32_t rows = blocks ? (lh + 3) / 4 : lh;
            uint32_t row_bytes = blocks ? ((lw + 3) / 4) * (fi.host == Host::BC1 ? 8u : 16u)
                                        : lw * (fi.host == Host::R16Unorm ? 2u : 4u);
            VkDeviceSize bytes = VkDeviceSize(row_bytes) * rows * ld;
            VkDeviceSize off;
            uint8_t* cpu;
            if (!Upload(bytes, 16, true, off, cpu)) {
                LOG_FIRST(4, "vulkan: a texture level of %llu bytes did not fit the upload ring",
                          (unsigned long long)bytes);
                return;
            }
            size_t src_rows = pitch ? lv.size() / pitch / ld : 0;
            for (uint32_t z = 0; z < ld; z++)
                for (uint32_t y = 0; y < rows; y++) {
                    uint8_t* dst = cpu + (size_t(z) * rows + y) * row_bytes;
                    if (y < src_rows) std::memcpy(dst, &lv[(size_t(z) * src_rows + y) * pitch], std::min(pitch, row_bytes));
                    else std::memset(dst, 0, row_bytes);
                }
            VkBufferImageCopy c{};
            c.bufferOffset = off;
            c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, l, f, 1};
            c.imageExtent = {lw, lh, ld};
            // the upload may have finished the frame and begun another: barriers again in the new command buffer
            Barrier(tx.img.image, all, tx.img.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
            g_perf.copies++;
            vkCmdCopyBufferToImage(Cmd(), frames_[frame_].upload, tx.img.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                                   &c);
        }
    }
    Barrier(tx.img.image, all, tx.img.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    tx.pack_hash = 0;
    tx.repl = nullptr;
    tx.repl_asked = false;
    TexturePack(tx, p, colours);
}

// D3DTEXF: 1 point, 2 linear, 3 anisotropic
// extra_bias: added to the mip bias (console_textures on a 3D draw)
VkSampler VkBackend::StageSampler(const State& s, int i, const TexInfo& info, bool target, float extra_bias) {
    const auto& t = s.tss[size_t(i)];
    auto lin = [](uint32_t f) { return f >= 2; };
    VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    si.magFilter = lin(t[kTssMagFilter]) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    si.minFilter = lin(t[kTssMinFilter]) ? VK_FILTER_LINEAR : VK_FILTER_NEAREST;
    uint32_t mip = t[kTssMipFilter];
    si.mipmapMode = mip == 2 ? VK_SAMPLER_MIPMAP_MODE_LINEAR : VK_SAMPLER_MIPMAP_MODE_NEAREST;
    si.addressModeU = VkAddress(t[kTssAddressU]);
    si.addressModeV = VkAddress(t[kTssAddressV]);
    si.addressModeW = VkAddress(t[kTssAddressW]);
    si.mipLodBias = Bits(t[kTssMipLodBias]) + (target ? 0.0f : app::Get().lod_bias) + extra_bias;
    si.minLod = float(t[kTssMaxMipLevel]);
    si.maxLod = mip ? VK_LOD_CLAMP_NONE : si.minLod;
    // Vulkan's border is one of three colours: the nearest of transparent black, opaque black, opaque white
    uint32_t bc = t[kTssBorderColor];
    si.borderColor = (bc >> 24) < 0x80 ? VK_BORDER_COLOR_FLOAT_TRANSPARENT_BLACK
                     : (bc & 0xFFFFFF) >= 0x808080 ? VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE
                                                   : VK_BORDER_COLOR_FLOAT_OPAQUE_BLACK;
    bool anisotropic = t[kTssMinFilter] == 3 || t[kTssMagFilter] == 3;
    uint32_t an = anisotropic ? std::max<uint32_t>(t[kTssMaxAnisotropy], 1) : 1;
    if (app::Get().aniso && lin(t[kTssMinFilter]) && mip && !info.shadow && !target) an = std::max(an, app::Get().aniso);
    if (an > 1 && anisotropy_) {
        si.anisotropyEnable = VK_TRUE;
        si.maxAnisotropy = float(std::min(an, 16u));
    }
    // smooth_2d: the bicubic taps need a linear sampler, on the top level as the taps read it
    if (info.flags & kTexSmooth) {
        si.magFilter = si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.anisotropyEnable = VK_FALSE;
    }
    if (info.shadow) {
        // the console tests texel OP r, Vulkan tests r OP texel: the order of the comparison swapped
        static const uint8_t swap[8] = {0, 4, 2, 6, 1, 5, 3, 7};
        si.compareEnable = VK_TRUE;
        si.compareOp = VkCompareOp(swap[VkCmp(s.rs[kRsShadowFunc])]);
        si.anisotropyEnable = VK_FALSE;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.maxLod = 0;
    }
    uint64_t key = Hash(&si, sizeof(si));
    auto it = samplers_.find(key);
    if (it != samplers_.end()) return it->second;
    VkSampler smp = VK_NULL_HANDLE;
    if (samplers_.size() >= 3000 || vkCreateSampler(device_, &si, nullptr, &smp) != VK_SUCCESS) {
        LOG_FIRST(2, "vulkan: sampler limit reached, a plain sampler is used");
        return info.shadow ? compare_sampler_ : plain_sampler_;
    }
    samplers_[key] = smp;
    return smp;
}

VkPipeline VkBackend::Pipeline(const PipeKey& k) {
    g_perf.pipe_lookups++;
    uint64_t key = Hash(&k, sizeof(k));
    auto it = pipelines_.find(key);
    if (it != pipelines_.end()) return it->second;
    PerfScope perf_pso{g_perf.pso};
    g_perf.psos++;

    VkPipelineShaderStageCreateInfo st[2]{};
    st[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, k.vs, "main", nullptr};
    st[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, k.ps, "main", nullptr};

    VkVertexInputBindingDescription vb[16]{};
    for (uint32_t b = 0; b < k.buffers; b++) vb[b] = {b, k.strides[b], VK_VERTEX_INPUT_RATE_VERTEX};
    VkVertexInputAttributeDescription va[16]{};
    uint32_t n = 0;
    for (uint32_t r = 0; r < 16; r++) {
        if (!((k.regs >> r) & 1)) continue;
        uint32_t e = k.elements[r];
        // locations in register order: glslang numbers the VIn (VRaw) members as declared, ascending registers
        va[n] = {n, (e >> 8) & 0xFF, VkVertexFormat(e & 0xFF), e >> 16};
        n++;
    }
    VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
    vi.vertexBindingDescriptionCount = k.buffers;
    vi.pVertexBindingDescriptions = vb;
    vi.vertexAttributeDescriptionCount = n;
    vi.pVertexAttributeDescriptions = va;

    VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
    ia.topology = k.topo == uint32_t(Topology::Points) ? VK_PRIMITIVE_TOPOLOGY_POINT_LIST
                  : k.topo == uint32_t(Topology::Lines)
                      ? (k.strip ? VK_PRIMITIVE_TOPOLOGY_LINE_STRIP : VK_PRIMITIVE_TOPOLOGY_LINE_LIST)
                      : (k.strip ? VK_PRIMITIVE_TOPOLOGY_TRIANGLE_STRIP : VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST);

    VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
    vp.viewportCount = 1;
    vp.scissorCount = 1;

    VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
    rs.polygonMode = k.fill == kFillWireframe && fill_lines_ ? VK_POLYGON_MODE_LINE : VK_POLYGON_MODE_FILL;
    rs.cullMode = k.cull ? VK_CULL_MODE_BACK_BIT : VK_CULL_MODE_NONE;
    // drawn through a viewport of negative height the picture stands as on D3D12, and so do the windings
    rs.frontFace = k.ccw ? VK_FRONT_FACE_COUNTER_CLOCKWISE : VK_FRONT_FACE_CLOCKWISE;
    rs.depthBiasEnable = (k.zbias || k.zslope) ? VK_TRUE : VK_FALSE;
    rs.depthBiasConstantFactor = float(k.zbias);
    rs.depthBiasSlopeFactor = k.zslope;
    rs.lineWidth = 1.0f;

    VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
    ms.rasterizationSamples = VkSampleCountFlagBits(std::max(k.samples, 1u));

    VkStencilOpState so{VkStencil(k.sfail), VkStencil(k.spass), VkStencil(k.szfail), VkCmp(k.sfunc), k.smask, k.swmask, 0};
    VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
    ds.depthTestEnable = k.zen;
    ds.depthWriteEnable = k.zen && k.zwrite;
    ds.depthCompareOp = k.zen ? VkCmp(k.zfunc) : VK_COMPARE_OP_ALWAYS;
    ds.stencilTestEnable = k.sten;
    ds.front = ds.back = so;

    VkPipelineColorBlendAttachmentState cb{};
    cb.blendEnable = k.blend;
    cb.srcColorBlendFactor = VkBlend(k.src, false);
    cb.dstColorBlendFactor = VkBlend(k.dst, false);
    cb.colorBlendOp = VkBlendOpOf(k.op);
    cb.srcAlphaBlendFactor = VkBlend(k.src, true);
    cb.dstAlphaBlendFactor = VkBlend(k.dst, true);
    cb.alphaBlendOp = VkBlendOpOf(k.op);
    cb.colorWriteMask = k.wmask;  // R G B A bits, as D3D12's
    VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
    bs.attachmentCount = k.has_rt ? 1 : 0;
    bs.pAttachments = &cb;

    VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR, VK_DYNAMIC_STATE_BLEND_CONSTANTS,
                            VK_DYNAMIC_STATE_STENCIL_REFERENCE};
    VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
    dy.dynamicStateCount = 4;
    dy.pDynamicStates = dyn;

    VkFormat color = kColorFormat;
    VkPipelineRenderingCreateInfoKHR ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};
    ri.colorAttachmentCount = k.has_rt ? 1 : 0;
    ri.pColorAttachmentFormats = &color;
    ri.depthAttachmentFormat = k.has_ds ? depth_fmt_ : VK_FORMAT_UNDEFINED;
    ri.stencilAttachmentFormat = k.has_ds ? depth_fmt_ : VK_FORMAT_UNDEFINED;

    VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
    if (dynamic_rendering_) {
        pi.pNext = &ri;
    } else {  // against a render pass of the attachments the draw has (compatible with the one BeginPass makes for them)
        pi.renderPass = RenderPassFor(k.has_rt ? kColorFormat : VK_FORMAT_UNDEFINED, k.has_ds ? depth_fmt_ : VK_FORMAT_UNDEFINED,
                                      std::max(k.samples, 1u), VK_ATTACHMENT_LOAD_OP_LOAD);
        if (!pi.renderPass) return VK_NULL_HANDLE;  // not remembered: tried again
    }
    pi.stageCount = 2;
    pi.pStages = st;
    pi.pVertexInputState = &vi;
    pi.pInputAssemblyState = &ia;
    pi.pViewportState = &vp;
    pi.pRasterizationState = &rs;
    pi.pMultisampleState = &ms;
    pi.pDepthStencilState = &ds;
    pi.pColorBlendState = &bs;
    pi.pDynamicState = &dy;
    pi.layout = draw_pipe_layout_;
    VkPipeline p = VK_NULL_HANDLE;
    VkResult r = vkCreateGraphicsPipelines(device_, pipe_cache_, 1, &pi, nullptr, &p);
    if (r != VK_SUCCESS) {
        LOG_FIRST(8, "vulkan: a pipeline could not be made (%s)", ResultName(r));
        p = VK_NULL_HANDLE;
    } else {
        NotePipelineMade();
    }
    pipelines_[key] = p;
    return p;
}

void VkBackend::Draw(const State& s, uint32_t prim, uint32_t start, uint32_t count, const uint8_t* indices) {
    if (lost_ || !device_) return;
    // the draw's total and its parts are timed with XBE_PERF only (d3d12.cpp's draw parts, filled in the same order of
    // the work: Vulkan places 2D after the constants are begun and uploads the geometry before the descriptors)
    // g_draw_same_state is relative to the draw the game made before this one, which may have stopped short (nothing to assemble, no
    // target): then what was remembered is not that draw's
    if (!draw_done_) rep_.Forget();
    draw_done_ = false;
    // the game's shadow fade quad, in place of which soft shadow edges draw its own passes (the draw is left unmade: draw_done_ stays false)
    if (fade_alpha_ && SoftShadowFade(s, count)) return;
    TopScope perf_draw{g_perf.draw, g_draw_timing};
    PartTimer part;
    DrawGap perf_gap{part};
    g_perf.draws++;
    if (g_draw_observer) g_draw_observer(s);
    const double perf_obs = part.Mark();
    g_perf.d_obs += perf_obs;
    Assembled& a = asm_;
    {
        auto perf_t = DrawClock::now();
        bool assembled = Assemble(s, prim, start, count, indices, a);
        g_perf.assemble += PerfMs(perf_t);
        g_perf.verts += a.vertex_count;
        g_perf.raw += a.vertices.empty();
        if (!assembled) return;
    }
    const bool line_quads = LinesToQuads(a);
    const bool points = a.topology == Topology::Points;
    if (points) LOG_FIRST(1, "vulkan: a point draw, size %g", Bits(s.rs[kRsPointSize]));
    // room for the draw's constants and vertices: a full ring gives way to the frame's next, or is finished and started over first. The command buffer is begun here, so
    // that the ring, the pool and what was remembered of them (the sets, the constants) are this frame's from here on
    if (!Cmd()) return;
    if (frames_[frame_].used > (frames_[frame_].ring ? kUploadSize - kUploadReserve : first_mark_) && !NextRing()) {
        PerfScope perf_flush{g_perf.flush};
        g_perf.flushes++;
        Submit(true);
        if (!Cmd()) return;
    }
    g_perf.d_pre += perf_obs + part.Mark();

    Target* rt = EnsureTarget(s.rt, false);
    Target* ds = s.rs[kRsZEnable] || s.rs[kRsStencilEnable] ? EnsureTarget(s.zs, true) : nullptr;
    if (rt && ds && (rt->w != ds->w || rt->h != ds->h)) ds = nullptr;
    if (!rt && !ds) return;
    if (rt && CpuWrote(*rt)) UploadTarget(*rt);
    g_perf.d_targets += part.Mark();

    // the repeat path (Direct3D 12's, vk_reuse.h): the same state as the draw before, in the same command buffer with nothing recorded
    // between them, on the same targets and with the same vertex layout, 2D placement and settings, is drawn with what that draw set:
    // pipeline, constants, set and dynamic state stay bound, and only the vertices and the draw call are recorded. The 2D placement
    // (fixed function on untransformed vertices) comes from the vertices, so it is worked out here when the draw before had one.
    // sh.quad: ClassifyShaders' test (and not for line quads and points)
    const bool quad = count <= kQuadVertices && !s.rs[kRsZEnable] && !line_quads && !points;
    float place_a = 1.0f, place_b = 0.0f;
    bool placed = false;
    if (reuse_ && g_ortho_place && rep_.fixed_transform()) {
        auto perf_ortho = DrawClock::now();
        float x0, x1, y0, y1;
        if (OrthoExtent(s, start, count, indices, x0, x1, y0, y1) && !g_ortho_place(s, x0, x1, y0, y1, place_a, place_b)) {
            place_a = 1.0f;
            place_b = 0.0f;
        }
        placed = true;
        g_perf.d_ortho += PerfMs(perf_ortho);
    }
    vkreuse::Draw now;
    now.rt = rt;
    now.ds = ds;
    now.shape = vkreuse::Shape::Of(a, quad, line_quads, points, place_a, place_b);
    now.settings = ReadSettings();
    // the colours of the palettes the draw before had, as they are now (a palette is written with no call of the game's)
    // (only when a repeat could follow: the read is up to 1 KB a stage)
    if (const uint32_t stages = reuse_ && g_draw_same_state ? rep_.palette_stages() : 0) {
        now.settings.palette_stages = stages;
        now.settings.palettes = PalettesNow(s, stages);
    }
    {
        now.rec = rec_;
        now.gen = gen_;
        now.rendering = rendering_ && render_rt_ == rt && render_ds_ == ds;
        const vkreuse::Why why = rep_.Check(reuse_, g_draw_same_state, now);
        g_perf.why[size_t(why)]++;
        if (why == vkreuse::Why::Taken) {
            draw_done_ = RepeatDraw(a);
            g_perf.d_geo += part.Mark();
            return;
        }
    }
    rep_.Forget();  // set again when this draw has gone to its end
    read_own_target_ = false;
    pal_stages_ = 0;

    // vertex shader
    ShaderChoice sh = ClassifyShaders(s, a, count);
    g_perf.pretransformed += a.pretransformed;
    g_perf.programs += sh.prog;
    if (line_quads || points) sh.quad = false;
    now.shape.quad = sh.quad;  // the truth, for the next draw to compare with
    if (sh.prog) EnsureProgramHash(s);
    sh.vkey = VertexKey(s, a, sh);
    if (points) sh.vkey ^= 0x706F696E74ull;  // a separate shader, which also writes the size
    VkShaderModule vs = VK_NULL_HANDLE;
    {
        auto it = modules_.find(sh.vkey);
        if (it != modules_.end()) {
            vs = it->second;
        } else {
            std::string src = VertexHlsl(s, a, sh);
            if (sh.quad) src = QuadHlsl(std::move(src));
            if (points) src = PointHlsl(std::move(src));
            vs = ShaderModule(sh.vkey, src, spirv::Stage::Vertex);
        }
    }
    g_perf.d_vs += part.Mark();

    // stage textures (uploads and copies end the rendering), then the pixel shader made for them
    StageBind sb[4];
    TexInfo info[4];
    auto perf_bind = DrawClock::now();
    for (int i = 0; i < 4; i++) BindTexture(s, i, rt, ds, sb[i], info[i]);
    const bool two_d = g_screen_space_test && g_screen_space_test(s);
    const float lines = scale_ * float(guest_h_);
    // HUD sharpening: with [graphics] sharpening on, the pictures of 2D draws are sharpened at their own texel size, more
    // the larger they are drawn (40% per 480 lines past the first 480, up to 90%)
    float hud = 0;
    if (two_d && app::Get().sharpening && !g_sharpen_off && !g_movie) hud = std::clamp(0.4f * (lines / 480.0f - 1.0f), 0.0f, 0.9f);
    // smooth_2d: a 2D picture the game reads unfiltered (point), as menus and HUD pictures often are, turns to blocks once
    // the frame is drawn larger than the console's; it is upscaled bicubic instead (and not sharpened as well)
    const bool smooth = two_d && app::Get().smooth_2d && !g_movie && lines > 1.2f * 480.0f;
    float sharp[4] = {};
    for (int i = 0; i < 4 && (smooth || hud > 0); i++) {
        TexInfo& t = info[i];
        if (!sb[i].view || sb[i].target || t.kind != kTex2D || t.shadow) continue;
        // linear (rect) pictures too: their coordinates reach the taps already divided by the size
        if (smooth && s.tss[size_t(i)][kTssMagFilter] < 2) {
            LOG_FIRST(1, "vulkan: smooth 2D pictures on (%.0f lines)", lines);
            t.flags |= kTexSmooth;
            // an alpha-only picture (A8, swizzled or linear) is a font: its letters keep a crisp edge
            TextureDesc td;
            if (Describe(s.textures[size_t(i)], td) && (td.format == 0x19 || td.format == 0x1F)) t.flags |= kTexCrisp;
        } else if (hud > 0 && !t.rect) {
            LOG_FIRST(1, "vulkan: sharper HUD on (%.0f%% at %.0f lines)", hud * 100, lines);
            t.flags |= kTexSharp;
            sharp[i] = hud;
        }
    }
    g_perf.bind += PerfMs(perf_bind);
    g_perf.d_tex += part.Mark();
    PixelKey pk = MakePixelKey(s, info);
    pk.quad = sh.quad;
    uint64_t pkey = Hash(&pk, sizeof(pk)) ^ kPixelKeySalt;
    VkShaderModule ps = VK_NULL_HANDLE;
    {
        auto it = modules_.find(pkey);
        ps = it != modules_.end() ? it->second : ShaderModule(pkey, PixelHlsl(pk), spirv::Stage::Pixel);
    }
    g_perf.d_ps += part.Mark();
    if (!vs || !ps) return;

    // pipeline
    PipeKey k{};
    k.vs = vs;
    k.ps = ps;
    k.regs = a.regs;
    for (int r = 0; r < 16; r++)
        if ((a.regs >> r) & 1) {
            const VertexElement& e = a.elements[size_t(r)];
            k.elements[r] = e.format | uint32_t(e.buffer) << 8 | uint32_t(e.offset) << 16;
            if (VkVertexFormat(e.format) == VK_FORMAT_UNDEFINED) {
                LOG_FIRST(4, "vulkan: vertex format %u has no Vulkan format yet", e.format);
                return;
            }
        }
    k.buffers = a.buffer_count;
    for (uint32_t b = 0; b < a.buffer_count; b++) k.strides[b] = a.buffers[b].stride;
    k.topo = uint32_t(a.topology);
    k.strip = a.strip;
    k.has_rt = rt != nullptr;
    k.has_ds = ds != nullptr;
    k.samples = UseMs(rt, ds) ? samples_ : 1;  // anti-aliasing: BeginRendering draws into the twins under the same rule
    k.render_pass = dynamic_rendering_ ? 0 : 1;
    k.blend = SimpleState(s, kMBlendEnable) != 0;
    if (k.blend) {
        k.src = SimpleState(s, kMSrcBlend);
        k.dst = SimpleState(s, kMDestBlend);
        k.op = SimpleState(s, kMBlendOp);
    }
    uint32_t cw = SimpleState(s, kMColorWriteEnable);
    k.wmask = ((cw >> 16) & 1) | ((cw >> 8) & 1) << 1 | (cw & 1) << 2 | ((cw >> 24) & 1) << 3;
    if (ds) {
        k.zen = s.rs[kRsZEnable] != 0;
        if (k.zen) {
            k.zwrite = SimpleState(s, kMZWriteEnable) != 0;
            k.zfunc = SimpleState(s, kMZFunc);
        }
        k.sten = s.rs[kRsStencilEnable] != 0;
        if (k.sten) {
            k.sfunc = SimpleState(s, kMStencilFunc);
            k.smask = SimpleState(s, kMStencilMask) & 0xFF;
            k.swmask = SimpleState(s, kMStencilWriteMask) & 0xFF;
            k.sfail = s.rs[kRsStencilFail];
            k.szfail = SimpleState(s, kMStencilZFail);
            k.spass = SimpleState(s, kMStencilPass);
        }
        // a shader's own depth takes no pipeline bias: pk.wdepth passes it in the constants below
        if (a.topology == Topology::Triangles && !line_quads && SimpleState(s, kMSolidOffsetEnable) && !pk.wdepth) {
            k.zbias = int32_t(std::lround(Bits(SimpleState(s, kMDepthOffset)) * kDepth24Max / s.zscale));
            // the slope is per console pixel, and an upscaled target's pixels are smaller
            k.zslope = Bits(SimpleState(s, kMSlopeScale)) * float(ds->w) / float(ds->gw);
        }
    }
    uint32_t cull = s.rs[kRsCullMode];
    k.cull = cull != 0 && a.topology == Topology::Triangles && !line_quads;
    k.ccw = cull == kCullCw;
    k.fill = s.rs[kRsFillMode];
    VkPipeline pipe = Pipeline(k);
    g_perf.d_pipe += part.Mark();
    if (!pipe) return;
    if (g_draw_timing) {  // the draw like the one before (counted with XBE_PERF only: it keeps the last draw's constants)
        LastDraw& l = last_draw_;
        g_perf.same_pso += l.valid && l.pipe == pipe;
    }

    // constants: b0 the vertex registers, b1 DrawConstants
    uint32_t gw, gh;
    SurfaceSize(rt ? s.rt : s.zs, gw, gh);
    DrawConstants c{};
    c.surf[0] = float(gw);
    c.surf[1] = float(gh);
    c.surf[2] = 1.0f / s.zscale;
    Color(s.rs[kRsFogColor], c.fog_color);
    c.misc[0] = float(SimpleState(s, kMAlphaRef) & 0xFF);
    c.misc[1] = SimpleState(s, kMAlphaTestEnable) ? float(VkCmp(SimpleState(s, kMAlphaFunc))) : 7.0f;
    c.misc[2] = float(VkCmp(s.rs[kRsShadowFunc]));
    c.misc[3] = s.rs[kRsSpecularEnable] ? 1.0f : 0.0f;
    FillFogConstants(s, sh.prog, c);
    FillCombinerConstants(s, c);
    c.widen[0] = sh.prog ? g_program_widen.load() : 0.0f;
    if (ds && pk.wdepth && a.topology == Topology::Triangles && !line_quads && SimpleState(s, kMSolidOffsetEnable)) {
        c.widen[2] = Bits(SimpleState(s, kMDepthOffset)) / s.zscale;
        c.widen[3] = Bits(SimpleState(s, kMSlopeScale)) * float(ds->w) / float(ds->gw);
    }
    // console pixels to ours. Only D3DRS_POINTSIZE: no sprites, no size limits, no scaling by distance
    if (points) c.widen[1] = std::min(std::max(Bits(s.rs[kRsPointSize]), 1.0f) * scale_, point_max_);
    for (int i = 0; i < 4; i++) {
        if (s.textures[size_t(i)]) {
            c.texsize[i][0] = float(sb[i].width);
            c.texsize[i][1] = float(sb[i].height);
            if (info[i].flags & (kTexSharp | kTexSmooth)) {
                c.spread[i][0] = 1.0f / float(std::max(sb[i].bound_w, 1u));
                c.spread[i][1] = 1.0f / float(std::max(sb[i].bound_h, 1u));
                c.spread[i][2] = sharp[i];
            }
            // the console samples pixels at integer positions: targets are read half a texel back, as on D3D12
            if (sb[i].target && !(info[i].flags & kTexExact)) {
                c.texsize[i][2] = -0.5f / float(sb[i].width);
                c.texsize[i][3] = -0.5f / float(sb[i].height);
                // a 3 console texel box per tap keeps the console chain's glow width and brightness (D3D12's FillTexelConstants)
                if (sb[i].wide > 0) {
                    const float n = std::ceil(kGlowBoxTexels * sb[i].wide * 0.5f);
                    c.spread[i][0] = kGlowBoxTexels / (n * float(sb[i].width));
                    c.spread[i][1] = kGlowBoxTexels / (n * float(sb[i].height));
                    c.spread[i][2] = n;
                }
            }
        }
        const auto& t = s.tss[size_t(i)];
        c.bump[i][0] = Bits(t[kTssBumpEnvMat00]);
        c.bump[i][1] = Bits(t[kTssBumpEnvMat01]);
        c.bump[i][2] = Bits(t[kTssBumpEnvMat10]);
        c.bump[i][3] = Bits(t[kTssBumpEnvMat11]);
        c.bumpl[i][0] = Bits(t[kTssBumpEnvLScale]);
        c.bumpl[i][1] = Bits(t[kTssBumpEnvLOffset]);
    }
    if (sh.fixed_transform) {
        float pa = place_a, pb = place_b;  // worked out above when the draw before had one
        if (g_ortho_place && !placed) {
            auto perf_ortho = DrawClock::now();
            float x0, x1, y0, y1;
            pa = 1.0f;
            pb = 0.0f;
            if (OrthoExtent(s, start, count, indices, x0, x1, y0, y1) && !g_ortho_place(s, x0, x1, y0, y1, pa, pb)) {
                pa = 1.0f;
                pb = 0.0f;
            }
            g_perf.d_ortho += PerfMs(perf_ortho);
        }
        FillTransformConstants(s, {gw, gh}, c, pa, pb);
        FillLightConstants(s, sh.fk, c);
        now.shape.place_a = pa;  // what the next draw's is compared with: the one this was drawn with
        now.shape.place_b = pb;
    } else {
        // no 2D placement: the one worked out above (for the draw before) isn't this draw's, and a next draw like this one, which
        // works out none, has 1 and 0
        now.shape.place_a = 1.0f;
        now.shape.place_b = 0.0f;
    }
    // both blocks go to the ring, unless the draw before's were the same bytes in this ring: then its place is used
    uint64_t vc_off = 0, dc_off = 0;
    bool vc_same = false, dc_same = false;
    {
        auto perf_cmp = DrawClock::now();
        const bool track = reuse_consts_ || g_draw_timing;
        auto room = [this](size_t n) {
            return [this, n](uint64_t& off, uint8_t*& cpu) {
                VkDeviceSize at;
                if (!Upload(n, ubo_align_, false, at, cpu)) return false;
                off = at;
                return true;
            };
        };
        const bool fitted =
            vsc_cache_.Resolve(s.vsc.data(), sizeof(s.vsc), rec_, reuse_consts_, track, room(sizeof(s.vsc)), vc_off, vc_same) &&
            dc_cache_.Resolve(&c, sizeof(c), rec_, reuse_consts_, track, room(sizeof(c)), dc_off, dc_same);
        g_perf.d_cmp += PerfMs(perf_cmp);
        if (!fitted) {
            LOG_FIRST(2, "vulkan: a draw's constants did not fit the upload ring");
            return;
        }
    }
    g_perf.vsc_reused += vc_same && reuse_consts_;
    g_perf.dc_reused += dc_same && reuse_consts_;
    if (g_draw_timing) {
        g_perf.same_vsc += vc_same;
        g_perf.same_dc += dc_same;
    }
    g_perf.d_consts += part.Mark();

    // geometry into the ring
    VkDeviceSize vb_off[16];
    for (uint32_t b = 0; b < a.buffer_count; b++) {
        uint8_t* cpu;
        if (!Upload(a.buffers[b].bytes, 16, false, vb_off[b], cpu)) {
            LOG_FIRST(2, "vulkan: a draw's vertices did not fit the upload ring");
            return;
        }
        std::memcpy(cpu, a.buffers[b].src, a.buffers[b].bytes);
    }
    VkDeviceSize ib_off = 0;
    if (a.index_count) {
        uint32_t ibytes = a.index_count * (a.index16 ? 2 : 4);
        uint8_t* cpu;
        if (!Upload(ibytes, 4, false, ib_off, cpu)) {
            LOG_FIRST(2, "vulkan: a draw's indices did not fit the upload ring");
            return;
        }
        std::memcpy(cpu, a.index_src, ibytes);
    }
    g_perf.d_geo += part.Mark();

    // descriptors: a set holds the views and the samplers, the constants it reads are the offsets it is bound with; the set of the draw
    // before, or one this frame made, when it holds the same
    Frame& f = frames_[frame_];
    VkDescriptorImageInfo imgs[4], smps[4];
    // console_textures: a 3D draw's textures one mip level softer per doubling of the console's 480 lines, so they show the
    // detail they had on a TV (2D pictures, render targets and the shadow maps keep theirs)
    const float softer = app::Get().console_textures && lines > 480.0f && !two_d ? std::log2(lines / 480.0f) : 0.0f;
    vkreuse::SetKey set_key;
    // generated mip levels are for the world: a 2D draw (the game's own test, or any pretransformed draw) reads level 0 alone, as
    // it did before, whatever the render resolution makes of the picture's size (a HUD at 50% would otherwise read level 1)
    const bool flat = two_d || a.pretransformed;
    for (int i = 0; i < 4; i++) {
        VkImageView view = sb[i].view;
        VkImageLayout layout = sb[i].layout;
        if (view && sb[i].view0) {
            if (flat) {
                view = sb[i].view0;
                mips_.flat++;
            } else {
                mips_.full++;
                mips_.full_filtered += s.tss[size_t(i)][kTssMipFilter] != 0;
            }
        }
        if (!view) {
            const Image& dm = info[i].shadow ? dummy_[3] : info[i].kind == kTexCube ? dummy_[1]
                                                         : info[i].kind == kTex3D   ? dummy_[2]
                                                                                    : dummy_[0];
            view = dm.view;
            layout = dm.layout;
        }
        imgs[i] = {VK_NULL_HANDLE, view, layout};
        smps[i] = {StageSampler(s, i, info[i], sb[i].target, sb[i].target || info[i].shadow ? 0.0f : softer), VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
        set_key.h[i] = HandleNumber(view);
        set_key.h[4 + i] = HandleNumber(smps[i].sampler);
        set_key.h[8 + i] = uint64_t(layout);
    }
    auto make_set = [&](const vkreuse::SetKey&) -> VkDescriptorSet {
        VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dai.descriptorPool = f.sets;
        dai.descriptorSetCount = 1;
        dai.pSetLayouts = &draw_set_layout_;
        VkDescriptorSet made = VK_NULL_HANDLE;
        if (vkAllocateDescriptorSets(device_, &dai, &made) != VK_SUCCESS) return VK_NULL_HANDLE;
        // the constants: the whole ring, read from the offset each bind gives
        VkDescriptorBufferInfo bufs[2] = {{f.upload, 0, sizeof(s.vsc)}, {f.upload, 0, sizeof(DrawConstants)}};
        VkWriteDescriptorSet w[10]{};
        for (uint32_t i = 0; i < 2; i++) {
            w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w[i].dstSet = made;
            w[i].dstBinding = i;
            w[i].descriptorCount = 1;
            w[i].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER_DYNAMIC;
            w[i].pBufferInfo = &bufs[i];
        }
        for (uint32_t i = 0; i < 4; i++) {
            w[2 + i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w[2 + i].dstSet = made;
            w[2 + i].dstBinding = 8 + i;
            w[2 + i].descriptorCount = 1;
            w[2 + i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
            w[2 + i].pImageInfo = &imgs[i];
            w[6 + i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
            w[6 + i].dstSet = made;
            w[6 + i].dstBinding = 16 + i;
            w[6 + i].descriptorCount = 1;
            w[6 + i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
            w[6 + i].pImageInfo = &smps[i];
        }
        vkUpdateDescriptorSets(device_, 10, w, 0, nullptr);
        g_perf.set_allocs++;
        g_perf.set_writes += 10;
        return made;
    };
    vkreuse::SetHit set_hit;
    const VkDescriptorSet set = f.set_cache.Resolve(set_key, reuse_, make_set, set_hit);
    if (!set) {
        LOG_FIRST(2, "vulkan: the frame ran out of descriptor sets (more than %u draws)", kSetsPerFrame);
        return;
    }
    g_perf.set_last += set_hit == vkreuse::SetHit::Last;
    g_perf.set_frame += set_hit == vkreuse::SetHit::Frame;
    if (g_draw_timing) {
        LastDraw& l = last_draw_;
        bool same_views = l.valid;
        for (int i = 0; i < 4; i++) same_views = same_views && l.views[i] == imgs[i].imageView && l.samplers[i] == smps[i].sampler;
        g_perf.same_views += same_views;
        for (int i = 0; i < 4; i++) {
            l.views[i] = imgs[i].imageView;
            l.samplers[i] = smps[i].sampler;
        }
    }
    double perf_desc = part.Mark();
    g_perf.v_desc += perf_desc;
    g_perf.d_views += perf_desc;

    // record: the targets, then the draw
    bool begun = BeginRendering(rt, ds);
    double perf_begin = part.Mark();
    g_perf.v_begin += perf_begin;
    g_perf.d_views += perf_begin;
    if (!begun) return;
    VkCommandBuffer cb = Cmd();
    g_perf.pipe_changes += pipe != bound_pipe_;
    bound_pipe_ = pipe;
    if (reuse_ && bound_.Pipe(HandleNumber(pipe))) {
        g_perf.pipe_bind_skips++;
    } else {
        g_perf.pipe_binds++;
        vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
        bound_.BindPipe(HandleNumber(pipe));
    }
    const uint32_t dyn[2] = {uint32_t(vc_off), uint32_t(dc_off)};
    if (reuse_ && bound_.Set(HandleNumber(set), dyn[0], dyn[1])) {
        g_perf.set_bind_skips++;
    } else {
        g_perf.set_binds++;
        vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, draw_pipe_layout_, 0, 1, &set, 2, dyn);
        bound_.BindSet(HandleNumber(set), dyn[0], dyn[1]);
    }
    // the viewport covers the target (the guest viewport is in the shader), negative height to stand the picture up
    Target* size = rt ? rt : ds;
    VkViewport vp{0, float(size->h), float(size->w), -float(size->h), 0.0f, 1.0f};
    vkCmdSetViewport(cb, 0, 1, &vp);
    int32_t x0 = int32_t(s.viewport.x), y0 = int32_t(s.viewport.y);
    int32_t x1 = int32_t(s.viewport.x + s.viewport.w), y1 = int32_t(s.viewport.y + s.viewport.h);
    if (s.scissor_count) {
        x0 = std::max(x0, int32_t(s.scissors[0]));
        y0 = std::max(y0, int32_t(s.scissors[1]));
        x1 = std::min(x1, int32_t(s.scissors[2]));
        y1 = std::min(y1, int32_t(s.scissors[3]));
    }
    VkRect2D sc = ScaledRect(*size, x0, y0, x1, y1);
    if (!sc.extent.width || !sc.extent.height) return;
    vkCmdSetScissor(cb, 0, 1, &sc);
    float bf[4];
    Color(SimpleState(s, kMBlendColor), bf);
    vkCmdSetBlendConstants(cb, bf);
    vkCmdSetStencilReference(cb, VK_STENCIL_FACE_FRONT_AND_BACK, SimpleState(s, kMStencilRef) & 0xFF);
    g_perf.dyn_cmds += 4;
    double perf_state = part.Mark();
    g_perf.v_rec += perf_state;
    g_perf.d_views += perf_state;
    VkBuffer bufs16[16];
    for (uint32_t b = 0; b < a.buffer_count; b++) bufs16[b] = f.upload;
    if (a.buffer_count) {
        vkCmdBindVertexBuffers(cb, 0, a.buffer_count, bufs16, vb_off);
        g_perf.geo_binds++;
    }
    if (a.index_count) {
        vkCmdBindIndexBuffer(cb, f.upload, ib_off, a.index16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
        g_perf.geo_binds++;
        vkCmdDrawIndexed(cb, a.index_count, 1, 0, a.base_vertex, 0);
    } else {
        vkCmdDraw(cb, a.draw_count, 1, 0, 0);
    }
    double perf_call = part.Mark();
    g_perf.v_rec += perf_call;
    g_perf.d_geo += perf_call;
    if (g_draw_timing) {  // what the next draw is compared with
        last_draw_.pipe = pipe;
        last_draw_.valid = true;
    }
    // the draw went to its end: the next may repeat it, in this command buffer, if nothing else is recorded
    now.rec = rec_;
    now.gen = gen_;
    now.rendering = rendering_ && render_rt_ == rt && render_ds_ == ds;
    now.feedback = read_own_target_;
    now.fixed_transform = sh.fixed_transform;
    now.settings.palette_stages = pal_stages_;
    now.settings.palettes = PaletteValues(stage_pal_, pal_stages_);
    rep_.Remember(now);
    draw_done_ = true;
    last_prog_ = sh.prog;
    LOG_FIRST(1, "vulkan: the first draw was recorded");
    g_perf.d_tail += part.Mark();
}

// what a draw reads that the game's state does not hold and that can change between two draws (see vkreuse::Settings)
vkreuse::Settings VkBackend::ReadSettings() const {
    const app::Settings& a = app::Get();
    vkreuse::Settings r;
    r.scale = scale_;
    r.xmul = xmul_;
    r.fog_scale = g_fog_scale.load();
    r.widen = g_program_widen.load();
    r.lod_bias = a.lod_bias;
    r.aniso = a.aniso;
    r.samples = samples_;
    r.flags = uint32_t(a.sharpening != 0) | uint32_t(a.smooth_2d) << 1 | uint32_t(a.console_textures) << 2 |
              uint32_t(g_movie.load()) << 3 | uint32_t(g_sharpen_off.load()) << 4 | uint32_t(g_pack_off.load()) << 5 |
              uint32_t(a.texture_dump) << 6 | uint32_t(a.texture_replace) << 7;
    return r;
}

// the repeat path's draw: the vertices and indices into the ring, and the draw call, on the pipeline, set and dynamic state that the
// draw before left bound in this command buffer
bool VkBackend::RepeatDraw(const Assembled& a) {
    VkDeviceSize vb_off[16];
    for (uint32_t b = 0; b < a.buffer_count; b++) {
        uint8_t* cpu;
        if (!Upload(a.buffers[b].bytes, 16, false, vb_off[b], cpu)) {
            LOG_FIRST(2, "vulkan: a draw's vertices did not fit the upload ring");
            return false;
        }
        std::memcpy(cpu, a.buffers[b].src, a.buffers[b].bytes);
    }
    VkDeviceSize ib_off = 0;
    if (a.index_count) {
        uint32_t ibytes = a.index_count * (a.index16 ? 2 : 4);
        uint8_t* cpu;
        if (!Upload(ibytes, 4, false, ib_off, cpu)) {
            LOG_FIRST(2, "vulkan: a draw's indices did not fit the upload ring");
            return false;
        }
        std::memcpy(cpu, a.index_src, ibytes);
    }
    VkCommandBuffer cb = Cmd();
    const VkBuffer ring = frames_[frame_].upload;
    VkBuffer bufs16[16];
    for (uint32_t b = 0; b < a.buffer_count; b++) bufs16[b] = ring;
    if (a.buffer_count) {
        vkCmdBindVertexBuffers(cb, 0, a.buffer_count, bufs16, vb_off);
        g_perf.geo_binds++;
    }
    if (a.index_count) {
        vkCmdBindIndexBuffer(cb, ring, ib_off, a.index16 ? VK_INDEX_TYPE_UINT16 : VK_INDEX_TYPE_UINT32);
        g_perf.geo_binds++;
        vkCmdDrawIndexed(cb, a.index_count, 1, 0, a.base_vertex, 0);
    } else {
        vkCmdDraw(cb, a.draw_count, 1, 0, 0);
    }
    g_perf.tex_skipped++;
    g_perf.pretransformed += a.pretransformed;
    g_perf.programs += last_prog_;
    if (g_draw_timing) {  // a repeat is every one of these by definition
        g_perf.same_pso++;
        g_perf.same_views++;
        g_perf.same_vsc++;
        g_perf.same_dc++;
    }
    return true;
}

// ---- render scale

void VkBackend::PickScale() {
    scale_ = app::RenderScale(guest_h_);
    xmul_ = 1.0f;
    if (g_wide_targets && guest_h_ && std::fabs(float(guest_w_) / float(guest_h_) - 4.0f / 3.0f) <= 0.01f)
        xmul_ = std::max(1.0f, app::FrameAspect() / (4.0f / 3.0f));
}

// the menu changed the render scale (or the window's height did) or the anti-aliasing: every target is made again at the new size, with
// its twin
bool VkBackend::ScaleChanged() {
    float s = scale_, x = xmul_;
    const uint32_t n = samples_;
    PickScale();
    // a count that did not fit is tried again once the setting or the size changes
    if (app::Get().msaa != ms_asked_ || s != scale_ || x != xmul_) {
        ms_asked_ = app::Get().msaa;
        ms_cap_ = 8;
    }
    samples_ = PickSamples();  // the menu's anti-aliasing: the twins are made again with the targets
    if (s == scale_ && x == xmul_ && n == samples_) return false;
    Submit(true);
    vkDeviceWaitIdle(device_);
    for (auto& [key, t] : targets_) DestroyTarget(t);
    targets_.clear();
    LOGR("vulkan: render scale %.3f (%.2f across), anti-aliasing %ux: targets made again", scale_, scale_ * xmul_, samples_);
    return true;
}

bool VkBackend::EnsureScratch(uint32_t w, uint32_t h) {
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    if (scratch_.image && scratch_w_ == w && scratch_h_ == h) return true;
    Retire(scratch_);
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = kColorFormat;
    ci.extent = {w, h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
    if (!MakeImage(scratch_, ci, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT)) return false;
    scratch_w_ = w;
    scratch_h_ = h;
    return true;
}

VkRect2D VkBackend::ScaledRect(const Target& t, int32_t x0, int32_t y0, int32_t x1, int32_t y1) {
    float sx = float(t.w) / float(std::max(t.gw, 1u)), sy = float(t.h) / float(std::max(t.gh, 1u));
    auto cx = [&](int32_t v) { return std::clamp<int32_t>(int32_t(std::lround(float(v) * sx)), 0, int32_t(t.w)); };
    auto cy = [&](int32_t v) { return std::clamp<int32_t>(int32_t(std::lround(float(v) * sy)), 0, int32_t(t.h)); };
    int32_t a = cx(x0), b = cy(y0), c = cx(x1), d = cy(y1);
    if (c <= a || d <= b) return {{0, 0}, {0, 0}};
    return {{a, b}, {uint32_t(c - a), uint32_t(d - b)}};
}

// ---- copies and read-backs

// a lock alone proves nothing (reads lock too): only changed bytes mean the CPU wrote the target's memory
bool VkBackend::CpuWrote(Target& t) {
    if (t.depth) return false;
    uint64_t e = DirtyEpoch(t.data);
    if (e <= t.epoch) return false;
    t.epoch = e;
    uint64_t sig = MemSig(t.data, t.bytes);
    if (sig == t.sig) return false;
    t.sig = sig;
    return true;
}

// guest memory (32 bit, rows 64 byte aligned) into a colour target
void VkBackend::UploadTarget(Target& t) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    g_perf.rtups++;
    g_perf.copies++;
    uint32_t row = t.gw * 4, pitch = GuestPitch(t.gw);
    VkDeviceSize off;
    uint8_t* cpu;
    if (!Upload(VkDeviceSize(row) * t.gh, 16, true, off, cpu)) return;
    const uint8_t* g = static_cast<const uint8_t*>(kernel::HostPtr(t.data));
    for (uint32_t y = 0; y < t.gh; y++) std::memcpy(cpu + size_t(y) * row, g + size_t(y) * pitch, row);
    VkBufferImageCopy c{};
    c.bufferOffset = off;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {t.gw, t.gh, 1};
    if (t.w == t.gw && t.h == t.gh) {
        ToLayout(t.image, false, t.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyBufferToImage(Cmd(), frames_[frame_].upload, t.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    } else {
        // the console sized pixels into the scratch image, then enlarged to the target's render scale
        if (!EnsureScratch(t.gw, t.gh)) return;
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        Barrier(scratch_.image, range, scratch_.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        vkCmdCopyBufferToImage(Cmd(), frames_[frame_].upload, scratch_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        Barrier(scratch_.image, range, scratch_.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        ToLayout(t.image, false, t.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageBlit b{};
        b.srcSubresource = b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        b.srcOffsets[1] = {int32_t(t.gw), int32_t(t.gh), 1};
        b.dstOffsets[1] = {int32_t(t.w), int32_t(t.h), 1};
        vkCmdBlitImage(Cmd(), scratch_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, t.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
    }
    // anti-aliasing: what the CPU wrote covers the whole plain image, so it is the newer of the two now
    if (t.ms.image) {
        t.ms_new = false;
        t.res_new = true;
    }
    LOG_FIRST(4, "vulkan: target %08X takes what the CPU wrote", t.data);
}

// CopyRects: a target the GPU drew is copied on the GPU, rect by rect; pixels the CPU made are copied in memory
void VkBackend::Copy(const Surface& src, const Surface& dst, uint32_t count, uint32_t src_rects, uint32_t dst_points) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    TopScope perf_copy{g_perf.copy};
    Target* st = FindTarget(src, false);
    if (!st || !st->drawn) {
        if (!CopySurfaceMemory(src, dst, count, src_rects, dst_points))
            LOG_FIRST(8, "vulkan: CopyRects %08X to %08X skipped", src.data, dst.data);
        else if (Target* dt = FindTarget(dst, false))
            UploadTarget(*dt);
        return;
    }
    Target* dt = EnsureTarget(dst, false);
    if (!dt || dt == st) return;
    std::vector<VkImageBlit> regions;
    uint32_t n = count && src_rects ? count : 1;
    for (uint32_t i = 0; i < n; i++) {
        int32_t l = 0, tp = 0, r = int32_t(std::min(st->gw, dt->gw)), b = int32_t(std::min(st->gh, dt->gh));
        if (count && src_rects) {
            uint32_t a = src_rects + i * 16;
            l = int32_t(kernel::R32(a));
            tp = int32_t(kernel::R32(a + 4));
            r = int32_t(kernel::R32(a + 8));
            b = int32_t(kernel::R32(a + 12));
        }
        int32_t dx = l, dy = tp;
        if (count && src_rects && dst_points) {
            dx = int32_t(kernel::R32(dst_points + i * 8));
            dy = int32_t(kernel::R32(dst_points + i * 8 + 4));
        }
        l = std::max(l, 0);
        tp = std::max(tp, 0);
        r = std::min(r, int32_t(st->gw));
        b = std::min(b, int32_t(st->gh));
        if (dx < 0 || dy < 0 || r <= l || b <= tp || dx >= int32_t(dt->gw) || dy >= int32_t(dt->gh)) continue;
        int32_t w = std::min(r - l, int32_t(dt->gw) - dx), h = std::min(b - tp, int32_t(dt->gh) - dy);
        // console rects to each target's own pixels (both at render scale): a blit, so sizes may differ by rounding
        VkRect2D sr = ScaledRect(*st, l, tp, l + w, tp + h), dr = ScaledRect(*dt, dx, dy, dx + w, dy + h);
        if (!sr.extent.width || !sr.extent.height || !dr.extent.width || !dr.extent.height) continue;
        VkImageBlit c{};
        c.srcSubresource = c.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        c.srcOffsets[0] = {sr.offset.x, sr.offset.y, 0};
        c.srcOffsets[1] = {sr.offset.x + int32_t(sr.extent.width), sr.offset.y + int32_t(sr.extent.height), 1};
        c.dstOffsets[0] = {dr.offset.x, dr.offset.y, 0};
        c.dstOffsets[1] = {dr.offset.x + int32_t(dr.extent.width), dr.offset.y + int32_t(dr.extent.height), 1};
        regions.push_back(c);
    }
    if (regions.empty()) return;
    ReadyRes(*st);  // anti-aliasing: both as the GPU drew them (the copy may cover only part of the destination)
    ReadyRes(*dt);
    if (CpuWrote(*dt)) UploadTarget(*dt);  // the copy may cover only part of it
    ToLayout(st->image, false, st->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    ToLayout(dt->image, false, dt->layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    g_perf.copies++;
    vkCmdBlitImage(Cmd(), st->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dt->image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                   uint32_t(regions.size()), regions.data(), VK_FILTER_NEAREST);
    dt->drawn = true;
    ResWritten(*dt);
}

// the buffer read-backs go through, grown as needed
bool VkBackend::EnsureReadback(VkDeviceSize bytes) {
    if (bytes <= readback_size_) return true;
    if (readback_) vkDestroyBuffer(device_, readback_, nullptr);
    if (readback_mem_) vkFreeMemory(device_, readback_mem_, nullptr);
    readback_ = VK_NULL_HANDLE;
    readback_mem_ = VK_NULL_HANDLE;
    readback_cpu_ = nullptr;
    readback_size_ = 0;
    VkBufferCreateInfo bi{VK_STRUCTURE_TYPE_BUFFER_CREATE_INFO};
    bi.size = bytes;
    bi.usage = VK_BUFFER_USAGE_TRANSFER_DST_BIT;
    g_perf.buf_creates++;
    g_perf.mem_allocs++;
    if (vkCreateBuffer(device_, &bi, nullptr, &readback_) != VK_SUCCESS) return false;
    VkMemoryRequirements req{};
    vkGetBufferMemoryRequirements(device_, readback_, &req);
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    void* p = nullptr;
    // cached host memory reads fast; coherent is the fallback
    bool found = FindMemory(req.memoryTypeBits,
                            VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT |
                                VK_MEMORY_PROPERTY_HOST_CACHED_BIT,
                            ai.memoryTypeIndex) ||
                 FindMemory(req.memoryTypeBits, VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT,
                            ai.memoryTypeIndex);
    if (!found || vkAllocateMemory(device_, &ai, nullptr, &readback_mem_) != VK_SUCCESS) {
        vkDestroyBuffer(device_, readback_, nullptr);
        readback_ = VK_NULL_HANDLE;
        return false;
    }
    vkBindBufferMemory(device_, readback_, readback_mem_, 0);
    vkMapMemory(device_, readback_mem_, 0, VK_WHOLE_SIZE, 0, &p);
    readback_cpu_ = static_cast<uint8_t*>(p);
    readback_size_ = bytes;
    return readback_cpu_ != nullptr;
}

// the CPU reads a surface the GPU drew: the pixels go back to guest memory (the GPU's work so far finished first)
void VkBackend::Sync(uint32_t data, uint32_t) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    auto it = targets_.find(TargetKey(data, false));
    if (it == targets_.end() || !it->second.drawn || lost_) return;
    TopScope perf_sync{g_perf.sync};
    g_perf.syncs++;
    g_perf.copies++;
    Target& t = it->second;
    VkDeviceSize bytes = VkDeviceSize(t.gw) * t.gh * 4;
    if (!EnsureReadback(bytes)) return;
    ReadyRes(t);  // anti-aliasing: the CPU reads the resolved picture
    ToLayout(t.image, false, t.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {t.gw, t.gh, 1};
    if (t.w == t.gw && t.h == t.gh) {
        vkCmdCopyImageToBuffer(Cmd(), t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback_, 1, &c);
    } else {
        // shrunk to the console's size first (a linear blit: each pixel the average of the four nearest)
        g_perf.shrinks++;
        if (!EnsureScratch(t.gw, t.gh)) return;
        VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        Barrier(scratch_.image, range, scratch_.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkImageBlit b{};
        b.srcSubresource = b.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        b.srcOffsets[1] = {int32_t(t.w), int32_t(t.h), 1};
        b.dstOffsets[1] = {int32_t(t.gw), int32_t(t.gh), 1};
        vkCmdBlitImage(Cmd(), t.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, scratch_.image,
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &b, VK_FILTER_LINEAR);
        Barrier(scratch_.image, range, scratch_.layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        vkCmdCopyImageToBuffer(Cmd(), scratch_.image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback_, 1, &c);
    }
    Submit(true);
    if (lost_ || !readback_cpu_) return;
    uint32_t row = t.gw * 4, pitch = GuestPitch(t.gw);
    uint8_t* g = static_cast<uint8_t*>(kernel::HostPtr(data));
    for (uint32_t y = 0; y < t.gh; y++) std::memcpy(g + size_t(y) * pitch, readback_cpu_ + size_t(y) * row, row);
    t.drawn = false;
    t.sig = MemSig(t.data, t.bytes);
    LOG_FIRST(4, "vulkan: read back %08X (%ux%u)", data, t.gw, t.gh);
}

// ---- the in-game menu, overlay and fps counter (ImGui), drawn into the swapchain image after the frame

#ifndef VK_HAS_UI
bool VkBackend::InitUi() { return true; }
void VkBackend::RenderUi(VkCommandBuffer, uint32_t) {}
#else
bool VkBackend::InitUi() {
    VkDescriptorPoolSize size{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64};
    VkDescriptorPoolCreateInfo pi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
    pi.flags = VK_DESCRIPTOR_POOL_CREATE_FREE_DESCRIPTOR_SET_BIT;
    pi.maxSets = 64;
    pi.poolSizeCount = 1;
    pi.pPoolSizes = &size;
    VkResult r = vkCreateDescriptorPool(device_, &pi, nullptr, &ui_pool_);
    if (r != VK_SUCCESS) return Fail("vkCreateDescriptorPool (menu)", r);
    if (!ImGui_ImplVulkan_LoadFunctions([](const char* name, void* inst) { return Lookup(name, inst); }, instance_))
        return Fail("the menu's Vulkan functions could not be loaded");
    ImGui_ImplVulkan_InitInfo ii{};
    ii.Instance = instance_;
    ii.PhysicalDevice = gpu_;
    ii.Device = device_;
    ii.QueueFamily = family_;
    ii.Queue = queue_;
    ii.DescriptorPool = ui_pool_;
    ii.MinImageCount = 2;
    ii.ImageCount = std::max<uint32_t>(uint32_t(images_.size()), 2);
    ii.MSAASamples = VK_SAMPLE_COUNT_1_BIT;
    ii.PipelineCache = VK_NULL_HANDLE;
    ii.UseDynamicRendering = dynamic_rendering_;
    if (dynamic_rendering_) {
        ii.PipelineRenderingCreateInfo = {VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};
        ii.PipelineRenderingCreateInfo.colorAttachmentCount = 1;
        ii.PipelineRenderingCreateInfo.pColorAttachmentFormats = &swap_fmt_;
    } else {
        // the menu's pipelines against the render pass RenderUi begins on the swapchain image (BeginPass makes the same one)
        ii.RenderPass = RenderPassFor(swap_fmt_, VK_FORMAT_UNDEFINED, 1, VK_ATTACHMENT_LOAD_OP_LOAD);
        if (!ii.RenderPass) return Fail("the menu's render pass could not be made");
    }
    if (!ImGui_ImplVulkan_Init(&ii)) return Fail("the menu's Vulkan backend did not start");
    ui_ = true;
    app::g_ui_ready = true;
    static VkBackend* self;
    self = this;
    app::g_ui_picture = [](const std::filesystem::path& file) { return self->UiPicture(file); };
    return true;
}

// called between ImGui::NewFrame and RenderUi's rendering, so it can record the copy
void* VkBackend::UiPicture(const std::filesystem::path& file) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    const auto known = ui_pictures_.find(file.string());
    if (known != ui_pictures_.end()) return known->second.set;
    pack::Image png;
    if (!pack::ReadPng(file, png) || png.levels.empty()) {
        ui_pictures_[file.string()];
        LOGI("vulkan: no picture from %s", file.string().c_str());
        return nullptr;
    }
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_UNORM;
    ci.extent = {png.width, png.height, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    const std::vector<uint8_t>& pixels = png.levels[0];
    VkDeviceSize off = 0;
    uint8_t* cpu = nullptr;
    Image image;
    if (!Upload(pixels.size(), 16, false, off, cpu)) return nullptr;  // a full ring: tried again next frame
    if (!MakeImage(image, ci, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT)) {
        ui_pictures_[file.string()];
        return nullptr;
    }
    std::memcpy(cpu, pixels.data(), pixels.size());
    ToLayout(image.image, false, image.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy c{};
    c.bufferOffset = off;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = ci.extent;
    vkCmdCopyBufferToImage(Cmd(), frames_[frame_].upload, image.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    ToLayout(image.image, false, image.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    UiPictureEntry& entry = ui_pictures_[file.string()];
    entry.image = image;
    entry.set = ImGui_ImplVulkan_AddTexture(screen_sampler_, image.view, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    return entry.set;
}

void VkBackend::RenderUi(VkCommandBuffer cb, uint32_t index) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    if (!ui_) return;
    std::lock_guard lock(app::UiLock());
    ImGui_ImplVulkan_NewFrame();
#ifdef _WIN32
    ImGui_ImplWin32_NewFrame();
#else
    {
        // in the swapchain's pixels, as UiScale expects; the host's events come scaled to match (sdk/host/ui_events.cpp)
        using clock = std::chrono::steady_clock;
        static clock::time_point last = clock::now();
        const clock::time_point now = clock::now();
        ImGuiIO& io = ImGui::GetIO();
        io.DisplaySize = ImVec2(float(extent_.width), float(extent_.height));
        io.DisplayFramebufferScale = ImVec2(1, 1);
        io.DeltaTime = std::max(std::chrono::duration<float>(now - last).count(), 0.001f);
        last = now;
    }
#endif
    ImGui::NewFrame();
    if (app::kGame.ui) app::kGame.ui(fps_);
    app::DrawOverlay(fps_);
    // [display] show_fps: the frames presented a second, top right (on a Mac the window's own counter, fps_overlay.mm)
#if defined(_WIN32) || defined(__ANDROID__)
    if (app::Get().show_fps && fps_ > 0) {
        const ImGuiViewport* vp = ImGui::GetMainViewport();
        float pad = std::max(8.0f, vp->Size.y / 120.0f);
        ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x - pad, vp->Pos.y + pad), ImGuiCond_Always, ImVec2(1, 0));
        ImGui::SetNextWindowBgAlpha(0.45f);
        ImGui::Begin("##fps", nullptr,
                     ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
                         ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
        ImGui::SetWindowFontScale(app::UiScale());
        ImGui::Text("%.0f fps", fps_);
        ImGui::End();
    }
#endif
    ImGui::Render();
    ImDrawData* dd = ImGui::GetDrawData();
    if (!dd || dd->CmdListsCount == 0) return;
    // the swapchain image is a transfer destination after the blit: drawn into as a colour attachment
    VkImageLayout layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ToLayout(images_[index], false, layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (dynamic_rendering_) {
        VkRenderingAttachmentInfoKHR ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
        ca.imageView = image_views_[index];
        ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        ca.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfoKHR ri{VK_STRUCTURE_TYPE_RENDERING_INFO_KHR};
        ri.renderArea = {{0, 0}, extent_};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &ca;
        vkCmdBeginRenderingKHR(cb, &ri);
    } else if (!BeginPass(cb, swap_fmt_, image_views_[index], VK_FORMAT_UNDEFINED, VK_NULL_HANDLE, extent_, VK_ATTACHMENT_LOAD_OP_LOAD)) {
        ToLayout(images_[index], false, layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        return;
    }
    ImGui_ImplVulkan_RenderDrawData(dd, cb);
    EndPass(cb);
    ToLayout(images_[index], false, layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
}
#endif

// presents a second, counted over half a second
void VkBackend::CountFps() {
    uint64_t now = uint64_t(std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count());
    if (!fps_start_) fps_start_ = now;
    fps_frames_++;
    if (now - fps_start_ >= 500) {
        fps_ = double(fps_frames_) * 1000.0 / double(now - fps_start_);
        fps_frames_ = 0;
        fps_start_ = now;
    }
}

void VkBackend::SetGamma(const uint8_t* ramp) {
    std::memcpy(ramp_, ramp, sizeof(ramp_));
    ramp_set_ = true;
    ramp_dirty_ = true;
    LOG_FIRST(8, "vulkan: a gamma ramp came, its green at 64, 128, 192: %u %u %u", ramp[256 + 64], ramp[256 + 128],
              ramp[256 + 192]);
}

// brightness over the game's ramp: v^(1/b), black and white kept, the darks lifted (b > 1) or deepened
uint8_t VkBackend::Brighten(uint8_t v) const {
    float b = app::Get().brightness;
    if (b > 0.999f && b < 1.001f) return v;
    return uint8_t(std::lround(255.0f * std::pow(v / 255.0f, 1.0f / std::clamp(b, 0.5f, 2.0f))));
}

void VkBackend::UploadGammaRamp() {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    constexpr uint32_t kRampBytes = 256 * 4;  // one BGRA texel per ramp entry, the lookup's kColorFormat
    VkDeviceSize off = 0;
    uint8_t* p = nullptr;
    if (!Upload(kRampBytes, 4, true, off, p)) return;  // still marked: tried again with the next frame
    bool identity = true;
    for (int i = 0; i < 256; i++) {
        uint8_t* e = p + i * 4;
        e[0] = Brighten(ramp_[512 + i]);
        e[1] = Brighten(ramp_[256 + i]);
        e[2] = Brighten(ramp_[i]);
        e[3] = 255;
        identity &= e[2] == i && e[1] == i && e[0] == i;
    }
    ToLayout(lut_.image, false, lut_.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy c{};
    c.bufferOffset = off;
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageExtent = {256, 1, 1};
    vkCmdCopyBufferToImage(Cmd(), frames_[frame_].upload, lut_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    ToLayout(lut_.image, false, lut_.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    gamma_ = !identity;
    ramp_dirty_ = false;
    LOG_FIRST(8, "vulkan: the gamma lookup is %s", identity ? "plain: the picture is blitted" : "in use");
}

// a full-screen pass's pipeline for one output format: null if it can't be made, and the caller goes without it. id: a
// number for this shader, for the module cache.
VkPipeline VkBackend::PassPipeline(const char* hlsl, uint32_t id, const char* entry, VkFormat fmt, bool multiply, bool stencil_mask, uint32_t samples) {
    // the flags sit in bits 30 and 31 of the format's place: every VkFormat is below 2^30 (the extensions' start at 1,000,000,000); above
    // it the pass's number (below 16) and the sample count's power of two (0 to 3)
    // (bit 38: made against a render pass, not for dynamic rendering)
    const uint64_t sample_bits = samples >= 8 ? 3 : samples >= 4 ? 2 : samples >= 2 ? 1 : 0;
    uint64_t key = 0xC1EA510000000000ull | uint64_t(!dynamic_rendering_) << 38 | sample_bits << 36 | uint64_t(id) << 32 | uint64_t(stencil_mask) << 31 | uint64_t(multiply) << 30 | uint64_t(fmt);
    auto it = pipelines_.find(key);
    if (it != pipelines_.end()) return it->second;
    VkPipeline made = VK_NULL_HANDLE;
    bool no_pass = false;  // its render pass couldn't be made: not remembered, so the next use tries again
    VkShaderModule vs = ShaderModule(0xC1EA5100ull + id * 2, hlsl, spirv::Stage::Vertex, "vs");
    VkShaderModule ps = ShaderModule(0xC1EA5101ull + id * 2, hlsl, spirv::Stage::Pixel, entry);
    if (vs && ps) {
        VkPipelineShaderStageCreateInfo st[2]{};
        st[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_VERTEX_BIT, vs, "vs", nullptr};
        st[1] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO, nullptr, 0, VK_SHADER_STAGE_FRAGMENT_BIT, ps, entry, nullptr};
        VkPipelineVertexInputStateCreateInfo vi{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
        VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
        ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
        VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
        vp.viewportCount = vp.scissorCount = 1;
        VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
        rs.cullMode = VK_CULL_MODE_NONE;
        rs.lineWidth = 1.0f;
        VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
        ms.rasterizationSamples = VkSampleCountFlagBits(std::max(samples, 1u));
        VkPipelineColorBlendAttachmentState cb{};
        cb.colorWriteMask = 0xF;
        if (multiply) {  // colour: dst * src; alpha left as it is, and not written
            cb.blendEnable = VK_TRUE;
            cb.srcColorBlendFactor = VK_BLEND_FACTOR_ZERO;
            cb.dstColorBlendFactor = VK_BLEND_FACTOR_SRC_COLOR;
            cb.colorBlendOp = VK_BLEND_OP_ADD;
            cb.srcAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
            cb.dstAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
            cb.alphaBlendOp = VK_BLEND_OP_ADD;
            cb.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT;
        }
        VkPipelineColorBlendStateCreateInfo bs{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
        bs.attachmentCount = 1;
        bs.pAttachments = &cb;
        // stencil_mask: no depth test or write, and the stencil test passes where the stencil is not 0, setting it to 0 there (the game's
        // own fade quad does the same: its test is "0 less than the stencil" and its pass operation replaces with 0)
        VkPipelineDepthStencilStateCreateInfo ds{VK_STRUCTURE_TYPE_PIPELINE_DEPTH_STENCIL_STATE_CREATE_INFO};
        ds.stencilTestEnable = stencil_mask;
        ds.front = ds.back = {VK_STENCIL_OP_KEEP, VK_STENCIL_OP_REPLACE, VK_STENCIL_OP_KEEP, VK_COMPARE_OP_NOT_EQUAL, 0xFF, 0xFF, 0};
        VkDynamicState dyn[] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
        VkPipelineDynamicStateCreateInfo dy{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
        dy.dynamicStateCount = 2;
        dy.pDynamicStates = dyn;
        VkPipelineRenderingCreateInfoKHR ri{VK_STRUCTURE_TYPE_PIPELINE_RENDERING_CREATE_INFO_KHR};
        ri.colorAttachmentCount = 1;
        ri.pColorAttachmentFormats = &fmt;
        if (stencil_mask) ri.depthAttachmentFormat = ri.stencilAttachmentFormat = depth_fmt_;
        VkGraphicsPipelineCreateInfo pi{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
        if (dynamic_rendering_) pi.pNext = &ri;
        else pi.renderPass = RenderPassFor(fmt, stencil_mask ? depth_fmt_ : VK_FORMAT_UNDEFINED, std::max(samples, 1u), VK_ATTACHMENT_LOAD_OP_LOAD);
        pi.stageCount = 2;
        pi.pStages = st;
        pi.pVertexInputState = &vi;
        pi.pInputAssemblyState = &ia;
        pi.pViewportState = &vp;
        pi.pRasterizationState = &rs;
        pi.pMultisampleState = &ms;
        pi.pDepthStencilState = stencil_mask ? &ds : nullptr;
        pi.pColorBlendState = &bs;
        pi.pDynamicState = &dy;
        pi.layout = pipe_layout_;
        if ((dynamic_rendering_ || pi.renderPass) && vkCreateGraphicsPipelines(device_, pipe_cache_, 1, &pi, nullptr, &made) == VK_SUCCESS) {
            pass_formats_[made] = fmt;  // RunPass makes its render pass from it
            NotePipelineMade();
        } else
            made = VK_NULL_HANDLE;
        no_pass = !dynamic_rendering_ && !pi.renderPass;
    }
    if (!made) LOG_FIRST(4, "vulkan: the %s pass's pipeline could not be made", entry);
    if (!no_pass) pipelines_[key] = made;
    return made;
}

// an image a pass draws into, made again when the size asked for changes
bool VkBackend::PassImage(Image& im, VkFormat fmt, uint32_t w, uint32_t h) {
    if (im.image && im.w == w && im.h == h) return true;
    Retire(im);
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = fmt;
    ci.extent = {w, h, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    return MakeImage(im, ci, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT);
}

// one full-screen pass: in (t0 to t2, already readable; null for none), the constants at b1, s0 linear and s1 point, into
// the target, already an attachment. The pass shaders are written for Direct3D's clip space: a negative height stands them
// up with uv 0,0 on the first row, as on Direct3D.
bool VkBackend::RunPass(VkCommandBuffer cb, VkPipeline pipe, const void* constants, uint32_t bytes,
                        const VkImageView (&in)[3], const PassArea& area, VkAttachmentLoadOp load, uint32_t depth_in, VkImageView stencil) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    VkDeviceSize off;
    uint8_t* cpu;
    if (!Upload(bytes, ubo_align_, false, off, cpu)) return false;
    std::memcpy(cpu, constants, bytes);
    VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
    dai.descriptorPool = frames_[frame_].sets;
    dai.descriptorSetCount = 1;
    dai.pSetLayouts = &set_layout_;
    VkDescriptorSet set = VK_NULL_HANDLE;
    if (vkAllocateDescriptorSets(device_, &dai, &set) != VK_SUCCESS) return false;
    VkDescriptorBufferInfo buf{frames_[frame_].upload, off, bytes};
    VkDescriptorImageInfo img[3], smp[2];
    VkWriteDescriptorSet wr[6]{};
    for (VkWriteDescriptorSet& e : wr) {
        e = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
        e.dstSet = set;
        e.descriptorCount = 1;
    }
    wr[0].dstBinding = 1;  // b1, as gpu/spirv.cpp maps it
    wr[0].descriptorType = VK_DESCRIPTOR_TYPE_UNIFORM_BUFFER;
    wr[0].pBufferInfo = &buf;
    for (uint32_t i = 0; i < 3; i++) {
        img[i] = {VK_NULL_HANDLE, in[i] ? in[i] : dummy_[0].view,
                  !in[i]                   ? dummy_[0].layout
                  : (depth_in >> i) & 1u ? VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL
                                           : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
        wr[1 + i].dstBinding = 8 + i;  // t0..t2
        wr[1 + i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLED_IMAGE;
        wr[1 + i].pImageInfo = &img[i];
    }
    smp[0] = {screen_sampler_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    smp[1] = {point_sampler_, VK_NULL_HANDLE, VK_IMAGE_LAYOUT_UNDEFINED};
    for (uint32_t i = 0; i < 2; i++) {
        wr[4 + i].dstBinding = 16 + i;  // s0, s1
        wr[4 + i].descriptorType = VK_DESCRIPTOR_TYPE_SAMPLER;
        wr[4 + i].pImageInfo = &smp[i];
    }
    vkUpdateDescriptorSets(device_, 6, wr, 0, nullptr);

    if (dynamic_rendering_) {
        VkRenderingAttachmentInfoKHR ca{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
        ca.imageView = area.target;
        ca.imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        ca.loadOp = load;
        ca.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        // the depth buffer's depth and stencil attached as a draw does (kept as they are: nothing here tests or writes the depth)
        VkRenderingAttachmentInfoKHR da{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO_KHR};
        da.imageView = stencil;
        da.imageLayout = VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL;
        da.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
        da.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        VkRenderingInfoKHR ri{VK_STRUCTURE_TYPE_RENDERING_INFO_KHR};
        ri.renderArea = {{0, 0}, area.size};
        ri.layerCount = 1;
        ri.colorAttachmentCount = 1;
        ri.pColorAttachments = &ca;
        ri.pDepthAttachment = stencil ? &da : nullptr;
        ri.pStencilAttachment = stencil ? &da : nullptr;
        vkCmdBeginRenderingKHR(cb, &ri);
    } else {
        const auto made = pass_formats_.find(pipe);  // the pipeline's output format is the attachment's
        if (made == pass_formats_.end() ||
            !BeginPass(cb, made->second, area.target, stencil ? depth_fmt_ : VK_FORMAT_UNDEFINED, stencil, area.size, load))
            return false;
    }
    vkCmdBindPipeline(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe);
    vkCmdBindDescriptorSets(cb, VK_PIPELINE_BIND_POINT_GRAPHICS, pipe_layout_, 0, 1, &set, 0, nullptr);
    VkViewport v{float(area.x), float(area.y + area.h), float(area.w), -float(area.h), 0, 1};
    vkCmdSetViewport(cb, 0, 1, &v);
    VkRect2D sc{{0, 0}, area.size};
    vkCmdSetScissor(cb, 0, 1, &sc);
    vkCmdDraw(cb, 3, 1, 0, 0);
    EndPass(cb);
    return true;
}

// SMAA's area and search tables, uploaded once
bool VkBackend::SmaaTables() {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    if (smaa_area_.image && smaa_search_.image) return true;
    auto make = [&](Image& im, VkFormat f, uint32_t w, uint32_t h, uint32_t pitch, const unsigned char* bytes) {
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = f;
        ci.extent = {w, h, 1};
        ci.mipLevels = 1;
        ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
        VkDeviceSize off;
        uint8_t* cpu;
        if (!Upload(VkDeviceSize(pitch) * h, 16, false, off, cpu) || !MakeImage(im, ci, VK_IMAGE_VIEW_TYPE_2D, VK_IMAGE_ASPECT_COLOR_BIT))
            return false;
        std::memcpy(cpu, bytes, size_t(pitch) * h);
        ToLayout(im.image, false, im.layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
        VkBufferImageCopy c{};
        c.bufferOffset = off;
        c.bufferRowLength = 0;
        c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        c.imageExtent = {w, h, 1};
        vkCmdCopyBufferToImage(Cmd(), frames_[frame_].upload, im.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
        ToLayout(im.image, false, im.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        return true;
    };
    return make(smaa_area_, VK_FORMAT_R8G8_UNORM, AREATEX_WIDTH, AREATEX_HEIGHT, AREATEX_PITCH, areaTexBytes) &&
           make(smaa_search_, VK_FORMAT_R8_UNORM, SEARCHTEX_WIDTH, SEARCHTEX_HEIGHT, SEARCHTEX_PITCH, searchTexBytes);
}

// the frame src (w x h, readable) with SMAA, three passes: the edges, their blending weights from the tables, then the
// frame blended along them. Null when it can't be done: the frame is shown as it was.
const VkBackend::Image* VkBackend::Smaa(VkCommandBuffer cb, VkImageView src, uint32_t w, uint32_t h) {
    if (smaa_failed_) return nullptr;
    const char* hlsl = SmaaSource().c_str();
    VkPipeline edges = PassPipeline(hlsl, 1, "edges", VK_FORMAT_R8G8_UNORM);
    VkPipeline weights = PassPipeline(hlsl, 2, "weights", VK_FORMAT_R8G8B8A8_UNORM);
    VkPipeline blend = PassPipeline(hlsl, 3, "blend", kColorFormat);
    if (!edges || !weights || !blend) {
        smaa_failed_ = true;
        LOGR("vulkan: SMAA's shaders could not be made; SMAA off");
        return nullptr;
    }
    // tried again next frame: these fail only for now, on a full upload ring or a size that can't be made
    if (!SmaaTables() || !PassImage(smaa_edges_, VK_FORMAT_R8G8_UNORM, w, h) ||
        !PassImage(smaa_weights_, VK_FORMAT_R8G8B8A8_UNORM, w, h) || !PassImage(smaa_out_, kColorFormat, w, h)) {
        LOG_FIRST(2, "vulkan: SMAA's images could not be made at %ux%u", w, h);
        return nullptr;
    }
    LOG_FIRST(1, "vulkan: SMAA on");
    const float metrics[8] = {1.0f / float(w), 1.0f / float(h), float(w), float(h)};
    auto pass = [&](Image& out, VkPipeline pipe, const VkImageView (&in)[3]) {
        ToLayout(out.image, false, out.layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        // cleared: the first pass discards edge-free pixels, and so the next two have nothing to do there
        bool ok = RunPass(cb, pipe, metrics, sizeof(metrics), in, {out.view, {w, h}, 0, 0, int32_t(w), int32_t(h)}, VK_ATTACHMENT_LOAD_OP_CLEAR);
        ToLayout(out.image, false, out.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        return ok;
    };
    const VkImageView in1[3] = {src, VK_NULL_HANDLE, VK_NULL_HANDLE};
    const VkImageView in2[3] = {smaa_edges_.view, smaa_area_.view, smaa_search_.view};
    const VkImageView in3[3] = {src, smaa_weights_.view, VK_NULL_HANDLE};
    if (!pass(smaa_edges_, edges, in1) || !pass(smaa_weights_, weights, in2) || !pass(smaa_out_, blend, in3)) return nullptr;
    return &smaa_out_;
}

// Ambient occlusion (gpu/ao.h), "Contact shading" in the menu: [graphics] ambient_occlusion, with ao_strength (0 to 100) for how dark it is
// at its darkest; the ' key switches it off and on to compare. XBE_AO_DEBUG=1 shows the occlusion alone at full strength in place of the
// picture, 2 as it would be applied (a test aid; the setting must be on).
bool VkBackend::AoWanted() const { return app::Get().ambient_occlusion && !g_ao_off; }

// The game says its main 3D scene is drawn (src/game/scene.cpp): the depth buffer holds the scene, the colour target the picture
// before the letterbox and the HUD. Three passes on the depth: the occlusion, its blur along x, its blur along y multiplied into the
// colour target. Nothing is recorded when it is off. The next draw begins the target's rendering again (BeginRendering), so the
// scene goes on as if nothing came between. Transparent passes inside the scene (particles, glass) are drawn before this and are
// darkened like the rest: they write no depth, so the pass sees the surface behind them.
void VkBackend::SceneDone(const State& s, const SceneProjection& p) {
    if (!AoWanted() || ao_failed_ || lost_ || !device_ || ao_frame_ == presents_) return;
    if (!CanBeginPass()) return;
    Target* rt = FindTarget(s.rt, false);
    Target* ds = FindTarget(s.zs, true);
    if (!rt || !ds || !ds->sample_view || rt->w != ds->w || rt->h != ds->h) {
        LOG_FIRST(2, "vulkan: ambient occlusion: no colour and depth target of one size at the end of the scene");
        return;
    }
    // the passes read the depth buffer as the whole picture (pixel to ndc) and its values as the projection's z / w (0 to 1): a scene drawn
    // in part of the target, or through a depth range other than 0 to 1, is left alone
    if (s.viewport.min_z != 0.0f || s.viewport.max_z != 1.0f || s.viewport.x != 0 || s.viewport.y != 0 || s.viewport.w != rt->gw || s.viewport.h != rt->gh || !(p.m11 > 0) || !(p.m22 > 0) || !(p.z_near > 0)) {
        LOG_FIRST(2, "vulkan: ambient occlusion: the scene's viewport is not the whole target and depth range (%u,%u %ux%u, z %g..%g), left alone", s.viewport.x,
                  s.viewport.y, s.viewport.w, s.viewport.h, s.viewport.min_z, s.viewport.max_z);
        return;
    }
    static const int debug = [] {
        const char* e = std::getenv("XBE_AO_DEBUG");
        return e ? std::clamp(std::atoi(e), 0, 2) : 0;
    }();
    const float strength = std::min(app::Get().ao_strength, 100u) / 100.0f;
    if (strength <= 0.0f && !debug) return;
    // anti-aliasing: the occlusion and its blur are made from the plain depth buffer (resolved first) into plain images; the pass that
    // multiplies it into the picture is drawn into the colour twin, for its samples
    const bool ms = UseMs(rt, ds);
    VkPipeline occ = PassPipeline(ao::kHlsl, 4, "aomain", VK_FORMAT_R8_UNORM);
    VkPipeline blur = PassPipeline(ao::kHlsl, 5, "blurmain", VK_FORMAT_R8_UNORM);
    VkPipeline apply = PassPipeline(ao::kHlsl, 6, "applymain", kColorFormat, !debug, false, ms ? samples_ : 1);
    if (!occ || !blur || !apply) {
        ao_failed_ = true;
        LOGR("vulkan: ambient occlusion's shaders could not be made; it stays off");
        return;
    }
    const uint32_t w = rt->w, h = rt->h;
    if (!PassImage(ao_a_, VK_FORMAT_R8_UNORM, w, h) || !PassImage(ao_b_, VK_FORMAT_R8_UNORM, w, h)) {
        LOG_FIRST(2, "vulkan: ambient occlusion's images could not be made at %ux%u", w, h);
        return;
    }
    VkCommandBuffer cb = Cmd();
    if (!cb) return;
    ao_frame_ = presents_;
    Recorded();
    EndRendering();
    LOG_FIRST(1, "vulkan: contact shading (ambient occlusion) on at %ux%u, radius %g units, strength %g%s%s", w, h, ao::kRadius, strength * 100.0f,
              debug ? ", showing the term alone" : "", ms ? ", into the anti-aliased picture" : "");
    ReadyRes(*ds);
    if (ms) ReadyMs(*rt);
    else ReadyRes(*rt);
    // what the apply pass draws into: the colour twin, or the plain image
    VkImage rt_image = ms ? rt->ms.image : rt->image;
    VkImageLayout& rt_layout = ms ? rt->ms.layout : rt->layout;
    const VkImageView rt_view = ms ? rt->ms.view : rt->view;
    // the depth read as a texture, and the colour target ordered after the scene's last writes (a barrier each way: attachment to
    // attachment with no layout change would be none; the twin has no sampled use, so its way out is a copy source)
    const VkImageLayout other = ms ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    ToLayout(ds->image, true, ds->layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    ToLayout(rt_image, false, rt_layout, other);
    ToLayout(rt_image, false, rt_layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    const float fw = float(w), fh = float(h);
    auto constants = [&](float dx, float dy, float* c) {
        const float v[16] = {p.m11, p.m22, p.m31, p.m32,  p.m33, p.m43, fw, fh,
                             ao::kRadius, strength, float(debug), ao::kFadeStart,  dx, dy, ao::kMaxDarken, 0};
        std::memcpy(c, v, sizeof(v));
    };
    float c[16];
    auto pass = [&](VkPipeline pipe, Image* out, const VkImageView (&in)[3], VkAttachmentLoadOp load) {
        if (out) ToLayout(out->image, false, out->layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
        const VkImageView view = out ? out->view : rt_view;
        const bool ok = RunPass(cb, pipe, c, sizeof(c), in, {view, {w, h}, 0, 0, int32_t(w), int32_t(h)}, load, 1);
        if (out) ToLayout(out->image, false, out->layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
        return ok;
    };
    const VkImageView depth_only[3] = {ds->sample_view, VK_NULL_HANDLE, VK_NULL_HANDLE};
    const VkImageView over_a[3] = {ds->sample_view, ao_a_.view, VK_NULL_HANDLE};
    const VkImageView over_b[3] = {ds->sample_view, ao_b_.view, VK_NULL_HANDLE};
    constants(0, 0, c);
    bool ok = pass(occ, &ao_a_, depth_only, VK_ATTACHMENT_LOAD_OP_DONT_CARE);
    constants(1, 0, c);
    ok = ok && pass(blur, &ao_b_, over_a, VK_ATTACHMENT_LOAD_OP_DONT_CARE);
    constants(0, 1, c);
    ok = ok && pass(apply, nullptr, over_b, VK_ATTACHMENT_LOAD_OP_LOAD);
    // the HUD's draws write the colour target again as an attachment: order them after the pass's writes (a layout change each way
    // records a barrier; attachment to attachment would record none)
    ToLayout(rt_image, false, rt_layout, other);
    ToLayout(rt_image, false, rt_layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (!ok) LOG_FIRST(2, "vulkan: ambient occlusion's passes could not be recorded (the upload ring or a set pool is full)");
    rt->drawn = true;
    if (ms) rt->ms_new = true;
    else ResWritten(*rt);
}

// Soft shadow edges (gpu/shadow.h), "Soft shadow edges" in the menu: [graphics] soft_shadows. The game's hook (src/game/shadows.cpp) says,
// in order with the draws, when it begins its shadow fade (Context_ShadowFade: the black quad over where the stencil buffer holds the
// shadow volumes) with the quad's alpha and the camera's projection, and when it is done. While that is so, the quad's draw is not made:
// SoftShadowFade (called from Draw) takes its place with three passes, and the quad is drawn as the game asked when anything is not as
// the passes need it (no soft shadows asked for, the viewport or the depth range not the whole target, a state that is not the quad's).
void VkBackend::ShadowFade(const State&, uint32_t alpha, const SceneProjection& p) {
    fade_alpha_ = app::Get().soft_shadows ? alpha : 0;
    fade_proj_ = p;
}

// True when the quad's draw was taken by the passes: the picture is darkened where the stencil is not 0 by the blurred mask, and the
// stencil is back to 0, as the quad leaves it. False leaves the draw to be made as the game asked.
bool VkBackend::SoftShadowFade(const State& s, uint32_t count) {
    if (soft_failed_ || lost_ || !device_ || !CanBeginPass()) return false;
    // the game's quad (shadow::IsFadeQuad); anything else drawn while the fade is on goes as the game asked
    if (!shadow::IsFadeQuad(s, count)) return false;
    const SceneProjection& p = fade_proj_;
    Target* rt = FindTarget(s.rt, false);
    Target* ds = FindTarget(s.zs, true);
    if (!rt || !ds || !ds->sample_view || rt->w != ds->w || rt->h != ds->h) {
        LOG_FIRST(2, "vulkan: soft shadow edges: no colour and depth target of one size at the shadow fade");
        return false;
    }
    // the passes read the depth buffer as the whole picture and its values as the projection's z / w (0 to 1), as contact shading does
    if (s.viewport.min_z != 0.0f || s.viewport.max_z != 1.0f || s.viewport.x != 0 || s.viewport.y != 0 || s.viewport.w != rt->gw || s.viewport.h != rt->gh || s.scissor_count || !(p.m11 > 0) ||
        !(p.m22 > 0) || !(p.z_near > 0) || !(p.m33 > 1.0f) || !(p.m43 < 0)) {
        LOG_FIRST(2, "vulkan: soft shadow edges: the fade's viewport is not the whole target and depth range (%u,%u %ux%u, z %g..%g), it has a scissor, or no projection: left hard",
                  s.viewport.x, s.viewport.y, s.viewport.w, s.viewport.h, s.viewport.min_z, s.viewport.max_z);
        return false;
    }
    // anti-aliasing: the mask and the blur work on the plain depth and stencil (resolved first, by the first sample of each pixel), and the
    // multiply goes into the colour twin; the twin's stencil is cleared once the mask has taken the shadow
    const bool ms = UseMs(rt, ds);
    VkPipeline mask = PassPipeline(shadow::kHlsl, 7, "maskmain", VK_FORMAT_R8_UNORM, false, true);
    VkPipeline blur = PassPipeline(shadow::kHlsl, 8, "blurmain", VK_FORMAT_R8_UNORM);
    VkPipeline apply = PassPipeline(shadow::kHlsl, 9, "applymain", kColorFormat, true, false, ms ? samples_ : 1);
    if (!mask || !blur || !apply) {
        soft_failed_ = true;
        LOGR("vulkan: soft shadow edges' shaders could not be made; the shadows stay hard");
        return false;
    }
    const uint32_t w = rt->w, h = rt->h;
    if (!PassImage(soft_a_, VK_FORMAT_R8_UNORM, w, h) || !PassImage(soft_b_, VK_FORMAT_R8_UNORM, w, h)) {
        LOG_FIRST(2, "vulkan: soft shadow edges' images could not be made at %ux%u", w, h);
        return false;
    }
    VkCommandBuffer cb = Cmd();
    if (!cb) return false;
    const shadow::Blur b = shadow::BlurFor(h);
    const float alpha = float(fade_alpha_) / 255.0f;
    fade_alpha_ = 0;  // the quad is taken: any other draw before the game's end is its own
    Recorded();
    EndRendering();
    LOG_FIRST(1, "vulkan: soft shadow edges on at %ux%u: the blur reaches %g pixels (%d taps of %g) each side, the shadow's alpha %.3f%s", w, h, b.reach, b.taps, b.step,
              alpha, ms ? ", into the anti-aliased picture" : "");
    ReadyRes(*ds);
    if (ms) ReadyMs(*rt);
    else ReadyRes(*rt);
    // what the apply pass draws into: the colour twin, or the plain image
    VkImage rt_image = ms ? rt->ms.image : rt->image;
    VkImageLayout& rt_layout = ms ? rt->ms.layout : rt->layout;
    const VkImageView rt_view = ms ? rt->ms.view : rt->view;
    const VkImageLayout other = ms ? VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL : VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
    // the stencil the volumes left, ordered after their writes, and the colour target after the scene's (a barrier each way: attachment to
    // attachment with no layout change would be none)
    ToLayout(ds->image, true, ds->layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    ToLayout(ds->image, true, ds->layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_ATTACHMENT_OPTIMAL);
    ToLayout(rt_image, false, rt_layout, other);
    ToLayout(rt_image, false, rt_layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    auto constants = [&](float dx, float dy, float* c) {
        const float v[12] = {p.m33, p.m43, float(w), float(h), alpha, b.reach, b.step, float(b.taps), dx, dy, shadow::kDepthRelative, shadow::kDepthAbsolute};
        std::memcpy(c, v, sizeof(v));
    };
    float c[12];
    const PassArea whole_a{soft_a_.view, {w, h}, 0, 0, int32_t(w), int32_t(h)};
    const PassArea whole_b{soft_b_.view, {w, h}, 0, 0, int32_t(w), int32_t(h)};
    const PassArea whole_rt{rt_view, {w, h}, 0, 0, int32_t(w), int32_t(h)};
    const VkImageView none[3] = {VK_NULL_HANDLE, VK_NULL_HANDLE, VK_NULL_HANDLE};
    const VkImageView over_a[3] = {ds->sample_view, soft_a_.view, VK_NULL_HANDLE};
    const VkImageView over_b[3] = {ds->sample_view, soft_b_.view, VK_NULL_HANDLE};
    // 1: the mask, where the stencil is not 0 (and the stencil set back to 0 there)
    ToLayout(soft_a_.image, false, soft_a_.layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    constants(0, 0, c);
    const bool masked = RunPass(cb, mask, c, sizeof(c), none, whole_a, VK_ATTACHMENT_LOAD_OP_CLEAR, 0, ds->view);
    ToLayout(soft_a_.image, false, soft_a_.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    if (!masked) {  // nothing was drawn and the stencil is as the volumes left it: the game's quad is drawn after all
        LOG_FIRST(2, "vulkan: soft shadow edges' mask could not be recorded (the upload ring or a set pool is full): the shadow's quad is drawn as the game asked");
        return false;
    }
    if (ms) ClearMsStencil(*ds);  // the plain stencil is 0 again where the mask took it; the twin's follows
    bool ok = true;
    // 2: along x, with the depth read as a texture
    ToLayout(ds->image, true, ds->layout, VK_IMAGE_LAYOUT_DEPTH_STENCIL_READ_ONLY_OPTIMAL);
    ToLayout(soft_b_.image, false, soft_b_.layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    constants(1, 0, c);
    ok = ok && RunPass(cb, blur, c, sizeof(c), over_a, whole_b, VK_ATTACHMENT_LOAD_OP_DONT_CARE, 1);
    ToLayout(soft_b_.image, false, soft_b_.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    // 3: along y, multiplied into the picture as 1 - alpha * mask
    constants(0, 1, c);
    ok = ok && RunPass(cb, apply, c, sizeof(c), over_b, whole_rt, VK_ATTACHMENT_LOAD_OP_LOAD, 1);
    // the next draw writes the colour target again as an attachment: order it after the pass's writes (a barrier each way, as above)
    ToLayout(rt_image, false, rt_layout, other);
    ToLayout(rt_image, false, rt_layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    if (!ok) LOG_FIRST(2, "vulkan: soft shadow edges' blur could not be recorded (the upload ring or a set pool is full): this fade's shadow is lost");
    rt->drawn = true;
    ds->drawn = true;
    if (ms) rt->ms_new = true;
    else ResWritten(*rt);
    return true;
}

// how many drawn pixels cover a shown one across the larger axis: over 1, the frame is averaged down by the pass (DrawPicture);
// up to 1 it is shown as it is. The tolerance is D3D12's: a ratio a hair over 1 is not a shrink.
static float ShrinkRatio(uint32_t drawn_w, uint32_t drawn_h, int32_t shown_w, int32_t shown_h) {
    return std::max(float(drawn_w) / float(std::max(shown_w, 1)), float(drawn_h) / float(std::max(shown_h, 1)));
}

// the kBlitHlsl constants: uvrect, opts (gamma, alpha, taps, multiply), sharp (strength, texel), hdr, look, look2, shade, light
static void BlitConstants(float* c, bool gamma, uint32_t taps, float sharpen, float texel_x, float texel_y, bool look) {
    uint32_t li = std::min<uint32_t>(g_colour_look, std::size(kLooks) - 1);
    const ColourLook& L = kLooks[li];
    float strength = look && li ? std::min(app::Get().look_strength, 100u) / 100.0f : 0.0f;
    const float v[32] = {0, 0, 1, 1,
                         gamma ? 1.0f : 0.0f, 0, float(taps), 1,
                         sharpen, texel_x, texel_y, 0,
                         0, 0, 0, 0,
                         L.contrast, L.pivot, L.sat, L.vibrance,
                         L.gamma, strength, 0, 0,
                         L.shadow[0], L.shadow[1], L.shadow[2], 0,
                         L.light[0], L.light[1], L.light[2], 0};
    std::memcpy(c, v, sizeof(v));
}

// the frame to the window through the passes. False with nothing drawn on the window: the caller blits instead. Leaves the
// swapchain image as the blit does.
bool VkBackend::DrawPicture(VkCommandBuffer cb, Target& front, uint32_t index, const PassArea& area, float sharpen, bool smaa) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    if (!CanBeginPass()) return false;
    VkPipeline pipe = PassPipeline(kBlitHlsl, 0, "psmain", swap_fmt_);
    if (!pipe) return false;
    ToLayout(front.image, false, front.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    VkImageView src = front.view;
    uint32_t src_w = front.w, src_h = front.h;
    // drawn larger than shown (render_percent over 100): averaged down first, every pixel shown the mean of the drawn pixels
    // it covers, so fine detail doesn't pulse as the picture moves; sharpening and SMAA then work on the shown pixels
    float k = ShrinkRatio(front.w, front.h, area.w, area.h);
    if (k > 1.01f) {
        VkPipeline down = PassPipeline(kBlitHlsl, 0, "psmain", kColorFormat);
        if (down && PassImage(shown_, kColorFormat, uint32_t(area.w), uint32_t(area.h))) {
            ToLayout(shown_.image, false, shown_.layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
            float c[32];
            BlitConstants(c, false, uint32_t(std::ceil(k - 0.01f)), 0, 0, 0, false);
            const VkImageView in[3] = {src, VK_NULL_HANDLE, VK_NULL_HANDLE};
            bool ok = RunPass(cb, down, c, sizeof(c), in, {shown_.view, {shown_.w, shown_.h}, 0, 0, area.w, area.h}, VK_ATTACHMENT_LOAD_OP_DONT_CARE);
            ToLayout(shown_.image, false, shown_.layout, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
            if (ok) {
                src = shown_.view;
                src_w = shown_.w;
                src_h = shown_.h;
            }
        }
    }
    if (smaa)
        if (const Image* out = Smaa(cb, src, src_w, src_h)) src = out->view;
    float c[32];
    BlitConstants(c, gamma_, 1, sharpen, 1.0f / float(std::max(src_w, 1u)), 1.0f / float(std::max(src_h, 1u)), true);
    VkImageLayout layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
    ToLayout(images_[index], false, layout, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
    const VkImageView in[3] = {src, lut_.view, VK_NULL_HANDLE};
    // the black just cleared stays at the sides
    bool ok = RunPass(cb, pipe, c, sizeof(c), in, area, VK_ATTACHMENT_LOAD_OP_LOAD);
    ToLayout(images_[index], false, layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    return ok;
}

// where the picture goes in the window: the frame's shape, black at the sides
void VkBackend::PictureRect(int32_t& x, int32_t& y, int32_t& w, int32_t& h) const {
    float aspect = app::FrameAspect();
    float sw = float(extent_.width), sh = float(extent_.height);
    float pw = std::min(sw, sh * aspect), ph = std::min(sh, sw / aspect);
    x = int32_t((sw - pw) / 2);
    y = int32_t((sh - ph) / 2);
    w = int32_t(pw);
    h = int32_t(ph);
}

// the front buffer's target scaled into the window, the frame's shape kept with black at the sides
void VkBackend::BlitToScreen(VkCommandBuffer cb, Target* front, uint32_t index) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    VkImageLayout swap_layout = VK_IMAGE_LAYOUT_UNDEFINED;
    ToLayout(images_[index], false, swap_layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkClearColorValue black{};
    black.float32[3] = 1.0f;
    vkCmdClearColorImage(cb, images_[index], VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
    if (front) {
        ReadyRes(*front);  // anti-aliasing: the window shows the resolved picture
        int32_t x0, y0, w, h;
        PictureRect(x0, y0, w, h);
        // sharpening on the frame as shown ([ turns it off to compare), neither it nor SMAA on a movie: its picture is the movie's
        const float sharpen = g_sharpen_off || g_movie ? 0.0f : std::min(app::Get().sharpening, 100u) / 100.0f;
        const bool smaa = app::Get().smaa && !g_movie;
        const bool look = g_colour_look && app::Get().look_strength;
        // drawn larger than shown (render_percent over 100): through the pass, which averages every n x n drawn pixels into a shown
        // one. The plain blit below takes one bilinear tap a shown pixel, which averages 2x2 at exactly twice the size but skips
        // drawn pixels above it, so edges came out more jagged at 250% and 300% than at 200%. D3D12 always goes through its pass.
        const bool shrink = ShrinkRatio(front->w, front->h, w, h) > 1.01f;
        if ((shrink || gamma_ || sharpen > 0 || smaa || look) &&
            DrawPicture(cb, *front, index, {image_views_[index], extent_, x0, y0, w, h}, sharpen, smaa))
            return;
        ToLayout(front->image, false, front->layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {int32_t(front->w), int32_t(front->h), 1};
        blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.dstOffsets[0] = {x0, y0, 0};
        blit.dstOffsets[1] = {x0 + w, y0 + h, 1};
        // the clear above and the blit both write the window's image: ordered, or the clear may land over the picture (sync validation's
        // WRITE_AFTER_WRITE; the barrier ToLayout made for the front buffer is that image's alone)
        VkMemoryBarrier b{VK_STRUCTURE_TYPE_MEMORY_BARRIER};
        b.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT;
        vkCmdPipelineBarrier(cb, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 1, &b, 0, nullptr, 0, nullptr);
        g_perf.barriers++;
        vkCmdBlitImage(cb, front->image, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, images_[index],
                       VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    }
}

// a screenshot: the picture as the screen shows it (brightness included), without its bars or the menu, so taken before
// RenderUi. The copy goes in this frame's commands and ShotSave reads it once they've run.
bool VkBackend::ShotCopy(VkCommandBuffer cb, uint32_t index, uint32_t& w, uint32_t& h) {
    Recorded();  // a command that is not a draw's own: nothing before it is to be repeated or assumed bound
    if (!can_shoot_) {
        LOGW("screenshot: this window's picture can't be copied");
        return false;
    }
    int32_t x, y, pw, ph;
    PictureRect(x, y, pw, ph);
    if (pw <= 0 || ph <= 0 || !EnsureReadback(VkDeviceSize(pw) * ph * 4)) {
        LOGW("screenshot: the frame could not be read back");
        return false;
    }
    w = uint32_t(pw);
    h = uint32_t(ph);
    VkImageLayout layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;  // as the blit leaves it
    ToLayout(images_[index], false, layout, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    VkBufferImageCopy c{};
    c.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    c.imageOffset = {x, y, 0};
    c.imageExtent = {w, h, 1};
    vkCmdCopyImageToBuffer(cb, images_[index], VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, readback_, 1, &c);
    ToLayout(images_[index], false, layout, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    return true;
}

void VkBackend::ShotSave(uint32_t w, uint32_t h) {
    std::vector<uint8_t> px(readback_cpu_, readback_cpu_ + size_t(w) * h * 4);
    for (size_t i = 0; i < px.size(); i += 4) {
        if (swap_fmt_ == VK_FORMAT_B8G8R8A8_UNORM || swap_fmt_ == VK_FORMAT_B8G8R8A8_SRGB) std::swap(px[i], px[i + 2]);
        px[i + 3] = 255;
    }
    const auto now = std::chrono::system_clock::now();
    const std::time_t secs = std::chrono::system_clock::to_time_t(now);
    const int ms = int(std::chrono::duration_cast<std::chrono::milliseconds>(now.time_since_epoch()).count() % 1000);
    const std::tm t = *std::localtime(&secs);
    std::string prefix = app::kGame.log;
    std::transform(prefix.begin(), prefix.end(), prefix.begin(), [](unsigned char c) { return char(std::toupper(c)); });
    char stamp[48];
    std::strftime(stamp, sizeof(stamp), "%Y-%m-%d_%H-%M-%S", &t);
    char name[96];
    std::snprintf(name, sizeof(name), "%s_%s_%03d.png", prefix.c_str(), stamp, ms);
    std::filesystem::path file = app::ScreenshotDir() / name;
    pack::WritePngLater(file, w, h, std::move(px));
    LOGR("screenshot: %s (%ux%u)", file.string().c_str(), w, h);
}

// once a frame, after Present: the fps and hitch lines, and with XBE_PERF the perf lines (gpu/perf.h, as d3d12.cpp's); only
// Vulkan has what the lines for it say. "swap" is the acquire and the queue present together: where Direct3D 12's Present
// call waits for the display, and wait is the GPU finishing this frame slot's last frame (taken in Cmd, counted in present)
void VkBackend::LogFrame() {
    if (diag::Perf()) {
        g_perf.d_shaders = g_perf.d_vs + g_perf.d_tex + g_perf.d_ps + g_perf.d_pipe;
        g_perf.overflow = g_perf.flushes;  // the upload ring filling: finished and started over, not a buffer of its own
        // what one read of the clock costs here, once: the per draw timers read it a dozen times a draw
        static const double clock_ns = [] {
            PerfClock::time_point t0 = PerfClock::now(), t = t0;
            for (int i = 0; i < 20000; i++) t = PerfClock::now();
            return std::chrono::duration<double, std::nano>(t - t0).count() / 20000.0;
        }();
        FramePerf(
            g_perf,
            [](const VkPerf& p, double n) {  // the lines the repeat path and what comes before the draw have in Direct3D 12's log
                using vkreuse::Why;
                const double dn = std::max(double(p.draws), 1.0);
                auto pc = [&](Why w) { return 100.0 * double(p.why[size_t(w)]) / dn; };
                LOGR("perf: before, its parts: observer %.2f, 2D placement %.2f ms (assemble above)", p.d_obs / n, p.d_ortho / n);
                LOGR("perf: repeat path %.0f%% of draws; not taken: state changed %.0f%%, no draw before it this frame %.0f%%, "
                     "something recorded between %.0f%%, other vertex layout or 2D placement %.0f%% | and here: other targets "
                     "%.0f%%, a stage read its own target %.0f%%, other settings %.0f%%, reuse switched off %.0f%%",
                     pc(Why::Taken), pc(Why::State), pc(Why::First), pc(Why::Recorded), pc(Why::Layout), pc(Why::Targets),
                     pc(Why::Feedback), pc(Why::Settings), pc(Why::Off));
            },
            [](const VkPerf& p, double n) {
                LogPerfCounts(p, n);
                {
                    const double dn = std::max(double(p.draws), 1.0);
                    const double rep = 100.0 * double(p.why[size_t(vkreuse::Why::Taken)]) / dn;
                    // draws that took the repeat path need none of the following; the others look for the draw before's, then the frame's
                    LOGR("perf: vulkan reuse (of all draws): textures not looked up %.0f%% (the repeat path), descriptor sets: "
                         "none needed %.0f%% + the draw before's %.0f%% + one of the frame's %.0f%% + made %.0f%% | vertex "
                         "constants not uploaded %.0f%% (repeat %.0f%% + same bytes %.0f%%), draw constants %.0f%% (repeat "
                         "%.0f%% + same bytes %.0f%%) | binds left out: pipeline %.0f%%, set and offsets %.0f%% of the %.0f "
                         "that went the whole way | constants compare and upload %.2f ms a frame",
                         100.0 * p.tex_skipped / dn, rep, 100.0 * p.set_last / dn, 100.0 * p.set_frame / dn,
                         100.0 * p.set_allocs / dn, rep + 100.0 * p.vsc_reused / dn, rep, 100.0 * p.vsc_reused / dn,
                         rep + 100.0 * p.dc_reused / dn, rep, 100.0 * p.dc_reused / dn,
                         100.0 * p.pipe_bind_skips / std::max(dn - p.tex_skipped, 1.0),
                         100.0 * p.set_bind_skips / std::max(dn - p.tex_skipped, 1.0), (dn - p.tex_skipped) / n, p.d_cmp / n);
                    // the draw's time in no part (a780aa1: 0.8 ms of 5.2): the clock reads of the timers themselves are in it
                    const double reads = (double(p.marks) + 9.0 * dn) / dn;
                    LOGR("perf: vulkan draw time in no part %.2f ms a frame: after the draw call (remembering the draw) %.2f, and "
                         "the timers' own: about %.0f clock reads a draw at %.0f ns = %.2f ms",
                         p.d_gap / n, p.d_tail / n, reads, clock_ns, reads * clock_ns * dn / 1e6 / n);
                }
                LOGR("perf: vulkan per frame, ms: swap = acquire %.2f + queue present %.2f | queue submit %.2f (%.1f submits) | "
                     "waited for the GPU: frame slot %.2f (%.1f waits, counted in present as wait), submit and wait %.2f "
                     "(%.1f), slot reset %.2f (in present) | draw, inside its parts: descriptors %.2f, begin rendering %.2f, "
                     "bind, state and draw commands %.2f, barriers %.2f",
                     p.acquire / n, p.qpresent / n, p.submit / n, p.submits / n, p.wait / n, p.fence_waits / n,
                     p.submit_wait / n, p.submit_waits / n, p.reset / n, p.v_desc / n, p.v_begin / n, p.v_rec / n,
                     p.v_barrier / n);
                LOGR("perf: vulkan per frame: %.0f pipeline lookups (%.1f made), %.0f pipeline binds (%.0f changed, %.0f left "
                     "out), %.0f descriptor sets (%.0f writes), %.0f set binds (%.0f left out), %.0f state and %.0f geometry "
                     "commands | %.1f barriers, %.1f copies and clears, %.1f render begins %.1f ends | %.1f memory "
                     "allocations (%.1f images, %.1f buffers) | %.0f ring uploads %.1f MB, %.1f second rings, %u frames in flight",
                     p.pipe_lookups / n, p.psos / n, p.pipe_binds / n, p.pipe_changes / n, p.pipe_bind_skips / n,
                     p.set_allocs / n, p.set_writes / n, p.set_binds / n, p.set_bind_skips / n, p.dyn_cmds / n, p.geo_binds / n, p.barriers / n, p.copies / n, p.render_begins / n,
                     p.render_ends / n, p.mem_allocs / n, p.img_creates / n, p.buf_creates / n, p.ring_calls / n,
                     p.upload / n / 1048576.0, p.ring_seconds / n, kFrames);
            });
    } else {
        FrameHitch(g_perf, [](const VkPerf& p, const VkPerf& before) {
            LOGR("hitch:   vulkan: waited for the GPU %.0f ms (frame slot) and %.0f ms (%llu submits that waited), queue "
                 "submit %.0f ms, acquire %.0f ms, queue present %.0f ms, slot reset %.0f ms | %llu draws (their time is in "
                 "game and other without XBE_PERF), %llu ring flushes",
                 p.wait - before.wait, p.submit_wait - before.submit_wait,
                 (unsigned long long)(p.submit_waits - before.submit_waits), p.submit - before.submit,
                 p.acquire - before.acquire, p.qpresent - before.qpresent, p.reset - before.reset,
                 (unsigned long long)(p.draws - before.draws), (unsigned long long)(p.flushes - before.flushes));
        });
    }
}

// acquire or present failed. Before the first frame was ever presented, 5 s of failures (2 s apart at most, as acquire's time
// limit is 1 s) end the run with Direct3D 12 saved for the next start (Windows, app/vulkan_check.cpp); after it, the frame
// is only dropped, as before
void VkBackend::PresentFailed(const char* why) {
    if (first_presented_) return;
    static PerfClock::time_point last;
    auto now = PerfClock::now();
    // once, in a release log too (LOG_FIRST is info only): why a black window stayed black
    if (failing_since_ == PerfClock::time_point{})
        LOGR("vulkan: no frame presented yet: %s, %.1f s after Vulkan started", why,
             std::chrono::duration<double>(now - started_).count());
    if (failing_since_ == PerfClock::time_point{} || now - last > std::chrono::seconds(2)) failing_since_ = now;
    last = now;
#ifdef _WIN32
    bool give_up = true;
    app::VulkanTestNoPicture(give_up);
    if (give_up && now - failing_since_ >= std::chrono::seconds(5)) app::VulkanNoPicture(why);
#else
    (void)why;
#endif
}

// the frame's logging (gpu/perf.h, as d3d12.cpp's) once what was presented is timed: a frame that did not reach the
// screen (a new swapchain, a minimised window, a target size change) is not one
// ---- the pipeline cache's file ----

namespace {
constexpr size_t kPipeFileMax = size_t(64) << 20;  // a cache beyond this is thrown away (and not written again in this run)
constexpr int64_t kPipeQuietNs = 2'000'000'000;    // a save once no pipeline has been made for this long...
constexpr int64_t kPipeLongNs = 30'000'000'000;    // ...or this long after the first of a burst that goes on
int64_t SteadyNs() { return std::chrono::duration_cast<std::chrono::nanoseconds>(std::chrono::steady_clock::now().time_since_epoch()).count(); }
uint64_t HashBytes(const uint8_t* p, size_t n) {  // FNV-1a over 8 byte words: a few ms for a few MB
    uint64_t h = 1469598103934665603ull;
    size_t i = 0;
    for (; i + 8 <= n; i += 8) {
        uint64_t w;
        std::memcpy(&w, p + i, 8);
        h = (h ^ w) * 1099511628211ull;
    }
    for (; i < n; i++) h = (h ^ p[i]) * 1099511628211ull;
    return h ^ n;
}
}  // namespace

// the file's bytes when they are a cache this card and driver made (VkPipelineCacheHeaderVersionOne: the header's size and version, the vendor and
// device ids, the driver's cache uuid), else none, with the reason in the log once. Also decides whether the file is used at all.
std::vector<uint8_t> VkBackend::PipelineFileData(const VkPhysicalDeviceProperties& p) {
    std::vector<uint8_t> data;
    auto not_used = [&](const char* why) {
        LOGR("vulkan: pipeline cache file: not used: %s", why);
        return std::vector<uint8_t>();
    };
    if (const char* e = std::getenv("XBE_VK_NO_PIPELINE_FILE"); e && e[0] && e[0] != '0') return not_used("XBE_VK_NO_PIPELINE_FILE");
    pipe_path_ = app::ShaderCacheDir() / "vulkan-pipelines.bin";
    pipe_file_ = true;  // from here on this run saves, whatever the file held
    std::error_code ec;
    const uintmax_t size = std::filesystem::file_size(pipe_path_, ec);
    if (ec) return not_used("no file yet");
    if (size > kPipeFileMax) {
        std::filesystem::remove(pipe_path_, ec);
        return not_used("the file was beyond 64 MB, started again");
    }
    if (size < sizeof(VkPipelineCacheHeaderVersionOne)) return not_used("the file is too short");
    data.resize(size_t(size));
    {
        std::ifstream in(pipe_path_, std::ios::binary);
        if (!in.read(reinterpret_cast<char*>(data.data()), std::streamsize(data.size()))) return not_used("the file could not be read");
    }
    VkPipelineCacheHeaderVersionOne h;
    std::memcpy(&h, data.data(), sizeof(h));
    if (h.headerSize < sizeof(h) || h.headerSize > data.size()) return not_used("the header's size is wrong");
    if (h.headerVersion != VK_PIPELINE_CACHE_HEADER_VERSION_ONE) return not_used("the header's version is not 1");
    if (h.vendorID != p.vendorID || h.deviceID != p.deviceID) return not_used("made by another card");
    if (std::memcmp(h.pipelineCacheUUID, p.pipelineCacheUUID, VK_UUID_SIZE) != 0) return not_used("made by another driver or version of it");
    pipe_saved_size_ = data.size();
    pipe_saved_hash_ = HashBytes(data.data(), data.size());
    LOGR("vulkan: pipeline cache file: %zu KB loaded", data.size() / 1024);
    return data;
}

void VkBackend::NotePipelineMade() {
    const int64_t now = SteadyNs();
    if (pipes_new_.fetch_add(1) == 0) pipe_first_ns_ = now;
    pipe_last_ns_ = now;
}

// between frames on the thread that draws: a save once a burst of new pipelines (a level's load) has been quiet for a moment, so a burst is one write
void VkBackend::MaybeSavePipelineCache() {
    if (!pipes_new_.load(std::memory_order_relaxed)) return;
    const int64_t now = SteadyNs();
    if (now - pipe_last_ns_ < kPipeQuietNs && now - pipe_first_ns_ < kPipeLongNs) return;
    std::lock_guard lock(g_pipe_lock);
    SavePipelineCache("quiet");
}

// g_pipe_lock held. A VkPipelineCache is internally synchronized (it is not made EXTERNALLY_SYNCHRONIZED), so reading it here while the
// thread that draws makes pipelines in it is allowed; the lock is for the file, the saved state and the backend's end.
void VkBackend::SavePipelineCache(const char* why) {
    if (!pipe_file_ || !pipe_cache_ || !device_) return;
    const uint32_t made = pipes_new_.exchange(0);
    if (!made) return;
    const auto t0 = PerfClock::now();
    std::vector<uint8_t> data;
    VkResult r = VK_INCOMPLETE;
    for (int tries = 0; tries < 3 && r == VK_INCOMPLETE; tries++) {  // more may be added between the size and the data
        size_t n = 0;
        r = vkGetPipelineCacheData(device_, pipe_cache_, &n, nullptr);
        if (r != VK_SUCCESS) break;
        data.resize(n + n / 16 + 4096);
        n = data.size();
        r = vkGetPipelineCacheData(device_, pipe_cache_, &n, data.data());
        data.resize(n);
    }
    if (r != VK_SUCCESS || data.size() < sizeof(VkPipelineCacheHeaderVersionOne)) {
        LOGW("vulkan: pipeline cache file: not saved: the cache's data could not be read (%s)", ResultName(r));
        pipe_file_ = false;
        return;
    }
    std::error_code ec;
    if (data.size() > kPipeFileMax) {
        std::filesystem::remove(pipe_path_, ec);
        LOGR("vulkan: pipeline cache file: %zu KB is beyond 64 MB: removed, the next start begins empty, no more saves in this run", data.size() / 1024);
        pipe_file_ = false;
        return;
    }
    const uint64_t hash = HashBytes(data.data(), data.size());
    if (data.size() == pipe_saved_size_ && hash == pipe_saved_hash_) {
        LOGR("vulkan: pipeline cache file: %zu KB unchanged by %u pipelines (%s), %.1f ms", data.size() / 1024, made, why, PerfMs(t0));
        return;
    }
    std::filesystem::create_directories(pipe_path_.parent_path(), ec);
    std::filesystem::path tmp = pipe_path_;
    tmp += ".tmp";
    bool ok;
    {
        std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
        out.write(reinterpret_cast<const char*>(data.data()), std::streamsize(data.size()));
        out.close();
        ok = !out.fail();
    }
    if (ok) {
#ifdef _WIN32
        ok = MoveFileExW(tmp.c_str(), pipe_path_.c_str(), MOVEFILE_REPLACE_EXISTING) != 0;
#else
        std::filesystem::rename(tmp, pipe_path_, ec);
        ok = !ec;
#endif
    }
    if (!ok) {
        std::filesystem::remove(tmp, ec);
        LOGW("vulkan: pipeline cache file: %s could not be written; no more saves in this run", pipe_path_.string().c_str());
        pipe_file_ = false;
        return;
    }
    pipe_saved_size_ = data.size();
    pipe_saved_hash_ = hash;
    LOGR("vulkan: pipeline cache file: saved %zu KB after %u new pipelines (%s), %.1f ms", data.size() / 1024, made, why, PerfMs(t0));
}

// kernel::g_save_gpu_caches: Relaunch (before the next process starts, which loads the file) and Shutdown, which end the process without this
// backend's destructor, from whichever thread they run on
void VkBackend::SavePipelineCacheNow() {
    std::lock_guard lock(g_pipe_lock);
    if (g_pipe_owner) g_pipe_owner->SavePipelineCache("relaunch or exit");
}

void VkBackend::Present(const Surface& front) {
    bool presented;
    {
        TopScope perf_present{g_perf.present};
        presented = PresentFrame(front);
    }
    if (presented) LogFrame();
    MaybeSavePipelineCache();  // between frames, on the thread that draws
}

#ifdef __ANDROID__
// Android takes the window away when the app goes to the background and gives a new one on return: the surface made from the old one is dead
// then (its acquire and present fail with VK_ERROR_SURFACE_LOST_KHR, over and over). While the app is away the picture is not drawn: a frame
// the title presents on its own is dropped (it is about to wait in app::Hold, as Paused is true), and the one it presents from Hold waits
// here, in the app's own thread that presents, until the app is back in front with a window. Then the swapchain and the surface are
// destroyed and a surface is made from the new window (the swapchain after it, below). True: the surface is good, and the frame goes on.
bool VkBackend::EnsureSurface() {
    const bool away = app::InBackground() || !app::AndroidWindow();
    if (away) surface_stale_ = true;
    if (!away && !surface_stale_ && !surface_lost_) return true;
    if (away) {
        if (!app::Held()) {
            Submit(false);  // the frame's work still goes to the GPU
            return false;
        }
        Submit(true);
        LOGR("vulkan: no window to present to (the app is in the background): the game waits");
        auto t0 = PerfClock::now();
        if (!app::WaitForeground()) return false;  // the app is ending
        LOGR("vulkan: the window is back after %.1f s", PerfMs(t0) / 1000.0);
    }
    Submit(true);
    vkDeviceWaitIdle(device_);
    DestroySwapchain();  // the old one belongs to the dead surface: no oldSwapchain across surfaces
    if (surface_) vkDestroySurfaceKHR(instance_, surface_, nullptr);
    surface_ = VK_NULL_HANDLE;
    if (!CreateSurface()) {
        LOG_FIRST(4, "vulkan: a surface could not be made for the new window: %s", error_.c_str());
        return false;  // still stale: tried again at the next frame, once there is a window
    }
    surface_stale_ = surface_lost_ = false;
    LOGR("vulkan: new surface for the window; the swapchain follows");
    return true;
}
#endif

bool VkBackend::PresentFrame(const Surface& front) {
    if (lost_ || !device_) return false;
#ifdef __ANDROID__
    if (!EnsureSurface()) return false;
#endif
    // the window resized, minimised or v-sync changed in the menu: a new swapchain
    if (!swap_ || vsync_ != app::Get().vsync) {
        Submit(true);
        vkDeviceWaitIdle(device_);
        if (!CreateSwapchain()) {
            LOG_FIRST(4, "vulkan: the swapchain could not be made again: %s", error_.c_str());
            return false;
        }
        if (!swap_) {  // minimised: the frame's work still goes to the GPU
            Submit(false);
            return false;
        }
    }

    // this frame's targets are gone, and the next is drawn at the new size; not while the menu holds the game, as no frame
    // would come to fill them and the picture behind it would go black
    if (!app::Held() && ScaleChanged()) return false;
    // brightness changed: the lookup again, an identity ramp to carry it for a game that never set its own
    if (float b = app::Get().brightness; b != brightness_) {
        if (!ramp_set_ && brightness_ == 1.0f)
            for (int i = 0; i < 256; i++) ramp_[i] = ramp_[256 + i] = ramp_[512 + i] = uint8_t(i);
        brightness_ = b;
        ramp_dirty_ = true;
    }
    if (ramp_dirty_) UploadGammaRamp();
    Target* t = FindTarget(front, false);
    if (!t) LOG_FIRST(2, "vulkan: Present found no target for the front buffer %08X (black)", front.data);
    VkCommandBuffer cb = Cmd();
    if (!cb) return false;
    EndRendering();
    Frame& f = frames_[frame_];
    uint32_t index = 0;
    auto perf_acquire = PerfClock::now();
    // a time limit of 1 s, not forever: a driver that never hands out an image no longer leaves the game waiting in the dark
    // (issue #6); the frame is dropped instead and PresentFailed counts it
    VkResult r;
#ifdef _WIN32
    bool test_give_up = true;
    if (app::VulkanTestNoPicture(test_give_up))
        r = VK_TIMEOUT;  // XBE_VK_TEST_NO_PICTURE: as if no image ever came
    else
#endif
        r = vkAcquireNextImageKHR(device_, swap_, 1'000'000'000ull, f.acquired, VK_NULL_HANDLE, &index);
    double acquired = PerfMs(perf_acquire);
    g_perf.acquire += acquired;
    g_perf.swap += acquired;
    if (r == VK_ERROR_OUT_OF_DATE_KHR) {
        Submit(true);  // the frame's draws still run; the acquire semaphore was not signalled, so it stays usable
        vkDeviceWaitIdle(device_);
        if (!CreateSwapchain()) LOG_FIRST(4, "vulkan: the swapchain could not be made again: %s", error_.c_str());
        return false;
    }
#ifdef __ANDROID__
    if (r == VK_ERROR_SURFACE_LOST_KHR) {  // the window went before the app's pause was seen (the UI thread does not wait for it)
        LOGR("vulkan: the surface is lost (acquire)");
        Submit(false);
        surface_lost_ = true;
        return false;
    }
#endif
    if (r != VK_SUCCESS && r != VK_SUBOPTIMAL_KHR) {
        LOG_FIRST(4, "vulkan: vkAcquireNextImageKHR failed (%s)", ResultName(r));
        Submit(false);
        PresentFailed(ResultName(r));
        return false;
    }
    presents_++;
    LogMipStats("vulkan", mips_, presents_);
    if (static bool was_movie = false; was_movie != g_movie) {
        was_movie = g_movie;
        LOGR("vulkan: a movie %s", was_movie ? "started" : "ended");
    }
    BlitToScreen(cb, t, index);
    uint32_t shot_w = 0, shot_h = 0;
    const bool shot = g_screenshot.exchange(false) && ShotCopy(cb, index, shot_w, shot_h);
    RenderUi(cb, index);
    CountFps();
    VkImageLayout swap_layout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;  // as the blit and the menu leave it
    ToLayout(images_[index], false, swap_layout, VK_IMAGE_LAYOUT_PRESENT_SRC_KHR);
    vkEndCommandBuffer(cb);
    recording_ = false;
    vkResetFences(device_, 1, &f.done);

    VkPipelineStageFlags wait_stage = VK_PIPELINE_STAGE_ALL_COMMANDS_BIT;
    VkSubmitInfo si{VK_STRUCTURE_TYPE_SUBMIT_INFO};
    si.waitSemaphoreCount = 1;
    si.pWaitSemaphores = &f.acquired;
    si.pWaitDstStageMask = &wait_stage;
    si.commandBufferCount = 1;
    si.pCommandBuffers = &cb;
    si.signalSemaphoreCount = 1;
    si.pSignalSemaphores = &rendered_[index];
    auto perf_submit = PerfClock::now();
    r = vkQueueSubmit(queue_, 1, &si, f.done);
    g_perf.submit += PerfMs(perf_submit);
    g_perf.submits++;
    if (r != VK_SUCCESS) {
        lost_ = true;  // the fence is reset and was never submitted: waiting on it would never end
        if (r == VK_ERROR_DEVICE_LOST)
            app::Fail(app::kExitGpuLost, L"The graphics driver stopped responding (Vulkan device lost).");
        LOG_FIRST(4, "vulkan: vkQueueSubmit failed (%s)", ResultName(r));
        return false;
    }
    if (shot) {  // one frame's wait, only on the press
        vkWaitForFences(device_, 1, &f.done, VK_TRUE, UINT64_MAX);
        ShotSave(shot_w, shot_h);
    }

    VkPresentInfoKHR pi{VK_STRUCTURE_TYPE_PRESENT_INFO_KHR};
    pi.waitSemaphoreCount = 1;
    pi.pWaitSemaphores = &rendered_[index];
    pi.swapchainCount = 1;
    pi.pSwapchains = &swap_;
    pi.pImageIndices = &index;
    auto perf_queue_present = PerfClock::now();
    r = vkQueuePresentKHR(queue_, &pi);
    double presented = PerfMs(perf_queue_present);
    g_perf.qpresent += presented;
    g_perf.swap += presented;
    frame_ = (frame_ + 1) % kFrames;
    last_draw_.valid = false;  // "the draw before" stays within a frame
#ifdef __ANDROID__
    // VK_SUBOPTIMAL_KHR is what a panel the compositor turns for us gives every frame (see CreateSwapchain); a new swapchain would be no better
    if (r == VK_SUBOPTIMAL_KHR) r = VK_SUCCESS;
#endif
#ifdef __ANDROID__
    if (r == VK_ERROR_SURFACE_LOST_KHR) {
        LOGR("vulkan: the surface is lost (present)");
        surface_lost_ = true;
        return false;
    }
#endif
    if (r == VK_ERROR_OUT_OF_DATE_KHR || r == VK_SUBOPTIMAL_KHR) {
        vkDeviceWaitIdle(device_);
        if (!CreateSwapchain()) LOG_FIRST(4, "vulkan: the swapchain could not be made again: %s", error_.c_str());
    } else if (r != VK_SUCCESS) {
        LOG_FIRST(4, "vulkan: vkQueuePresentKHR failed (%s)", ResultName(r));
        PresentFailed(ResultName(r));
        return true;
    }
    if (!first_presented_ && r != VK_ERROR_OUT_OF_DATE_KHR) {
        // with a black screen in a player's log, this line tells "presents without an error and shows nothing" from a
        // Vulkan that never got this far
        first_presented_ = true;
        LOGR("vulkan: first frame presented %.1f s after Vulkan started, %ux%u, swapchain format %d, v-sync %s",
             std::chrono::duration<double>(PerfClock::now() - started_).count(), extent_.width, extent_.height,
             int(swap_fmt_), vsync_ ? "on" : "off");
#ifdef _WIN32
        app::VulkanCheckDone();
#endif
    }
    return true;
}

}  // namespace

std::unique_ptr<Backend> CreateVulkanBackend() { return std::make_unique<VkBackend>(); }

}  // namespace gpu
