// The split of a vertex program into what runs for each vertex and what could run for each pixel (runtime/gpu/split.cpp), without a
// window, a GPU or the game. Prints PASS or FAIL for each check; exits 1 on a FAIL.
//   split_check [folder of .expect files]
// Without the folder: made up programs (tools/checks/split_cases.h: an ILU and a MAC half writing R1 and another register, an a0 indexed read, a
// read of oPos as R12, a cut register the pixel side writes again, a lane split across the sides, a program with no light constant, one
// that writes oB0, a cut too big) and random microcode, which must not make the analysis fail or contradict itself. With it, also each
// program of the folder (the game's own, dumped for the survey and turned to text by tools/checks/split_expect.py, never in the repository)
// against what the survey's split.py made of it: the same cut, the same pixel halves and lanes, the same halves another output needs.
// tools/checks/check_split.sh builds and runs it.
#include <algorithm>
#include <cstdio>
#include <map>
#include <random>
#include <set>
#include <string>
#include <vector>

#include "gpu/split.h"
#include "gpu/vp_decode.h"
#include "split_cases.h"
#include "split_expect.h"

namespace {

int g_fail = 0, g_pass = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    (ok ? g_pass : g_fail)++;
}

std::string F(const char* fmt, ...) __attribute__((format(printf, 1, 2)));
std::string F(const char* fmt, ...) {
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    return buf;
}

const char* RegName(int reg, char* buf) {
    if (reg < 12) std::snprintf(buf, 16, "R%d", reg);
    else if (reg == 12) std::snprintf(buf, 16, "oPos");
    else std::snprintf(buf, 16, "%s", gpu::kVpOut[reg - gpu::kVpRegOut]);
    return buf;
}
char HalfName(gpu::VpHalf h) { return h == gpu::VpHalf::Mac ? 'M' : 'I'; }

const char* kFallbackName[] = {"None", "NoOD0", "ReadsBadRegister", "WritesBackColor", "PixelReadsVertex", "NoLightConstant", "CutTooBig"};

// the split as lines of text, in the form tools/checks/split_expect.py writes them
std::vector<std::string> Facts(const gpu::VpSplit& s) {
    std::vector<std::string> r;
    char b[16];
    for (const auto& c : s.cut) r.push_back(F("cut %s.%c i%d.%c", RegName(c.reg, b), "xyzw"[c.lane], c.instr, HalfName(c.half)));
    for (const auto& h : s.pixel) {
        std::string lanes;
        for (int l = 0; l < 4; l++)
            if ((h.lanes >> l) & 1) lanes += "xyzw"[l];
        r.push_back(F("pix i%d.%c %s", h.instr, HalfName(h.half), lanes.c_str()));
        for (int o = 0; o < 16; o++)
            if ((h.feeds >> o) & 1) r.push_back(F("feed %s i%d.%c", gpu::kVpOut[o], h.instr, HalfName(h.half)));
    }
    for (const auto& o : s.cut_overwritten) r.push_back(F("overwritten %s.%c i%d i%d", RegName(o.reg, b), "xyzw"[o.lane], o.write_instr, o.last_cut_read));
    r.push_back(F("conflicts %d", s.seed_conflicts));
    r.push_back(F("cutvalues %d", s.cut_values));
    r.push_back(F("float4 %d", s.cut_float4));
    r.push_back(F("vertexhalves %d", s.vertex_halves));
    r.push_back(F("instructions %d", s.instructions));
    r.push_back(F("qualifies %d", s.qualifies ? 1 : 0));
    r.push_back(F("fallback %s", kFallbackName[int(s.fallback)]));
    return r;
}

std::string Kind(const std::string& line) { return line.substr(0, line.find(' ')); }

// the lines of one kind, sorted
std::vector<std::string> Of(const std::vector<std::string>& lines, const std::string& kind) {
    std::vector<std::string> r;
    for (const auto& l : lines)
        if (Kind(l) == kind) r.push_back(l);
    std::sort(r.begin(), r.end());
    return r;
}

std::string Join(const std::vector<std::string>& v) {
    std::string s;
    for (const auto& x : v) s += (s.empty() ? "" : "; ") + x;
    return s.empty() ? "(none)" : s;
}

// compares the kinds of line the expected side names; returns what differs
std::string Diff(const std::vector<std::string>& want, const std::vector<std::string>& got, const std::set<std::string>& kinds) {
    std::string d;
    for (const auto& k : kinds) {
        auto w = Of(want, k), g = Of(got, k);
        if (w != g) d += F("\n      %s: want %s\n      %*s  got  %s", k.c_str(), Join(w).c_str(), int(k.size()), "", Join(g).c_str());
    }
    return d;
}

std::vector<std::string> Lines(const std::string& text) {
    std::vector<std::string> r;
    size_t a = 0;
    while (a < text.size()) {
        size_t b = text.find('\n', a);
        if (b == std::string::npos) b = text.size();
        if (b > a) r.push_back(text.substr(a, b - a));
        a = b + 1;
    }
    return r;
}

gpu::VpSplitLimits Limits(uint32_t max_float4) {
    gpu::VpSplitLimits l;
    l.light = {{170, 181}, {105, 112}};  // the lights' constant registers of the game the survey's fixtures come from
    l.max_cut_float4 = max_float4;
    return l;
}

void RunCases() {
    for (const auto& c : splitcases::Cases()) {
        gpu::VpSplit s = gpu::SplitVertexProgram(c.words, c.regs, Limits(c.max_float4));
        auto want = Lines(c.expect), got = Facts(s);
        std::set<std::string> kinds;
        for (const auto& l : want) kinds.insert(Kind(l));
        std::string d = Diff(want, got, kinds);
        Check(d.empty(), std::string("case: ") + c.name + d);
    }
}

// random microcode: nothing may fail, and the result must agree with itself
void RunRandom() {
    std::mt19937 rng(119);
    int bad = 0, qualify = 0;
    std::string first;
    const int kPrograms = 6000;
    for (int i = 0; i < kPrograms; i++) {
        std::vector<uint32_t> w(size_t(1 + rng() % 40) * 4);
        for (auto& x : w) x = uint32_t(rng());
        for (size_t k = 3; k < w.size(); k += 4) w[k] &= ~1u;
        w[w.size() - 1] |= 1u;
        if (i % 2) {  // a program that is more like the game's: a v register or constant in most operands, no wild registers
            for (size_t k = 0; k + 3 < w.size(); k += 4) {
                w[k + 1] &= ~(0xFu << 21);
                w[k + 1] |= (1 + rng() % 12) << 21;
                w[k + 3] &= ~(0xFu << 20);
                w[k + 3] |= (rng() % 8) << 20;
            }
        }
        const uint16_t regs = i % 3 == 0 ? 0 : uint16_t(rng());
        gpu::VpSplit s = gpu::SplitVertexProgram(w, regs, Limits(4));
        std::string why;
        if (s.cut_float4 != (s.cut_values + 3) / 4) why = "float4 is not the values by four, rounded up";
        else if (s.cut.size() < size_t(s.cut_values)) why = "fewer entries in the cut than values";
        else if (s.qualifies != (s.fallback == gpu::VpSplitFallback::None)) why = "qualifies and fallback disagree";
        else if (s.qualifies && s.cut_float4 > 4) why = "qualifies with a cut over the limit";
        else if (s.qualifies && s.pixel.empty()) why = "qualifies with no pixel side";
        for (const auto& h : s.pixel)
            if (!h.lanes || h.instr < 0 || h.instr >= s.instructions) why = "a pixel half with no lanes or outside the program";
        for (const auto& c : s.cut)
            if (c.instr < 0 || c.instr >= s.instructions || c.lane < 0 || c.lane > 3) why = "a cut entry outside the program";
        qualify += s.qualifies;
        if (!why.empty()) {
            bad++;
            if (first.empty()) first = F("program %d: %s", i, why.c_str());
        }
    }
    Check(bad == 0, F("%d random programs analysed, each consistent (%d qualify)%s%s", kPrograms, qualify, bad ? ": " : "", first.c_str()));
}

// the game's own programs against what split.py made of them
void RunFixtures(const std::string& dir) {
    const std::set<std::string> kinds = {"cut", "pix", "feed", "overwritten", "conflicts", "cutvalues", "float4", "vertexhalves", "instructions", "qualifies"};
    int n = 0;
    for (const auto& p : splitexpect::Files(dir)) {
        splitexpect::Expect e;
        if (!splitexpect::Load(p, e)) {
            Check(false, "fixture " + p.filename().string() + " cannot be read");
            continue;
        }
        n++;
        gpu::VpSplit s = gpu::SplitVertexProgram(e.words, e.regs, Limits(4));
        auto got = Facts(s);
        std::string d = Diff(e.lines, got, kinds);
        std::string regs;  // the cut by register, as the survey prints it
        std::map<std::string, std::string> by;
        for (const auto& c : s.cut) {
            char b[16];
            std::string& l = by[RegName(c.reg, b)];
            if (l.find("xyzw"[c.lane]) == std::string::npos) l += "xyzw"[c.lane];
        }
        for (const auto& [r, l] : by) regs += (regs.empty() ? "" : " ") + r + "." + l;
        Check(d.empty(), F("fixture %s: %d words, cut %s (%d values, %d float4), %zu pixel halves, vertex halves %d, %s%s", e.name.c_str(),
                           int(e.words.size()), regs.c_str(), s.cut_values, s.cut_float4, s.pixel.size(), s.vertex_halves,
                           s.qualifies ? "qualifies" : gpu::VpFallbackText(s.fallback), d.c_str()));
    }
    Check(n > 0, F("%d fixtures compared with the survey's split.py", n));
}

}  // namespace

int main(int argc, char** argv) {
    RunCases();
    RunRandom();
    if (argc > 1) RunFixtures(argv[1]);
    else std::printf("SKIP  fixtures: no folder given, so the game's own programs were not compared with the survey's split\n");
    std::printf("%d checks passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
