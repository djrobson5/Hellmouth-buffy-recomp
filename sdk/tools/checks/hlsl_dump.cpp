// VertexProgramHlsl's output for a set of programs, in one file: the made up ones of tools/checks/split_cases.h, the .expect files of a folder
// (tools/checks/split_expect.py, the game's own programs) if one is given, and some thousands of random microcode words that reach every opcode,
// mask and register field the decoder has. tools/checks/check_split.sh builds it against the shaders.cpp of a commit before the decoding was
// shared (git show) and against the one in the tree, and compares the two files byte for byte.
//   hlsl_dump <output file> [folder of .expect files]
#include <cstdint>
#include <cstdio>
#include <random>
#include <string>
#include <vector>

#include "gpu/shaders.h"
#include "split_cases.h"
#include "split_expect.h"

namespace {
uint64_t Fnv(const std::string& s) {
    uint64_t h = 1469598103934665603ull;
    for (unsigned char c : s) h = (h ^ c) * 1099511628211ull;
    return h;
}
}  // namespace

int main(int argc, char** argv) {
    if (argc < 2) {
        std::fprintf(stderr, "usage: hlsl_dump <output file> [folder of .expect files]\n");
        return 2;
    }
    FILE* out = std::fopen(argv[1], "wb");
    if (!out) return 2;
    size_t n = 0;
    auto put = [&](const std::string& head, const std::vector<uint32_t>& words, uint16_t regs, bool whole) {
        const std::string h = gpu::VertexProgramHlsl(words, regs);
        if (whole) std::fprintf(out, "== %s regs %u\n%s\n", head.c_str(), regs, h.c_str());
        else std::fprintf(out, "== %s regs %u words %zu length %zu hash %016llx\n", head.c_str(), regs, words.size(), h.size(), (unsigned long long)Fnv(h));
        n++;
    };
    for (const auto& c : splitcases::Cases()) put(std::string("case ") + c.name, c.words, c.regs, true);
    if (argc > 2)
        for (const auto& p : splitexpect::Files(argv[2])) {
            splitexpect::Expect e;
            if (splitexpect::Load(p, e)) put("fixture " + e.name, e.words, e.regs, true);
        }
    std::mt19937 rng(119);
    for (int i = 0; i < 4000; i++) {
        std::vector<uint32_t> w(size_t(1 + rng() % 30) * 4);
        for (auto& x : w) x = uint32_t(rng());
        for (size_t k = 3; k < w.size(); k += 4) w[k] &= ~1u;       // no early end,
        if (rng() % 8) w[w.size() - 1] |= 1u;                       // mostly an end
        if (rng() % 16 == 0) w.resize(w.size() - 1 - rng() % 3);    // sometimes cut off inside an instruction
        const uint16_t regs[3] = {0, 0xFFFF, uint16_t(rng())};
        put("random " + std::to_string(i), w, regs[i % 3], false);
    }
    std::fclose(out);
    std::printf("%zu programs written\n", n);
    return 0;
}
