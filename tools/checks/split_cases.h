// Vertex programs for tools/checks/split_check.cpp and tools/checks/hlsl_dump.cpp, put together here from the microcode's fields (runtime/gpu/vp_decode.h
// reads them back), with what the split of each must be. Made up: nothing of the game is in them. The constants c170 to c181 and c105 to c112
// are the light ranges the checks give the analysis.
#pragma once
#include <cstdint>
#include <cstring>
#include <string>
#include <vector>

namespace splitcases {

// an operand: a temporary, an input (v register), a constant (indexed by a0 or not)
struct Opd {
    int mux = 0;  // 1 temporary, 2 input, 3 constant, 0 none
    int reg = 0, cidx = 0;
    bool rel = false, neg = false;
    uint8_t sw[4] = {0, 1, 2, 3};
};
inline Opd Make(int mux, int reg, int cidx, bool rel, const char* sw, bool neg) {
    Opd o;
    o.mux = mux, o.reg = reg, o.cidx = cidx, o.rel = rel, o.neg = neg;
    size_t len = std::strlen(sw);
    for (size_t i = 0; i < 4; i++) {
        char c = i < len ? sw[i] : sw[0];
        o.sw[i] = uint8_t(c == 'x' ? 0 : c == 'y' ? 1 : c == 'z' ? 2 : 3);
    }
    return o;
}
// the swizzle is "xyzw" or "xxxx" or any such; "x" alone means "xxxx"
inline Opd R(int reg, const char* sw = "xyzw", bool neg = false) { return Make(1, reg, 0, false, sw, neg); }
inline Opd V(int reg, const char* sw = "xyzw", bool neg = false) { return Make(2, reg, 0, false, sw, neg); }
inline Opd C(int idx, const char* sw = "xyzw", bool neg = false) { return Make(3, 0, idx, false, sw, neg); }
inline Opd CA(int idx, const char* sw = "xyzw", bool neg = false) { return Make(3, 0, idx, true, sw, neg); }

inline uint32_t Mask(const char* s) {  // "xz" to the microcode's mask
    uint32_t m = 0;
    for (; *s; s++) m |= *s == 'x' ? 8 : *s == 'y' ? 4 : *s == 'z' ? 2 : 1;
    return m;
}

// one instruction. mac and ilu are the opcodes (0 none); r is the register the MAC half writes (the ILU half's, with no MAC half); the ILU
// half writes R1 when there is a MAC half too; out (0 oPos, 3 oD0, 7 oB0, 10 oT1 ...) with omask writes an output from the ILU half when
// use_ilu
struct Ins {
    int mac = 0, ilu = 0;
    Opd a, b, c;
    int r = 0;
    const char* mdst = "";
    const char* idst = "";
    int out = -1;
    const char* omask = "";
    bool use_ilu = false;
};

inline void Put(uint32_t* w, int word, int bit, int len, uint32_t v) { w[word] |= (v & ((1u << len) - 1)) << bit; }

inline void Encode(const Ins& in, bool last, std::vector<uint32_t>& out) {
    uint32_t w[4] = {0, 0, 0, 0};
    const Opd* ops[3] = {&in.a, &in.b, &in.c};
    // operand fields: sw, neg, reg, mux (the constant and the input register are shared by the three)
    for (int i = 0; i < 3; i++) {
        const Opd& o = *ops[i];
        const int sws[3][4] = {{6, 4, 2, 0}, {23, 21, 19, 17}, {8, 6, 4, 2}};
        for (int l = 0; l < 4; l++) Put(w, i == 0 ? 1 : 2, sws[i][l], 2, o.sw[l]);
        if (i == 0) Put(w, 1, 8, 1, o.neg), Put(w, 2, 28, 4, o.reg), Put(w, 2, 26, 2, uint32_t(o.mux));
        if (i == 1) Put(w, 2, 25, 1, o.neg), Put(w, 2, 13, 4, o.reg), Put(w, 2, 11, 2, uint32_t(o.mux));
        if (i == 2) Put(w, 2, 10, 1, o.neg), Put(w, 2, 0, 2, uint32_t(o.reg) >> 2), Put(w, 3, 30, 2, uint32_t(o.reg)), Put(w, 3, 28, 2, uint32_t(o.mux));
        if (o.mux == 2) Put(w, 1, 9, 4, uint32_t(o.reg));
        if (o.mux == 3) Put(w, 1, 13, 8, uint32_t(o.cidx)), Put(w, 3, 1, 1, o.rel);
    }
    Put(w, 1, 21, 4, uint32_t(in.mac)), Put(w, 1, 25, 3, uint32_t(in.ilu));
    Put(w, 3, 24, 4, Mask(in.mdst)), Put(w, 3, 20, 4, uint32_t(in.r)), Put(w, 3, 16, 4, Mask(in.idst));
    if (in.out >= 0) Put(w, 3, 12, 4, Mask(in.omask)), Put(w, 3, 11, 1, 1), Put(w, 3, 3, 8, uint32_t(in.out));
    Put(w, 3, 2, 1, in.use_ilu), Put(w, 3, 0, 1, last);
    out.insert(out.end(), w, w + 4);
}

inline std::vector<uint32_t> Program(const std::vector<Ins>& code) {
    std::vector<uint32_t> w;
    for (size_t i = 0; i < code.size(); i++) Encode(code[i], i + 1 == code.size(), w);
    return w;
}

// a made up program, the v registers it is drawn with, how many float4 the cut may be, and what its split must be: lines in the form of
// split_check's facts ("cut R2.x i0.M", "pix i1.M xyz", "feed oT1 i1.M", "overwritten R2.x i2 i1", "conflicts 1", "cutvalues 3",
// "float4 1", "vertexhalves 2", "fallback NoLightConstant", "qualifies 0"). For each kind of line the case names, the program's lines
// of that kind must be those and no others.
struct Case {
    const char* name;
    std::vector<uint32_t> words;
    uint16_t regs;
    uint32_t max_float4;
    std::string expect;
};

// the pieces cases are built from
inline Ins VtxCopy(int reg, int v, const char* m = "xyz") {  // Rn.m = vV
    Ins i;
    i.mac = 1, i.a = V(v), i.r = reg, i.mdst = m;
    return i;
}
inline Ins MovOut(Opd a, int out, const char* m) {  // out.m = a
    Ins i;
    i.mac = 1, i.a = a, i.out = out, i.omask = m;
    return i;
}

inline std::vector<Case> Cases() {
    std::vector<Case> v;
    // the shape most cases take: R2 = v0, R3 = cpos - R2, R4.x = R3 . R3, R5 = R4.x * ccol, oD0 = R5, with something more before the end
    auto basic = [](int cpos, int ccol, std::vector<Ins> extra_before_end = {}) {
        std::vector<Ins> p;
        p.push_back(VtxCopy(2, 0));
        {
            Ins i;
            i.mac = 3, i.a = C(cpos), i.c = R(2, "xyzw", true), i.r = 3, i.mdst = "xyz";  // R3 = c - R2
            p.push_back(i);
        }
        {
            Ins i;
            i.mac = 5, i.a = R(3), i.b = R(3), i.r = 4, i.mdst = "x";  // R4.x = R3 . R3
            p.push_back(i);
        }
        {
            Ins i;
            i.mac = 2, i.a = R(4, "x"), i.b = C(ccol), i.r = 5, i.mdst = "xyz";  // R5 = R4.x * c
            p.push_back(i);
        }
        for (auto& e : extra_before_end) p.push_back(e);
        p.push_back(MovOut(R(5), 3, "xyz"));
        return Program(p);
    };
    const char* kBasicFacts =
        "cut R2.x i0.M\ncut R2.y i0.M\ncut R2.z i0.M\npix i1.M xyz\npix i2.M x\npix i3.M xyz\npix i4.M xyz\n";

    v.push_back({"cut at an attribute copy", basic(170, 171), 1, 4,
                 std::string(kBasicFacts) + "cutvalues 3\nfloat4 1\nvertexhalves 1\nconflicts 0\nqualifies 1\nfallback None\n"});
    v.push_back({"no light constant", basic(50, 51), 1, 4, std::string(kBasicFacts) + "qualifies 0\nfallback NoLightConstant\n"});
    // the position constant alone is a light constant: the pixel side reads it
    v.push_back({"one light constant is enough", basic(170, 51), 1, 4, "qualifies 1\n"});
    v.push_back({"the second light range", basic(50, 108), 1, 4, "qualifies 1\n"});
    v.push_back({"a constant just outside the ranges", basic(104, 182), 1, 4, "qualifies 0\nfallback NoLightConstant\n"});
    v.push_back({"oB0 written", basic(170, 171, {MovOut(C(170), 7, "xyz")}), 1, 4, "qualifies 0\nfallback WritesBackColor\n"});
    v.push_back({"oB1 written", basic(170, 171, {MovOut(C(170), 8, "w")}), 1, 4, "qualifies 0\nfallback WritesBackColor\n"});
    v.push_back({"shared with oT1", basic(170, 171, {MovOut(R(3), 10, "xyz")}), 1, 4,
                 "cut R2.x i0.M\ncut R2.y i0.M\ncut R2.z i0.M\npix i1.M xyz\npix i2.M x\npix i3.M xyz\npix i5.M xyz\nfeed oT1 i1.M\nqualifies 1\n"});

    {  // an ILU and a MAC half in one instruction: the ILU half writes R1, the MAC half R3; both read C, which the ILU half's rcp reads as x
        std::vector<Ins> p;
        p.push_back(VtxCopy(2, 0));
        Ins i;
        i.mac = 3, i.a = C(170), i.c = R(2, "x", true), i.r = 3, i.mdst = "xyz";
        i.ilu = 2, i.idst = "x";
        p.push_back(i);
        Ins m;
        m.mac = 2, m.a = R(3), m.b = R(1, "x"), m.r = 4, m.mdst = "xyz";
        p.push_back(m);
        p.push_back(MovOut(R(4), 3, "xyz"));
        v.push_back({"MAC and ILU halves, R1", Program(p), 1, 4,
                     "cut R2.x i0.M\npix i1.M xyz\npix i1.I x\npix i2.M xyz\npix i3.M xyz\ncutvalues 1\nqualifies 1\n"});
    }
    {  // the MAC half's write to R1 is dropped when there is an ILU half: only R1.x is written (by the ILU half), the MAC half has no lanes
        std::vector<Ins> p;
        p.push_back(VtxCopy(2, 0));
        Ins i;
        i.mac = 1, i.a = R(2), i.r = 1, i.mdst = "xyz";
        i.ilu = 2, i.c = R(2, "x"), i.idst = "x";
        p.push_back(i);
        Ins m;
        m.mac = 2, m.a = R(1, "x"), m.b = C(170), m.r = 3, m.mdst = "xyz";
        p.push_back(m);
        p.push_back(MovOut(R(3), 3, "xyz"));
        v.push_back({"MAC write to R1 dropped", Program(p), 1, 4,
                     "cut R2.x i0.M\npix i1.I x\npix i2.M xyz\npix i3.M xyz\ncutvalues 1\nqualifies 1\n"});
    }
    {  // an a0 indexed constant
        std::vector<Ins> p;
        Ins arl;
        arl.mac = 13, arl.a = V(1, "x");
        p.push_back(arl);
        Ins m;
        m.mac = 1, m.a = CA(10), m.r = 2, m.mdst = "xyz";
        p.push_back(m);
        Ins s;
        s.mac = 3, s.a = C(170), s.c = R(2, "xyzw", true), s.r = 3, s.mdst = "xyz";
        p.push_back(s);
        p.push_back(MovOut(R(3), 3, "xyz"));
        v.push_back({"a0 indexed read", Program(p), 2, 4,
                     "cut R2.x i1.M\ncut R2.y i1.M\ncut R2.z i1.M\npix i2.M xyz\npix i3.M xyz\nvertexhalves 2\nqualifies 1\n"});
    }
    {  // oPos written and read as R12
        std::vector<Ins> p;
        p.push_back(VtxCopy(12, 0, "xyzw"));
        Ins s;
        s.mac = 3, s.a = C(170), s.c = R(12, "xyzw", true), s.r = 2, s.mdst = "xyz";
        p.push_back(s);
        Ins m;
        m.mac = 2, m.a = R(2), m.b = C(171), m.r = 3, m.mdst = "xyz";
        p.push_back(m);
        p.push_back(MovOut(R(3), 3, "xyz"));
        v.push_back({"oPos read as R12", Program(p), 1, 4,
                     "cut R2.x i1.M\ncut R2.y i1.M\ncut R2.z i1.M\npix i2.M xyz\npix i3.M xyz\nvertexhalves 2\nqualifies 1\n"});
        // the same read of R12 before anything wrote it
        std::vector<Ins> q(p.begin() + 1, p.end());
        v.push_back({"oPos read before it is written", Program(q), 0, 4,
                     "cut R2.x i0.M\ncut R2.y i0.M\ncut R2.z i0.M\npix i1.M xyz\npix i2.M xyz\nvertexhalves 1\nqualifies 1\n"});
    }
    {  // a cut register the pixel side writes again after its last read of the cut
        std::vector<Ins> p;
        p.push_back(VtxCopy(2, 0));
        Ins s;
        s.mac = 3, s.a = C(170), s.c = R(2, "xyzw", true), s.r = 3, s.mdst = "xyz";
        p.push_back(s);
        Ins m;
        m.mac = 2, m.a = R(3), m.b = C(171), m.r = 2, m.mdst = "xyz";  // R2 = R3 * c171: overwrites the cut register
        p.push_back(m);
        p.push_back(MovOut(R(2), 3, "xyz"));
        v.push_back({"cut register overwritten by a pixel half", Program(p), 1, 4,
                     "cut R2.x i0.M\ncut R2.y i0.M\ncut R2.z i0.M\npix i1.M xyz\npix i2.M xyz\npix i3.M xyz\n"
                     "overwritten R2.x i2 i1\noverwritten R2.y i2 i1\noverwritten R2.z i2 i1\nconflicts 0\nqualifies 1\n"});
    }
    {  // a pixel write to a register lane before the vertex side defines it again and the pixel side reads that: registers cannot seed it
        std::vector<Ins> p;
        Ins a;
        a.mac = 1, a.a = C(170), a.r = 2, a.mdst = "x";  // R2.x = c170.x (pixel)
        p.push_back(a);
        Ins b;
        b.mac = 2, b.a = R(2, "x"), b.b = C(171), b.r = 3, b.mdst = "x";  // R3.x = R2.x * c171.x (pixel)
        p.push_back(b);
        p.push_back(VtxCopy(2, 0, "x"));  // R2.x = v0.x (vertex)
        Ins d;
        d.mac = 3, d.a = R(2), d.c = R(3), d.r = 4, d.mdst = "x";  // R4.x = R2.x + R3.x
        p.push_back(d);
        p.push_back(MovOut(R(4), 3, "x"));
        v.push_back({"pixel write before a cut read", Program(p), 1, 4,
                     "cut R2.x i2.M\npix i0.M x\npix i1.M x\npix i3.M x\npix i4.M x\nconflicts 1\nqualifies 1\n"});
    }
    {  // one half with a lane on each side: R3.x feeds a lane that reads an attribute, R3.y feeds the pixel side
        std::vector<Ins> p;
        Ins a;
        a.mac = 1, a.a = C(170), a.r = 3, a.mdst = "xy";
        p.push_back(a);
        Ins b;
        b.mac = 2, b.a = R(3, "x"), b.b = V(0, "x"), b.r = 4, b.mdst = "x";  // reads an attribute: vertex side, so R3.x is too
        p.push_back(b);
        Ins c;
        c.mac = 3, c.a = R(4, "x"), c.c = R(3, "y"), c.r = 5, c.mdst = "xyz";
        p.push_back(c);
        p.push_back(MovOut(R(5), 3, "xyz"));
        v.push_back({"a half with lanes on both sides", Program(p), 1, 4,
                     "cut R4.x i1.M\npix i0.M y\npix i2.M xyz\npix i3.M xyz\ncutvalues 1\nvertexhalves 2\nqualifies 1\n"});
    }
    {  // dp3 gives one value to the three lanes it writes: one value in the cut
        std::vector<Ins> p;
        Ins a;
        a.mac = 5, a.a = V(0), a.b = C(60), a.r = 2, a.mdst = "xyz";
        p.push_back(a);
        Ins m;
        m.mac = 2, m.a = R(2), m.b = C(170), m.r = 3, m.mdst = "xyz";
        p.push_back(m);
        p.push_back(MovOut(R(3), 3, "xyz"));
        v.push_back({"a dp3 is one value", Program(p), 1, 4,
                     "cut R2.x i0.M\ncut R2.y i0.M\ncut R2.z i0.M\ncutvalues 1\nfloat4 1\nqualifies 1\n"});
    }
    {  // an oD0 lane the vertex side defines is in the cut
        std::vector<Ins> p;
        p.push_back(VtxCopy(2, 0));
        Ins s;
        s.mac = 3, s.a = C(170), s.c = R(2, "xyzw", true), s.r = 3, s.mdst = "xyz";
        p.push_back(s);
        p.push_back(MovOut(R(3), 3, "xyz"));
        p.push_back(MovOut(V(0, "w"), 3, "w"));
        v.push_back({"oD0.w from the vertex", Program(p), 1, 4,
                     "cut R2.x i0.M\ncut R2.y i0.M\ncut R2.z i0.M\ncut oD0.w i3.M\npix i1.M xyz\npix i2.M xyz\ncutvalues 4\nfloat4 1\nqualifies 1\n"});
    }
    {  // two three lane values to hand over: two float4, which a limit of one float4 refuses
        std::vector<Ins> p;
        p.push_back(VtxCopy(2, 0));
        p.push_back(VtxCopy(3, 1));
        Ins s;
        s.mac = 3, s.a = R(2), s.c = R(3), s.r = 4, s.mdst = "xyz";
        p.push_back(s);
        Ins m;
        m.mac = 2, m.a = R(4), m.b = C(170), m.r = 5, m.mdst = "xyz";
        p.push_back(m);
        p.push_back(MovOut(R(5), 3, "xyz"));
        v.push_back({"the cut fits", Program(p), 3, 4, "cutvalues 6\nfloat4 2\nqualifies 1\n"});
        v.push_back({"the cut is too big", Program(p), 3, 1, "cutvalues 6\nfloat4 2\nqualifies 0\nfallback CutTooBig\n"});
    }
    {  // the program reads a temporary the shader does not have
        std::vector<Ins> p;
        Ins s;
        s.mac = 3, s.a = C(170), s.c = R(13), s.r = 3, s.mdst = "xyz";
        p.push_back(s);
        p.push_back(MovOut(R(3), 3, "xyz"));
        v.push_back({"R13 read", Program(p), 0, 4, "qualifies 0\nfallback ReadsBadRegister\n"});
    }
    {  // no oD0
        std::vector<Ins> p;
        p.push_back(VtxCopy(2, 0));
        p.push_back(MovOut(R(2), 0, "xyzw"));
        v.push_back({"oD0 never written", Program(p), 1, 4, "qualifies 0\nfallback NoOD0\n"});
    }
    return v;
}

}  // namespace splitcases
