// Anti-aliasing's rules that need no GPU (runtime/gpu/msaa.h): the sample count the setting gets on cards that take different counts, the
// counts a card is said to take, and the multisampled twin's carry-over pass compiled to SPIR-V as the Vulkan renderer compiles it (the SPIR-V
// is written to the folder given, for spirv-val). Prints PASS or FAIL for each; exits 1 on a FAIL.
//   msaa_check <folder for the .spv files>
#include <cstdio>
#include <string>
#include <vector>

#include "gpu/msaa.h"
#include "gpu/spirv.h"

namespace {
int g_bad = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) g_bad++;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: msaa_check <folder for the .spv files>\n");
        return 2;
    }
    using gpu::msaa::Pick;
    using gpu::msaa::Supported;
    // a mask of counts as Vulkan's VkSampleCountFlags has them: 1, 2, 4, 8, 16 are the bits 1, 2, 4, 8, 16
    constexpr uint32_t k1 = 1, k2 = 2, k4 = 4, k8 = 8, k16 = 16;
    // the setting's four values on a card that takes everything up to 8, up to 4, up to 2, only 1, and 4 and 8 but not 2
    struct Case {
        const char* card;
        uint32_t supported;
        uint32_t want[4];  // for the setting's 0, 2, 4, 8
    };
    const Case cases[] = {
        {"1, 2, 4, 8", k1 | k2 | k4 | k8, {1, 2, 4, 8}},
        {"1, 2, 4 (no 8)", k1 | k2 | k4, {1, 2, 4, 4}},
        {"1, 2", k1 | k2, {1, 2, 2, 2}},
        {"1 only", k1, {1, 1, 1, 1}},
        {"nothing at all", 0, {1, 1, 1, 1}},
        {"1, 4, 8 (no 2)", k1 | k4 | k8, {1, 1, 4, 8}},
        {"1, 2, 8 (no 4)", k1 | k2 | k8, {1, 2, 2, 8}},
        {"1 to 16", k1 | k2 | k4 | k8 | k16, {1, 2, 4, 8}},
    };
    const uint32_t settings[4] = {0, 2, 4, 8};
    for (const Case& c : cases)
        for (int i = 0; i < 4; i++) {
            const uint32_t got = Pick(settings[i], c.supported);
            Check(got == c.want[i], "a card that takes " + std::string(c.card) + ": the setting " + std::to_string(settings[i]) + " draws with " + std::to_string(got) +
                                        " (want " + std::to_string(c.want[i]) + ")");
        }
    // never above the setting, never a count the card lacks, and what is odd is rounded down
    bool never_above = true, never_lacking = true;
    for (uint32_t mask = 0; mask < 64; mask++)
        for (uint32_t want = 0; want <= 17; want++) {
            const uint32_t n = Pick(want, mask);
            if (n > 1 && n > want) never_above = false;
            if (n > 1 && !(mask & n)) never_lacking = false;
            if (n != 1 && (n & (n - 1)) != 0) never_above = false;
        }
    Check(never_above, "over every mask of counts and every setting from 0 to 17: never above the setting, and always 1, 2, 4 or 8");
    Check(never_lacking, "and never a count the card lacks");
    Check(Pick(3, 2 | 4 | 8) == 2 && Pick(6, 2 | 4 | 8) == 4 && Pick(100, 2 | 4 | 8) == 8, "a setting that is not a count is lowered to the count below it, and 8 is the most");
    // the counts a card takes: every list has to have it
    Check(Supported(0xF, 0xF, 0xF, 0xF, 0xF) == (k2 | k4 | k8), "the lists all say 1, 2, 4, 8: 2, 4 and 8 are offered (1 is the plain target)");
    Check(Supported(0x7F, 0x7F, 0x7F, 0x7F, 0x7F) == (k2 | k4 | k8), "a card that takes up to 64 is offered no more than 8");
    Check(Supported(0xF, 0xF, 0x7, 0xF, 0xF) == (k2 | k4), "the stencil buffer takes no 8: nor does the frame");
    Check(Supported(0xF, 0xF, 0xF, 0xF, 0x3) == k2, "the depth format takes only 2 in a list of its own: 2");
    Check(Supported(0xF, 0x1, 0xF, 0xF, 0xF) == 0, "the depth buffer takes no samples: none");

    // the pass that carries the plain target's pixels into the twin
    struct Entry {
        const char* name;
        gpu::spirv::Stage stage;
    };
    const Entry entries[] = {{"vs", gpu::spirv::Stage::Vertex}, {"psmain", gpu::spirv::Stage::Pixel}};
    for (const Entry& e : entries) {
        std::vector<uint32_t> code;
        std::string error;
        const bool ok = gpu::spirv::Compile(gpu::msaa::kUpHlsl, e.name, e.stage, code, error);
        Check(ok, std::string("the carry-over pass's ") + e.name + " compiles to SPIR-V (" + std::to_string(code.size()) + " words)" + (ok ? "" : ": " + error));
        if (!ok) continue;
        const std::string path = std::string(argv[1]) + "/up_" + e.name + ".spv";
        if (FILE* f = std::fopen(path.c_str(), "wb")) {
            std::fwrite(code.data(), 4, code.size(), f);
            std::fclose(f);
        }
    }
    return g_bad ? 1 : 0;
}
