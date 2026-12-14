// The pixel shader a texture flag changes (runtime/gpu/shaders.cpp PixelHlsl), without a window or a GPU: for a fixed function key and a
// programmable one, each of the flags that make a stage's fetch different (kTexWide, kTexSharp, kTexSmooth) must put its own tap function
// in the source, the plain one must not have any, the pixel key of each must hash differently (a flag left out of the key would make
// the Vulkan renderer's shader cache hand a stage the shader of another), and each source must compile to SPIR-V as the Vulkan
// renderer compiles it (written to the folder given, for spirv-val). kTexWide is the glow chain's: an upscaled target read by a pass
// into a smaller one, whose taps each average a box of console texels; Vulkan sets it as Direct3D 12 does (VkBackend::BindTexture).
// Prints PASS or FAIL for each; exits 1 on a FAIL.
//   pixel_flags_check <folder for the .spv files>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "gpu/shaders.h"
#include "gpu/spirv.h"

namespace {
// D3DTOP_SELECTARG1 of D3DTA_TEXTURE, alpha the same
gpu::PixelKey Fixed(uint8_t flags) {
    gpu::PixelKey k;
    std::memset(&k, 0, sizeof(k));
    k.ff[0][0] = 2, k.ff[0][1] = 2;
    k.ff[0][4] = 2, k.ff[0][5] = 2;
    k.tex[0].kind = gpu::kTex2D;
    k.tex[0].flags = flags;
    return k;
}
// one combiner stage after texture 0 read as a projected 2D texture (PS_TEXTUREMODES 1)
gpu::PixelKey Programmable(uint8_t flags) {
    gpu::PixelKey k;
    std::memset(&k, 0, sizeof(k));
    k.programmable = 1;
    k.count = 1;
    k.tex_modes = 1;
    k.tex[0].kind = gpu::kTex2D;
    k.tex[0].flags = flags;
    return k;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: pixel_flags_check <folder for the .spv files>\n");
        return 2;
    }
    struct Flag {
        const char* name;
        uint8_t bits;
        const char* tap;  // what the fetch calls
    };
    const Flag flags[] = {{"none", 0, nullptr},
                          {"wide", gpu::kTexWide, "spreadtap(tex0"},
                          {"sharp", gpu::kTexSharp, "sharptap(tex0"},
                          {"smooth", gpu::kTexSmooth, "smoothtap(tex0"}};
    struct Make {
        const char* name;
        const char* tag;
        gpu::PixelKey (*make)(uint8_t);
    };
    const Make makes[] = {{"fixed function", "ff", Fixed}, {"programmable", "prog", Programmable}};
    int bad = 0;
    auto say = [&](bool ok, const std::string& what) {
        std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
        if (!ok) bad++;
    };
    for (const Make& m : makes) {
        uint64_t keys[std::size(flags)];
        for (size_t f = 0; f < std::size(flags); f++) {
            const gpu::PixelKey k = m.make(flags[f].bits);
            keys[f] = gpu::Hash(&k, sizeof(k));
            const std::string hlsl = gpu::PixelHlsl(k);
            // the helpers are in every source; a call is "tapfn(tex0", which the helpers' own definitions ("tapfn(Texture2D") are not
            for (size_t g = 0; g < std::size(flags); g++) {
                if (!flags[g].tap) continue;
                const bool has = hlsl.find(flags[g].tap) != std::string::npos;
                say(has == (g == f), std::string(m.name) + ", " + flags[f].name + ": " + (g == f ? "calls " : "does not call ") + flags[g].tap + ")");
            }
            std::vector<uint32_t> code;
            std::string error;
            const bool ok = gpu::spirv::Compile(hlsl, "main", gpu::spirv::Stage::Pixel, code, error);
            say(ok, std::string(m.name) + ", " + flags[f].name + ": compiles to SPIR-V (" + std::to_string(code.size()) + " words)" + (ok ? "" : ": " + error));
            if (!ok) continue;
            const std::string path = std::string(argv[1]) + "/pixel_" + m.tag + "_" + flags[f].name + ".spv";
            if (FILE* out = std::fopen(path.c_str(), "wb")) {
                std::fwrite(code.data(), 4, code.size(), out);
                std::fclose(out);
            }
        }
        bool distinct = true;
        for (size_t a = 0; a < std::size(flags); a++)
            for (size_t b = a + 1; b < std::size(flags); b++) distinct = distinct && keys[a] != keys[b];
        say(distinct, std::string(m.name) + ": the pixel key differs for each texture flag");
    }
    return bad ? 1 : 0;
}
