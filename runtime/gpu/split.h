#pragma once
#include <cstdint>
#include <vector>

// Which part of a vertex program that lights a vertex (a point light or two, read from constants, written to oD0) could run for each pixel
// instead, and what the vertex shader would then have to hand over. Pure analysis of the microcode: no GPU, no game memory, and nothing
// that VertexProgramHlsl draws changes.
//
// The unit is one lane of one half (MAC or ILU) of one instruction: it reads some lanes of the operands it names and defines the
// lane of its destination. oD0's four lanes are traced backward through those reads.
//   vertex side  every lane in oD0's trace that reads a vertex attribute, a constant indexed by a0 or oPos (R12), and everything those
//                lanes read in turn: it needs the vertex
//   pixel side   the rest of oD0's trace: it reads only constants, other pixel lanes and values of the vertex side
//   cut          the lanes the pixel side reads that the vertex side defines (and an oD0 lane the vertex side defines): what the
//                vertex shader would pass on, one value for each lane (a half that gives one result to all its lanes, dp3 dph dp4 rcp rcc
//                rsq, is one value)
// Writes happen in the order VertexProgramHlsl emits them: the MAC half's register, the ILU half's (R1 when there is a MAC half too),
// then the output; every operand is read before any of them.
namespace gpu {

enum class VpHalf : uint8_t { Mac, Ilu };

// register numbers of the analysis: 0 to 11 temporaries, 12 oPos (R12, and an output number 0), kVpRegOut + n an output register n
// (oD0 is kVpRegOut + 3), as the microcode numbers them
inline constexpr int kVpRegOut = 16;
inline constexpr int kVpRegOD0 = kVpRegOut + 3;

// what the caller knows of the game: the constants that carry the lights, and how much the vertex shader may pass on
struct VpSplitLimits {
    struct Range {
        uint32_t first, last;  // constant registers, both inclusive
    };
    std::vector<Range> light;       // a program whose pixel side reads none of these has nothing per pixel to gain
    uint32_t max_cut_float4 = 4;    // the cut's values, four to a float4, at most
};

enum class VpSplitFallback : uint8_t {
    None,                // it qualifies
    NoOD0,               // the program never writes oD0
    ReadsBadRegister,    // it reads a temporary above R12
    WritesBackColor,     // it writes oB0 or oB1 (two sided lighting)
    PixelReadsVertex,    // the pixel side would read a vertex attribute, a constant indexed by a0 or oPos (the rule should not allow it)
    NoLightConstant,     // the pixel side reads no constant of the light ranges
    CutTooBig,           // more values to hand over than max_cut_float4 holds
};
const char* VpFallbackText(VpSplitFallback f);

// a lane of a register read by the pixel side, defined by a lane of a half the vertex side runs
struct VpCutEntry {
    int reg;        // the register the pixel side reads (kVpRegOD0 for oD0 itself)
    int lane;       // 0 to 3 (x y z w), also the lane of the defining half
    int instr;      // the instruction that defines it (its place in the program, counting those that do nothing)
    VpHalf half;
};

// a half the pixel side runs, with the lanes it runs
struct VpPixelHalf {
    int instr;
    VpHalf half;
    uint8_t lanes;   // bit n set: lane n
    uint16_t feeds;  // bit o set: output o (the microcode's number: 0 oPos, 4 oD1, 5 oFog, 6 oPts, 7 oB0, 8 oB1, 9 to 12 oT0 to oT3)
                     // also needs one of these lanes, so the vertex shader has to keep that half
};

// a cut register lane that the pixel side writes again after the cut value was read: seeded from the cut, it holds the pixel side's
// own value from then on
struct VpCutOverwrite {
    int reg, lane;
    int write_instr;     // the first pixel write of it after the cut's defining instruction
    int last_cut_read;   // the last pixel read of the cut value
};

struct VpSplit {
    bool qualifies = false;
    VpSplitFallback fallback = VpSplitFallback::None;
    std::vector<VpCutEntry> cut;               // by register, lane, then defining instruction
    int cut_values = 0;                        // distinct values in it
    int cut_float4 = 0;                        // cut_values four to a float4, rounded up
    std::vector<VpPixelHalf> pixel;            // in program order, the MAC half first
    std::vector<VpCutOverwrite> cut_overwritten;
    // cut values that cannot be seeded into registers at the top of a pixel shader as they are: two different values read through one
    // register lane, or a pixel write to a cut lane before the last read of the cut value in it. 0 for every program of the game
    // surveyed; the cut and pixel halves are right either way, a user that seeds registers has to look at it.
    int seed_conflicts = 0;
    int instructions = 0;                      // in the program, counting those that do nothing
    int vertex_halves = 0;                     // halves with a lane on the vertex side, in oD0's trace
};

// words: the microcode, four to an instruction; regs: the v registers the draw supplies, as for VertexProgramHlsl
VpSplit SplitVertexProgram(const std::vector<uint32_t>& words, uint16_t regs, const VpSplitLimits& limits);

}  // namespace gpu
