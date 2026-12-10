#include "gpu/split.h"

#include <algorithm>
#include <bit>
#include <map>
#include <set>
#include <tuple>

#include "gpu/vp_decode.h"

namespace gpu {

const char* VpFallbackText(VpSplitFallback f) {
    switch (f) {
        case VpSplitFallback::None: return "qualifies";
        case VpSplitFallback::NoOD0: return "the program never writes oD0";
        case VpSplitFallback::ReadsBadRegister: return "the program reads a temporary above R12";
        case VpSplitFallback::WritesBackColor: return "the program writes oB0 or oB1";
        case VpSplitFallback::PixelReadsVertex: return "the pixel side would read data only the vertex has";
        case VpSplitFallback::NoLightConstant: return "the pixel side reads no light constant";
        case VpSplitFallback::CutTooBig: return "the cut is more than the vertex shader may pass on";
    }
    return "";
}

namespace {

// what a lane reads
struct Dep {
    enum Kind : uint8_t {
        kNode,      // a lane some instruction before defined
        kInit,      // a register lane nothing has written yet
        kInput,     // a lane of a v register the draw supplies
        kAbsent,    // a lane of one it does not: the shader's own constant
        kConst,
        kConstRel,  // a constant indexed by a0
    } kind = kInit;
    int node = -1;      // kNode: the defining lane; kConstRel: the arl that set a0, -1 before any
    int reg = 0;        // kNode and kInit: the register read, and
    int lane = 0;       // the lane of it
    uint32_t cidx = 0;  // kConst
};

struct Node {
    int instr;
    VpHalf half;
    int lane;
    uint32_t op;        // the half's opcode
    std::vector<Dep> deps;
};

// the operand lanes a lane of a half reads: (operand 0 A, 1 B, 2 C; lane of the operand as swizzled)
struct Need {
    int n = 0;
    uint8_t op[8], lane[8];
    void add(int o, int l) { op[n] = uint8_t(o), lane[n] = uint8_t(l), n++; }
};

Need MacNeed(uint32_t mac, int L) {
    Need r;
    switch (mac) {
        case 1: r.add(0, L); break;
        case 13: r.add(0, 0); break;
        case 2: case 9: case 10: case 11: case 12: r.add(0, L), r.add(1, L); break;
        case 3: r.add(0, L), r.add(2, L); break;
        case 4: r.add(0, L), r.add(1, L), r.add(2, L); break;
        case 5: for (int i = 0; i < 3; i++) r.add(0, i); for (int i = 0; i < 3; i++) r.add(1, i); break;
        case 6: for (int i = 0; i < 3; i++) r.add(0, i); for (int i = 0; i < 4; i++) r.add(1, i); break;
        case 7: for (int i = 0; i < 4; i++) r.add(0, i); for (int i = 0; i < 4; i++) r.add(1, i); break;
        case 8:  // dst: 1, a.y * b.y, a.z, b.w
            if (L == 1) r.add(0, 1), r.add(1, 1);
            else if (L == 2) r.add(0, 2);
            else if (L == 3) r.add(1, 3);
            break;
        default: break;  // the shader gives (float4)0
    }
    return r;
}

Need IluNeed(uint32_t ilu, int L) {
    Need r;
    switch (ilu) {
        case 1: r.add(2, L); break;
        case 2: case 3: case 4: r.add(2, 0); break;
        case 5: case 6: if (L != 3) r.add(2, 0); break;  // exp, log: lane w is 1
        case 7:  // lit: 1, diffuse, specular, 1
            if (L == 1) r.add(2, 0);
            else if (L == 2) r.add(2, 0), r.add(2, 1), r.add(2, 3);
            break;
        default: break;
    }
    return r;
}

int LaneBits(uint32_t mask) {  // the microcode's mask (bit 3 is x) as bits by lane
    int b = 0;
    for (int i = 0; i < 4; i++)
        if ((mask >> (3 - i)) & 1) b |= 1 << i;
    return b;
}

int OutReg(uint32_t o) { return o == 0 ? 12 : kVpRegOut + int(o); }

constexpr int kRegs = 32;

class Graph {
public:
    std::vector<Node> nodes;
    int cur[kRegs][4];                        // the lane's latest definition, -1 for none
    std::vector<int> defs[kRegs][4];          // every definition of it, in program order
    int a0 = -1;                              // the arl that set a0
    bool writes_back = false;                 // oB0 or oB1
    bool bad_register = false;
    int instructions = 0;

    Graph(const std::vector<uint32_t>& words, uint16_t regs) : regs_(regs) {
        for (auto& r : cur)
            for (int& v : r) v = -1;
        for (size_t n = 0; n + 4 <= words.size(); n += 4) {
            VpTok k{&words[n]};
            VpInstr in = VpDecode(k);
            instructions++;
            if (in.mac || in.ilu) Add(int(n / 4), k, in);
            if (in.last) break;
        }
    }

    // the lanes of oD0 or another output that nothing after defines again
    std::vector<int> Final(int reg) const {
        std::vector<int> r;
        for (int L = 0; L < 4; L++)
            if (cur[reg][L] >= 0) r.push_back(cur[reg][L]);
        return r;
    }

    std::vector<char> Slice(int reg) const {
        std::vector<char> in(nodes.size(), 0);
        std::vector<int> stack = Final(reg);
        while (!stack.empty()) {
            int k = stack.back();
            stack.pop_back();
            if (in[size_t(k)]) continue;
            in[size_t(k)] = 1;
            for (const Dep& d : nodes[size_t(k)].deps)
                if (int r = Source(d); r >= 0) stack.push_back(r);
        }
        return in;
    }

    // the lane a dependency comes from, if it comes from one
    static int Source(const Dep& d) { return d.kind == Dep::kNode || d.kind == Dep::kConstRel ? d.node : -1; }

    static bool VertexOnlyRead(const Node& n) {
        for (const Dep& d : n.deps)
            if (d.kind == Dep::kInput || d.kind == Dep::kConstRel || ((d.kind == Dep::kNode || d.kind == Dep::kInit) && d.reg == 12)) return true;
        return false;
    }

private:
    uint16_t regs_;

    Dep Read(const VpOperand ops[3], int idx, int lane) {
        const VpOperand& op = ops[idx];
        int sl = op.sw[lane];
        Dep d;
        if (op.kind == kVpTemp) {
            // the shader has no register above R12 to read: the program is not one to split
            d.reg = int(op.reg), d.lane = sl;
            int def = -1;
            if (op.reg > 12) bad_register = true;
            else def = cur[d.reg][sl];
            d.kind = def >= 0 ? Dep::kNode : Dep::kInit;
            d.node = def;
        } else if (op.kind == kVpInput) {
            d.kind = (regs_ >> op.reg) & 1 ? Dep::kInput : Dep::kAbsent;
            d.reg = int(op.reg), d.lane = sl;
        } else if (op.rel) {
            d.kind = Dep::kConstRel, d.node = a0, d.cidx = op.cidx, d.lane = sl;
        } else {
            d.kind = Dep::kConst, d.cidx = op.cidx, d.lane = sl;
        }
        return d;
    }

    void Add(int n, const VpTok& k, const VpInstr& in) {
        VpOperand ops[3] = {VpDecodeOperand(k, 0), VpDecodeOperand(k, 1), VpDecodeOperand(k, 2)};
        int mac_lanes = 0, ilu_lanes = 0;
        if (in.mac == 13) mac_lanes |= 1;
        else if (in.mac) mac_lanes |= LaneBits(in.mac_mask);
        if (in.ilu) ilu_lanes |= LaneBits(in.ilu_mask);
        int out_lanes = 0;
        if (in.writes_out) {
            // oFog takes one lane for each bit of the mask, from x
            out_lanes = in.out == 5 ? (1 << std::popcount(in.out_mask)) - 1 : LaneBits(in.out_mask);
            (in.use_ilu ? ilu_lanes : mac_lanes) |= out_lanes;
            if (in.out == 7 || in.out == 8) writes_back = true;
        }
        int made[2][4];
        for (int h = 0; h < 2; h++) {
            for (int L = 0; L < 4; L++) {
                made[h][L] = -1;
                if (!(((h ? ilu_lanes : mac_lanes) >> L) & 1)) continue;
                Node nd{n, h ? VpHalf::Ilu : VpHalf::Mac, L, h ? in.ilu : in.mac, {}};
                Need need = h ? IluNeed(in.ilu, L) : MacNeed(in.mac, L);
                for (int i = 0; i < need.n; i++) nd.deps.push_back(Read(ops, need.op[i], need.lane[i]));
                made[h][L] = int(nodes.size());
                nodes.push_back(std::move(nd));
            }
        }
        auto put = [&](int reg, int L, int node) {
            cur[reg][L] = node;
            defs[reg][L].push_back(node);
        };
        if (in.mac == 13) {
            a0 = made[0][0];
        } else if (in.mac_mask) {
            for (int L = 0; L < 4; L++)
                if ((LaneBits(in.mac_mask) >> L) & 1) put(int(in.mac_reg), L, made[0][L]);
        }
        if (in.ilu_mask) {
            for (int L = 0; L < 4; L++)
                if ((LaneBits(in.ilu_mask) >> L) & 1) put(int(in.ilu_reg), L, made[1][L]);
        }
        if (in.writes_out) {
            for (int L = 0; L < 4; L++)
                if ((out_lanes >> L) & 1) put(OutReg(in.out), L, made[in.use_ilu][L]);
        }
    }
};

// a half that gives one result to every lane
bool Splat(const Node& n) {
    return n.half == VpHalf::Mac ? (n.op >= 5 && n.op <= 7) : (n.op >= 2 && n.op <= 4);
}

}  // namespace

VpSplit SplitVertexProgram(const std::vector<uint32_t>& words, uint16_t regs, const VpSplitLimits& limits) {
    Graph g(words, regs);
    VpSplit res;
    res.instructions = g.instructions;
    const size_t N = g.nodes.size();

    std::vector<char> slice = g.Slice(kVpRegOD0);
    std::vector<char> vert(N, 0);
    {
        std::vector<int> stack;
        for (size_t k = 0; k < N; k++)
            if (slice[k] && Graph::VertexOnlyRead(g.nodes[k])) stack.push_back(int(k));
        while (!stack.empty()) {
            int k = stack.back();
            stack.pop_back();
            if (vert[size_t(k)]) continue;
            vert[size_t(k)] = 1;
            for (const Dep& d : g.nodes[size_t(k)].deps)
                if (int r = Graph::Source(d); r >= 0) stack.push_back(r);
        }
    }
    auto pix = [&](size_t k) { return slice[k] && !vert[size_t(k)]; };

    // the cut: pixel reads of vertex lanes, and oD0 lanes the vertex side defines
    std::set<std::tuple<int, int, int>> cutset;  // (reg, lane, node)
    for (size_t k = 0; k < N; k++) {
        if (!pix(k)) continue;
        for (const Dep& d : g.nodes[k].deps)
            if (d.kind == Dep::kNode && vert[size_t(d.node)]) cutset.insert({d.reg, d.lane, d.node});
    }
    for (int L = 0; L < 4; L++) {
        int d = g.cur[kVpRegOD0][L];
        if (d >= 0 && vert[size_t(d)]) cutset.insert({kVpRegOD0, L, d});
    }
    std::set<std::tuple<int, int, int>> values;  // a half that gives one value to all its lanes counts once
    for (auto& [reg, lane, node] : cutset) {
        const Node& n = g.nodes[size_t(node)];
        res.cut.push_back({reg, lane, n.instr, n.half});
        values.insert({n.instr, int(n.half), Splat(n) ? -1 : n.lane});
    }
    res.cut_values = int(values.size());
    res.cut_float4 = (res.cut_values + 3) / 4;
    std::sort(res.cut.begin(), res.cut.end(), [](const VpCutEntry& a, const VpCutEntry& b) {
        return std::tuple(a.reg, a.lane, a.instr, int(a.half)) < std::tuple(b.reg, b.lane, b.instr, int(b.half));
    });

    // the pixel side's halves, and which of them another output needs too
    std::map<std::pair<int, int>, VpPixelHalf> halves;
    for (size_t k = 0; k < N; k++) {
        if (!pix(k)) continue;
        const Node& n = g.nodes[k];
        VpPixelHalf& h = halves[{n.instr, int(n.half)}];
        h.instr = n.instr, h.half = n.half, h.lanes |= uint8_t(1 << n.lane);
    }
    for (uint32_t o : {0u, 4u, 5u, 6u, 7u, 8u, 9u, 10u, 11u, 12u}) {
        std::vector<char> other = g.Slice(OutReg(o));
        for (size_t k = 0; k < N; k++)
            if (other[k] && pix(k)) halves[{g.nodes[k].instr, int(g.nodes[k].half)}].feeds |= uint16_t(1u << o);
    }
    for (auto& [key, h] : halves) res.pixel.push_back(h);
    {
        std::set<std::pair<int, int>> vh;
        for (size_t k = 0; k < N; k++)
            if (vert[k]) vh.insert({g.nodes[k].instr, int(g.nodes[k].half)});
        res.vertex_halves = int(vh.size());
    }

    // a cut lane the pixel side writes again, and the cut values that registers cannot carry as they are
    std::map<std::pair<int, int>, std::set<std::tuple<int, int, int>>> values_in;  // register lane -> the values read through it
    std::map<std::pair<int, int>, std::vector<int>> cut_defs;
    for (auto& [reg, lane, node] : cutset) {
        const Node& n = g.nodes[size_t(node)];
        values_in[{reg, lane}].insert({n.instr, int(n.half), Splat(n) ? -1 : n.lane});
        cut_defs[{reg, lane}].push_back(n.instr);
    }
    for (auto& [rl, vs] : values_in)
        if (vs.size() > 1) res.seed_conflicts++;
    for (auto& [rl, defs_instr] : cut_defs) {
        if (rl.first == kVpRegOD0) continue;
        const int first_def = *std::min_element(defs_instr.begin(), defs_instr.end());
        int last_read = -1, first_write = -1, first_pix_write = -1;
        for (size_t k = 0; k < N; k++) {
            if (!pix(k)) continue;
            for (const Dep& d : g.nodes[k].deps)
                if (d.kind == Dep::kNode && d.reg == rl.first && d.lane == rl.second && vert[size_t(d.node)]) last_read = std::max(last_read, g.nodes[k].instr);
        }
        for (int x : g.defs[rl.first][rl.second]) {
            if (!pix(size_t(x))) continue;
            const int xi = g.nodes[size_t(x)].instr;
            if (first_pix_write < 0) first_pix_write = xi;
            if (xi > first_def && first_write < 0) first_write = xi;
        }
        if (first_write >= 0) res.cut_overwritten.push_back({rl.first, rl.second, first_write, last_read});
        if (first_pix_write >= 0 && first_pix_write < last_read) res.seed_conflicts++;
    }

    // does it qualify
    bool light = false, bad = false;
    for (size_t k = 0; k < N; k++) {
        if (!pix(k)) continue;
        for (const Dep& d : g.nodes[k].deps) {
            if (d.kind == Dep::kConst)
                for (const auto& r : limits.light) light |= d.cidx >= r.first && d.cidx <= r.last;
            if (d.kind == Dep::kInput || d.kind == Dep::kConstRel || ((d.kind == Dep::kNode || d.kind == Dep::kInit) && d.reg == 12)) bad = true;
        }
    }
    if (g.Final(kVpRegOD0).empty()) res.fallback = VpSplitFallback::NoOD0;
    else if (g.bad_register) res.fallback = VpSplitFallback::ReadsBadRegister;
    else if (g.writes_back) res.fallback = VpSplitFallback::WritesBackColor;
    else if (bad) res.fallback = VpSplitFallback::PixelReadsVertex;
    else if (!light) res.fallback = VpSplitFallback::NoLightConstant;
    else if (uint32_t(res.cut_float4) > limits.max_cut_float4) res.fallback = VpSplitFallback::CutTooBig;
    res.qualifies = res.fallback == VpSplitFallback::None;
    return res;
}

}  // namespace gpu
