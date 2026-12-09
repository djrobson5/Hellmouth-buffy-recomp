// The soft shadow edge passes' HLSL (sdk/runtime/gpu/shadow.h) compiled as the Vulkan renderer compiles it, one entry point at a
// time, to SPIR-V; the SPIR-V is written to the folder given, for spirv-val. Also the rules of the blur's taps for some picture
// heights. Prints PASS or FAIL for each; exits 1 on a FAIL.
//   shadow_check <folder for the .spv files>
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "gpu/shadow.h"
#include "gpu/spirv.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: shadow_check <folder for the .spv files>\n");
        return 2;
    }
    struct Entry {
        const char* name;
        gpu::spirv::Stage stage;
    };
    const Entry entries[] = {{"vs", gpu::spirv::Stage::Vertex},
                             {"maskmain", gpu::spirv::Stage::Pixel},
                             {"blurmain", gpu::spirv::Stage::Pixel},
                             {"applymain", gpu::spirv::Stage::Pixel}};
    int bad = 0;
    for (const Entry& e : entries) {
        std::vector<uint32_t> code;
        std::string error;
        const bool ok = gpu::spirv::Compile(gpu::shadow::kHlsl, e.name, e.stage, code, error);
        std::printf("%s  %s compiles to SPIR-V (%zu words)%s%s\n", ok ? "PASS" : "FAIL", e.name, code.size(), ok ? "" : ": ", ok ? "" : error.c_str());
        if (!ok) {
            bad++;
            continue;
        }
        const std::string path = std::string(argv[1]) + "/" + e.name + ".spv";
        if (FILE* f = std::fopen(path.c_str(), "wb")) {
            std::fwrite(code.data(), 4, code.size(), f);
            std::fclose(f);
        }
    }
    // the blur's taps: the reach is kEdgeWidth in pixels of a 480 line picture, at most kMaxTaps taps each side, and the taps reach as
    // far as the reach says (with the last tap's weight above 0), whatever the height
    for (uint32_t h : {240u, 480u, 720u, 1080u, 1440u, 2160u, 4320u}) {
        const gpu::shadow::Blur b = gpu::shadow::BlurFor(h);
        const float want = gpu::shadow::kEdgeWidth * float(h) / 480.0f;
        const float last = float(b.taps) * b.step;  // the furthest tap, in pixels
        const bool ok = std::fabs(b.reach - want) < 1e-4f && b.taps >= 1 && b.taps <= gpu::shadow::kMaxTaps && b.step >= 1.0f &&
                        last >= b.reach - 1e-3f && last < b.reach + b.step + 1e-3f && 1.0f - last / (b.reach + b.step) > 0.0f;
        std::printf("%s  height %u: reach %.2f px, %d taps of %.2f px each side\n", ok ? "PASS" : "FAIL", h, b.reach, b.taps, b.step);
        if (!ok) bad++;
    }
    return bad ? 1 : 0;
}
