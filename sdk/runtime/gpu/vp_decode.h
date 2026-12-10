#pragma once
#include <cstdint>

// The NV2A vertex program microcode's fields, one place for everything that reads them: VertexProgramHlsl (shaders.cpp) and the
// analysis of which part of a program is per vertex and which could run per pixel (split.cpp). An instruction is four words.
namespace gpu {

// the microcode fields
struct VpTok {
    const uint32_t* t;
    uint32_t f(int sub, int bit, int len) const { return (t[sub] >> bit) & ((1u << len) - 1); }
};

// an output register's name by the microcode's output number, empty where it has none
inline constexpr const char* kVpOut[16] = {"oPos", "", "", "oD0", "oD1", "oFog", "oPts", "oB0", "oB1", "oT0", "oT1", "oT2", "oT3", "", "", ""};

enum VpSrcKind : uint8_t { kVpTemp, kVpInput, kVpConst };

// one of an instruction's three operands, A 0, B 1, C 2
struct VpOperand {
    bool neg = false;
    uint8_t sw[4] = {};      // the swizzle, lane by lane
    VpSrcKind kind = kVpConst;
    uint32_t reg = 0;        // kVpTemp: the temporary (12 reads oPos); kVpInput: the v register
    uint32_t cidx = 0;       // kVpConst: the constant, or the offset from a0
    bool rel = false;        // kVpConst: indexed by a0
};

inline VpOperand VpDecodeOperand(const VpTok& k, int which) {
    uint32_t sw[4], reg, mux;
    VpOperand o;
    if (which == 0) {
        o.neg = k.f(1, 8, 1);
        sw[0] = k.f(1, 6, 2), sw[1] = k.f(1, 4, 2), sw[2] = k.f(1, 2, 2), sw[3] = k.f(1, 0, 2);
        reg = k.f(2, 28, 4), mux = k.f(2, 26, 2);
    } else if (which == 1) {
        o.neg = k.f(2, 25, 1);
        sw[0] = k.f(2, 23, 2), sw[1] = k.f(2, 21, 2), sw[2] = k.f(2, 19, 2), sw[3] = k.f(2, 17, 2);
        reg = k.f(2, 13, 4), mux = k.f(2, 11, 2);
    } else {
        o.neg = k.f(2, 10, 1);
        sw[0] = k.f(2, 8, 2), sw[1] = k.f(2, 6, 2), sw[2] = k.f(2, 4, 2), sw[3] = k.f(2, 2, 2);
        reg = k.f(2, 0, 2) << 2 | k.f(3, 30, 2), mux = k.f(3, 28, 2);
        uint32_t ilu = k.f(1, 25, 3);
        if (ilu >= 2 && ilu <= 6) sw[1] = sw[2] = sw[3] = sw[0];  // scalar ops read x
    }
    for (int i = 0; i < 4; i++) o.sw[i] = uint8_t(sw[i]);
    // mux: 1 temporary (R12 reads oPos), 2 input, 3 constant
    if (mux == 1) {
        o.kind = kVpTemp;
        o.reg = reg;
    } else if (mux == 2) {
        o.kind = kVpInput;
        o.reg = k.f(1, 9, 4);
    } else {
        o.kind = kVpConst;
        o.cidx = k.f(1, 13, 8);
        o.rel = k.f(3, 1, 1);
    }
    return o;
}

// one instruction's two halves (MAC, ILU) and where they write. Masks are the microcode's: bit 3 x, 2 y, 1 z, 0 w, so
// a mask of 0 is no write. A MAC result that goes to R1 while the ILU half is also there is dropped, the ILU half
// takes R1 whenever there is a MAC half (the ILU half's own register field is then not used), and R12 is oPos.
struct VpInstr {
    uint32_t mac = 0, ilu = 0;      // MAC opcode 0 to 13 (13 arl), ILU opcode 0 to 7
    uint32_t mac_reg = 0, mac_mask = 0;  // the MAC half's temporary; 0 mask: none (an arl writes a0, not a temporary)
    uint32_t ilu_reg = 0, ilu_mask = 0;
    bool writes_out = false;        // an output register is written, from the ILU half when use_ilu
    uint32_t out = 0, out_mask = 0; // its number (0 oPos, 3 oD0 ...) and the instruction's output mask
    bool use_ilu = false;
    bool last = false;
};

inline VpInstr VpDecode(const VpTok& k) {
    VpInstr in;
    in.mac = k.f(1, 21, 4), in.ilu = k.f(1, 25, 3);
    uint32_t r = k.f(3, 20, 4), omask = k.f(3, 12, 4);
    if (in.mac && in.mac != 13) {
        uint32_t m = k.f(3, 24, 4);
        if (in.ilu && r == 1) m = 0;
        if (m && r <= 12) in.mac_reg = r, in.mac_mask = m;
    }
    if (in.ilu) {
        uint32_t m = k.f(3, 16, 4), ir = in.mac ? 1 : r;
        if (m && ir <= 12) in.ilu_reg = ir, in.ilu_mask = m;
    }
    in.use_ilu = k.f(3, 2, 1) == 1;
    if (omask && k.f(3, 11, 1) && ((in.use_ilu && in.ilu) || (!in.use_ilu && in.mac && in.mac != 13))) {
        uint32_t o = k.f(3, 3, 8) & 0xF;
        if (kVpOut[o][0]) in.writes_out = true, in.out = o, in.out_mask = omask;
    }
    in.last = k.f(3, 0, 1);
    return in;
}

}  // namespace gpu
