// The ambient occlusion passes' HLSL (sdk/runtime/gpu/ao.h) compiled as the Vulkan renderer compiles it, one entry point at a
// time, to SPIR-V; the SPIR-V is written to the folder given, for spirv-val. Prints PASS or FAIL for each; exits 1 on a FAIL.
//   ao_check <folder>
#include <cstdio>
#include <string>
#include <vector>

#include "gpu/ao.h"
#include "gpu/spirv.h"

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: ao_check <folder for the .spv files>\n");
        return 2;
    }
    struct Entry {
        const char* name;
        gpu::spirv::Stage stage;
    };
    const Entry entries[] = {{"vs", gpu::spirv::Stage::Vertex},
                             {"aomain", gpu::spirv::Stage::Pixel},
                             {"blurmain", gpu::spirv::Stage::Pixel},
                             {"applymain", gpu::spirv::Stage::Pixel}};
    int bad = 0;
    for (const Entry& e : entries) {
        std::vector<uint32_t> code;
        std::string error;
        const bool ok = gpu::spirv::Compile(gpu::ao::kHlsl, e.name, e.stage, code, error);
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
    return bad ? 1 : 0;
}
