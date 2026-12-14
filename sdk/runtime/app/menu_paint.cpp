// The in-game menu's look (menu_paint.h). Sizes, positions, colours, radii and glows are the mock's (spec/mock.dc.html: the markup and renderVals), in its
// 1280 x 720 design units; a unit is `s` pixels, and the design sits in the middle of the window.
//
// Shapes with a corner of each size (26, 6, 26, 6) are polygons built here; CSS's box-shadow glows are rings painted outside (or inside) the shape,
// each with the Gaussian's alpha at its distance; the radial backdrop is a mesh with a colour at each corner of each cell; text is drawn a glyph at a
// time (a style sheet's letter-spacing, and the shapes for the five characters neither font has, need that).
#include "app/menu_paint.h"

#include <algorithm>
#include <atomic>
#include <cmath>
#include <cstring>

#include "app/menu_fonts.h"
#include "core/guide.h"

namespace app::menu {

namespace {

constexpr float kPi = 3.14159265358979f;

struct Rgb {
    int r, g, b;
};
constexpr Rgb kLime{139, 226, 58};       // #8be23a
constexpr Rgb kBright{234, 255, 214};    // #eaffd6
constexpr Rgb kFocused{242, 255, 230};   // #f2ffe6
constexpr Rgb kBody{194, 227, 170};      // #c2e3aa
constexpr Rgb kMuted{143, 191, 110};     // #8fbf6e
constexpr Rgb kDark{6, 18, 6};           // #061206
constexpr Rgb kKeyText{214, 242, 194};   // #d6f2c2
constexpr Rgb kLink{166, 239, 92};       // #a6ef5c
constexpr Rgb kAmber{226, 179, 31};      // #e2b31f
constexpr Rgb kAmberText{29, 22, 0};     // #1d1600
constexpr Rgb kNoteBad{255, 210, 122};   // #ffd27a
constexpr Rgb kNoteGood{200, 255, 154};  // #c8ff9a
constexpr Rgb kPanel{8, 24, 8};
constexpr Rgb kDialog{10, 29, 9};        // #0a1d09
constexpr Rgb kBlack{0, 0, 0};
constexpr Rgb kWhite{255, 255, 255};

struct Radii {
    float tl, tr, br, bl;
};
constexpr Radii Same(float r) { return {r, r, r, r}; }

std::atomic<int> g_misses{0};

// the next character of a UTF-8 string (a bad byte is read as itself)
uint32_t NextChar(const char*& p) {
    const unsigned char c = static_cast<unsigned char>(*p++);
    if (c < 0x80) return c;
    int more = c >= 0xF0 ? 3 : c >= 0xE0 ? 2 : c >= 0xC0 ? 1 : 0;
    uint32_t cp = more == 3 ? c & 0x07u : more == 2 ? c & 0x0Fu : more == 1 ? c & 0x1Fu : c;
    while (more-- > 0 && (static_cast<unsigned char>(*p) & 0xC0) == 0x80) cp = (cp << 6) | (static_cast<unsigned char>(*p++) & 0x3Fu);
    return cp;
}

bool ShapeGlyph(uint32_t cp) { return cp == 0x25B2 || cp == 0x25BC || cp == 0x25B6 || cp == 0x2713 || cp == 0x2190 || cp == 0x2192 || cp == 0x2191 || cp == 0x2193; }

// a face: the font, and its line height over its em
struct Face {
    ImFont* font = nullptr;
    float line = 1;
};

class Look {
public:
    Look(const PaintIn& in, float alpha) : alpha_(alpha) {
        dl_ = in.draw;
        s_ = std::min(in.size.x / 1280.0f, in.size.y / 720.0f);
        o_ = ImVec2(in.pos.x + (in.size.x - 1280.0f * s_) * 0.5f, in.pos.y + (in.size.y - 720.0f * s_) * 0.5f);
        const Fonts& f = GetFonts();
        ImFont* base = ImGui::GetFont();
        exo4_ = {f.exo400 ? f.exo400 : base, f.exo400 ? kExoLine : 1.0f};
        exo6_ = {f.exo600 ? f.exo600 : base, f.exo600 ? kExoLine : 1.0f};
        exo7_ = {f.exo700 ? f.exo700 : base, f.exo700 ? kExoLine : 1.0f};
        mono_ = {f.mono ? f.mono : base, f.mono ? kMonoLine : 1.0f};
    }

    float Scale() const { return s_; }
    void Slide(float design_px) { dy_ = design_px * s_; }
    ImVec2 P(float x, float y) const { return ImVec2(o_.x + x * s_, o_.y + y * s_ + dy_); }
    ImU32 Col(Rgb c, float a) const { return IM_COL32(c.r, c.g, c.b, int(std::clamp(a * alpha_, 0.0f, 1.0f) * 255.0f + 0.5f)); }
    ImDrawList* Dl() const { return dl_; }

    // ---- polygons ----

    // the outline of a rounded rectangle (design units, radii per corner), clockwise from the top left, in pixels
    void Outline(std::vector<ImVec2>& v, float x, float y, float w, float h, Radii r) const {
        v.clear();
        const float half = std::min(w, h) * 0.5f;
        r = {std::clamp(r.tl, 0.0f, half), std::clamp(r.tr, 0.0f, half), std::clamp(r.br, 0.0f, half), std::clamp(r.bl, 0.0f, half)};
        Arc(v, x + r.tl, y + r.tl, r.tl, kPi, 1.5f * kPi);
        Arc(v, x + w - r.tr, y + r.tr, r.tr, 1.5f * kPi, 2.0f * kPi);
        Arc(v, x + w - r.br, y + h - r.br, r.br, 0.0f, 0.5f * kPi);
        Arc(v, x + r.bl, y + h - r.bl, r.bl, 0.5f * kPi, kPi);
    }

    void Fill(float x, float y, float w, float h, Radii r, Rgb c, float a) const {
        if (a * alpha_ <= 0.001f || w <= 0 || h <= 0) return;
        Outline(tmp_, x, y, w, h, r);
        dl_->AddConvexPolyFilled(tmp_.data(), int(tmp_.size()), Col(c, a));
    }

    // a border of `th` inside the box, as a style sheet's border is
    void Stroke(float x, float y, float w, float h, Radii r, Rgb c, float a, float th = 1) const {
        if (a * alpha_ <= 0.001f) return;
        const float i = th * 0.5f;
        Outline(tmp_, x + i, y + i, w - th, h - th, {std::max(0.0f, r.tl - i), std::max(0.0f, r.tr - i), std::max(0.0f, r.br - i), std::max(0.0f, r.bl - i)});
        dl_->AddPolyline(tmp_.data(), int(tmp_.size()), Col(c, a), ImDrawFlags_Closed, std::max(1.0f, th * s_));
    }

    void Dashed(float x, float y, float w, float h, Radii r, Rgb c, float a, float dash, float gap) const {
        const float i = 0.5f;
        Outline(tmp_, x + i, y + i, w - 1, h - 1, {std::max(0.0f, r.tl - i), std::max(0.0f, r.tr - i), std::max(0.0f, r.br - i), std::max(0.0f, r.bl - i)});
        const ImU32 col = Col(c, a);
        const float on = dash * s_, off = gap * s_;
        float left = on;
        bool drawing = true;
        ImVec2 prev = tmp_.back();
        std::vector<ImVec2> run;
        run.push_back(prev);
        for (const ImVec2& p : tmp_) {
            float dx = p.x - prev.x, dy = p.y - prev.y, len = std::sqrt(dx * dx + dy * dy), at = 0;
            while (len - at > left) {
                at += left;
                const ImVec2 q(prev.x + dx * at / len, prev.y + dy * at / len);
                if (drawing) {
                    run.push_back(q);
                    dl_->AddPolyline(run.data(), int(run.size()), col, 0, std::max(1.0f, s_));
                    run.clear();
                } else {
                    run.push_back(q);
                }
                drawing = !drawing;
                left = drawing ? on : off;
            }
            left -= len - at;
            if (drawing) run.push_back(p);
            prev = p;
        }
        if (drawing && run.size() > 1) dl_->AddPolyline(run.data(), int(run.size()), col, 0, std::max(1.0f, s_));
    }

    // a fill that goes from c0 at the left to c1 at the right
    void FillH(float x, float y, float w, float h, Radii r, Rgb c0, float a0, Rgb c1, float a1) const {
        Outline(tmp_, x, y, w, h, r);
        const int n = int(tmp_.size());
        if (n < 3) return;
        const float x0 = P(x, 0).x, span = std::max(1.0f, w * s_);
        dl_->PrimReserve((n - 2) * 3, n);
        const unsigned base = dl_->_VtxCurrentIdx;
        const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
        for (const ImVec2& p : tmp_) {
            const float f = std::clamp((p.x - x0) / span, 0.0f, 1.0f);
            const Rgb c{int(c0.r + (c1.r - c0.r) * f + 0.5f), int(c0.g + (c1.g - c0.g) * f + 0.5f), int(c0.b + (c1.b - c0.b) * f + 0.5f)};
            dl_->PrimWriteVtx(p, white, Col(c, a0 + (a1 - a0) * f));
        }
        for (int i = 1; i + 1 < n; i++) {
            dl_->PrimWriteIdx(ImDrawIdx(base));
            dl_->PrimWriteIdx(ImDrawIdx(base + i));
            dl_->PrimWriteIdx(ImDrawIdx(base + i + 1));
        }
    }

    // box-shadow: 0 0 <blur> <colour>, as it shows outside the box: rings, each with the alpha a Gaussian of sigma blur / 2 has at its distance
    void Glow(float x, float y, float w, float h, Radii r, float blur, Rgb c, float a, float dy = 0) const {
        if (a * alpha_ <= 0.001f) return;
        const int rings = std::clamp(int(blur / 3.0f), 4, 10);
        const float step = blur / float(rings), sigma = blur * 0.5f;
        for (int k = 0; k < rings; k++) {
            const float e = (float(k) + 0.5f) * step;
            const float f = 0.5f * std::erfc(e / (sigma * 1.41421356f));
            Outline(tmp_, x - e, y - e + dy, w + 2 * e, h + 2 * e, {r.tl + e, r.tr + e, r.br + e, r.bl + e});
            dl_->AddPolyline(tmp_.data(), int(tmp_.size()), Col(c, a * f), ImDrawFlags_Closed, step * s_ + 0.6f);
        }
    }

    // box-shadow: inset 0 0 <blur> <colour>
    void InsetGlow(float x, float y, float w, float h, Radii r, float blur, Rgb c, float a) const {
        if (a * alpha_ <= 0.001f) return;
        const int rings = std::clamp(int(blur / 3.0f), 4, 10);
        const float step = blur / float(rings), sigma = blur * 0.5f;
        for (int k = 0; k < rings; k++) {
            const float e = (float(k) + 0.5f) * step;
            const float f = 0.5f * std::erfc(e / (sigma * 1.41421356f));
            Outline(tmp_, x + e, y + e, w - 2 * e, h - 2 * e, {std::max(0.0f, r.tl - e), std::max(0.0f, r.tr - e), std::max(0.0f, r.br - e), std::max(0.0f, r.bl - e)});
            dl_->AddPolyline(tmp_.data(), int(tmp_.size()), Col(c, a * f), ImDrawFlags_Closed, step * s_ + 0.6f);
        }
    }

    // ---- text ----

    float Advance(const Face& f, float css, uint32_t cp, float tracking) const {
        if (ShapeGlyph(cp)) return ShapeAdvance(cp, css) + tracking;
        const ImFontGlyph* g = f.font->FindGlyphNoFallback(ImWchar(cp));
        if (!g) {
            g_misses++;
            g = f.font->FindGlyph(ImWchar(cp));
        }
        return (g ? g->AdvanceX * (css * f.line / f.font->FontSize) : 0.0f) + tracking;
    }

    float Width(const Face& f, float css, const std::string& text, float tracking = 0) const {
        float w = 0;
        for (const char* p = text.c_str(); *p;) w += Advance(f, css, NextChar(p), tracking);
        return w;
    }

    // text with its line box's top left at (x, y); a glyph at a time
    void Text(const Face& f, float css, float x, float y, const std::string& text, Rgb c, float a, float tracking = 0) const {
        if (a * alpha_ <= 0.001f) return;
        const ImU32 col = Col(c, a);
        const float size = css * f.line * s_;
        const float sc = size / f.font->FontSize;
        for (const char* p = text.c_str(); *p;) {
            const uint32_t cp = NextChar(p);
            if (ShapeGlyph(cp)) {
                DrawShape(cp, css, x, y, c, a);
                x += ShapeAdvance(cp, css) + tracking;
                continue;
            }
            const ImFontGlyph* g = f.font->FindGlyphNoFallback(ImWchar(cp));
            if (!g) {
                g_misses++;
                g = f.font->FindGlyph(ImWchar(cp));
            }
            if (!g) continue;
            if (g->Visible) {
                const ImVec2 at = P(x, y);
                dl_->PrimReserve(6, 4);
                dl_->PrimRectUV(ImVec2(at.x + g->X0 * sc, at.y + g->Y0 * sc), ImVec2(at.x + g->X1 * sc, at.y + g->Y1 * sc), ImVec2(g->U0, g->V0), ImVec2(g->U1, g->V1), col);
            }
            x += g->AdvanceX * (css * f.line / f.font->FontSize) + tracking;
        }
    }

    // text-shadow: 0 0 <blur> <colour>: the text again, a little out in a ring or two, faint
    void GlowText(const Face& f, float css, float x, float y, const std::string& text, Rgb glow, float a, float blur, float tracking = 0) const {
        if (a * alpha_ <= 0.001f) return;
        const float radii[2] = {blur * 0.18f, blur * 0.42f}, alphas[2] = {a * 0.10f, a * 0.055f};
        for (int ring = 0; ring < 2; ring++)
            for (int k = 0; k < 8; k++) {
                const float ang = float(k) * kPi / 4.0f;
                Text(f, css, x + std::cos(ang) * radii[ring], y + std::sin(ang) * radii[ring], text, glow, alphas[ring], tracking);
            }
    }

    // wrapped to `width` (a break at a space, or at a new line in the text)
    std::vector<std::string> Wrap(const Face& f, float css, const std::string& text, float width, float tracking = 0) const {
        std::vector<std::string> lines;
        if (text.empty()) return lines;
        size_t at = 0;
        while (at <= text.size()) {
            const size_t nl = text.find('\n', at);
            const std::string para = text.substr(at, nl == std::string::npos ? std::string::npos : nl - at);
            std::string line;
            size_t w0 = 0;
            while (w0 <= para.size()) {
                size_t sp = para.find(' ', w0);
                const std::string word = para.substr(w0, sp == std::string::npos ? std::string::npos : sp - w0);
                if (word.empty()) {  // a run of spaces is one, as a style sheet has it
                    if (sp == std::string::npos) break;
                    w0 = sp + 1;
                    continue;
                }
                const std::string next = line.empty() ? word : line + " " + word;
                if (!line.empty() && Width(f, css, next, tracking) > width) {
                    lines.push_back(line);
                    line = word;
                } else {
                    line = next;
                }
                if (sp == std::string::npos) break;
                w0 = sp + 1;
            }
            lines.push_back(line);
            if (nl == std::string::npos) break;
            at = nl + 1;
        }
        return lines;
    }

    // the text, cut to `width` with an ellipsis
    std::string Fit(const Face& f, float css, const std::string& text, float width, float tracking = 0) const {
        if (Width(f, css, text, tracking) <= width) return text;
        std::string cut = text;
        while (!cut.empty()) {
            do cut.pop_back();
            while (!cut.empty() && (static_cast<unsigned char>(cut.back()) & 0xC0) == 0x80);
            if (Width(f, css, cut + "\xE2\x80\xA6", tracking) <= width) break;
        }
        return cut + "\xE2\x80\xA6";
    }

    // a line of text centred on `cy`
    void TextAt(const Face& f, float css, float x, float cy, const std::string& text, Rgb c, float a, float tracking = 0) const {
        Text(f, css, x, cy - css * f.line * 0.5f, text, c, a, tracking);
    }

    const Face& Exo4() const { return exo4_; }
    const Face& Exo6() const { return exo6_; }
    const Face& Exo7() const { return exo7_; }
    const Face& Mono() const { return mono_; }

private:
    void Arc(std::vector<ImVec2>& v, float cx, float cy, float r, float a0, float a1) const {
        if (r <= 0.01f) {
            v.push_back(P(cx, cy));
            return;
        }
        const int n = std::clamp(int(r * s_ / 2.2f) + 2, 2, 20);
        for (int i = 0; i <= n; i++) {
            const float a = a0 + (a1 - a0) * float(i) / float(n);
            v.push_back(ImVec2(P(cx, cy).x + std::cos(a) * r * s_, P(cx, cy).y + std::sin(a) * r * s_));
        }
    }

    // the eight characters neither font has: a triangle up, down and right, a check mark, an arrow left, right, up and down
    static float ShapeAdvance(uint32_t cp, float css) {
        switch (cp) {
            case 0x25B2:
            case 0x25B6:
            case 0x25BC: return css * 0.78f;
            case 0x2191:
            case 0x2193: return css * 0.8f;
            case 0x2713: return css * 0.95f;
            default: return css * 1.2f;
        }
    }

    void DrawShape(uint32_t cp, float css, float x, float y, Rgb c, float a) const {
        const ImU32 col = Col(c, a);
        const float cy = y + css * 1.2f * 0.5f + css * 0.03f;
        const float th = std::max(1.0f, css * 0.13f * s_);
        auto pt = [&](float px, float py) { return P(x + px * css, cy + py * css); };
        switch (cp) {
            case 0x25B2: dl_->AddTriangleFilled(pt(0.39f, -0.3f), pt(0.07f, 0.28f), pt(0.71f, 0.28f), col); break;
            case 0x25BC: dl_->AddTriangleFilled(pt(0.07f, -0.28f), pt(0.71f, -0.28f), pt(0.39f, 0.3f), col); break;
            case 0x25B6: dl_->AddTriangleFilled(pt(0.1f, -0.3f), pt(0.1f, 0.3f), pt(0.68f, 0.0f), col); break;
            case 0x2713: {
                const ImVec2 v[3] = {pt(0.08f, 0.04f), pt(0.34f, 0.3f), pt(0.86f, -0.32f)};
                dl_->AddPolyline(v, 3, col, 0, th * 1.15f);
                break;
            }
            case 0x2190: {
                const ImVec2 v[3] = {pt(0.42f, -0.3f), pt(0.1f, 0.0f), pt(0.42f, 0.3f)};
                dl_->AddPolyline(v, 3, col, 0, th * 0.8f);
                const ImVec2 l[2] = {pt(0.1f, 0.0f), pt(1.1f, 0.0f)};
                dl_->AddPolyline(l, 2, col, 0, th * 0.8f);
                break;
            }
            case 0x2191:
            case 0x2193: {
                const float d = cp == 0x2191 ? 1.0f : -1.0f;  // up: the tip at the smaller y
                const ImVec2 v[3] = {pt(0.12f, -0.04f * d), pt(0.4f, -0.34f * d), pt(0.68f, -0.04f * d)};
                dl_->AddPolyline(v, 3, col, 0, th * 0.8f);
                const ImVec2 l[2] = {pt(0.4f, -0.34f * d), pt(0.4f, 0.34f * d)};
                dl_->AddPolyline(l, 2, col, 0, th * 0.8f);
                break;
            }
            default: {
                const ImVec2 v[3] = {pt(0.78f, -0.3f), pt(1.1f, 0.0f), pt(0.78f, 0.3f)};
                dl_->AddPolyline(v, 3, col, 0, th * 0.8f);
                const ImVec2 l[2] = {pt(0.1f, 0.0f), pt(1.1f, 0.0f)};
                dl_->AddPolyline(l, 2, col, 0, th * 0.8f);
                break;
            }
        }
    }

    float alpha_ = 1;
    ImDrawList* dl_ = nullptr;
    float s_ = 1, dy_ = 0;
    ImVec2 o_{0, 0};
    Face exo4_, exo6_, exo7_, mono_;
    mutable std::vector<ImVec2> tmp_;
};

constexpr Radii kRowR = {21, 5, 21, 5};
constexpr Radii kTabR = {18, 4, 18, 4};
constexpr Radii kListR = {26, 6, 26, 6};
constexpr Radii kInfoR = {6, 26, 6, 26};
constexpr Radii kButtonR = {18, 4, 18, 4};

// the design's boxes
constexpr float kRowsX = 129, kRowsW = 630, kRowsY = 181, kRowPitch = 42, kRowH = 40;
constexpr float kInfoX = 808, kInfoW = 360;

}  // namespace

int Painter::GlyphMisses() { return g_misses.load(); }
bool Painter::IsShapeGlyph(uint32_t cp) { return ShapeGlyph(cp); }

// ---- the Guide's reader: the text of one part, wrapped (in the design's units, from the top of the text) ----

struct GRun {
    std::string text;
    float x = 0;
    uint8_t tint = 0;  // 0 text, 1 bold, 2 a list item's dot
};
struct GLine {
    float y = 0, h = 0;  // the line's top and height
    uint8_t font = 0;    // 0 text, 1 the part's title, 2 a box's title
    std::vector<GRun> runs;
};
struct GBox {
    float y = 0, h = 0;
};
struct GuideCache {
    const guide::Doc* doc = nullptr;
    int part = -1, size = -1;
    std::vector<GLine> lines;
    std::vector<GBox> boxes;
    std::vector<float> blocks;  // where each block starts
    float content = 0, line = 0;
};

namespace {

// ---- the pieces of the screen ----

void Backdrop(const Look& g, const PaintIn& in, float t) {
    ImDrawList* dl = g.Dl();
    const float W = in.size.x, H = in.size.y, x0 = in.pos.x, y0 = in.pos.y;
    // radial-gradient(ellipse at 50% 46%, #0f2a0c 0%, #061206 48%, #020402 100%): farthest-corner, so the ellipse's radii are the far sides' times sqrt 2
    const float cx = 0.5f * W, cy = 0.46f * H, rx = 0.5f * W * 1.41421356f, ry = 0.54f * H * 1.41421356f;
    auto colour = [&](float px, float py) {
        const float u = (px - cx) / rx, v = (py - cy) / ry, d = std::sqrt(u * u + v * v);
        const float stop[3] = {0.0f, 0.48f, 1.0f};
        const Rgb c[3] = {{15, 42, 12}, {6, 18, 6}, {2, 4, 2}};
        const int i = d < stop[1] ? 0 : 1;
        const float f = std::clamp((d - stop[i]) / (stop[i + 1] - stop[i]), 0.0f, 1.0f);
        return g.Col({int(c[i].r + (c[i + 1].r - c[i].r) * f + 0.5f), int(c[i].g + (c[i + 1].g - c[i].g) * f + 0.5f), int(c[i].b + (c[i + 1].b - c[i].b) * f + 0.5f)}, 1.0f);
    };
    constexpr int nx = 48, ny = 27;
    dl->PrimReserve(nx * ny * 6, (nx + 1) * (ny + 1));
    const unsigned base = dl->_VtxCurrentIdx;
    const ImVec2 white = ImGui::GetFontTexUvWhitePixel();
    for (int j = 0; j <= ny; j++)
        for (int i = 0; i <= nx; i++) {
            const float px = x0 + W * float(i) / nx, py = y0 + H * float(j) / ny;
            dl->PrimWriteVtx(ImVec2(px, py), white, colour(px - x0, py - y0));
        }
    for (int j = 0; j < ny; j++)
        for (int i = 0; i < nx; i++) {
            const unsigned a = base + unsigned(j * (nx + 1) + i), b = a + 1, c = a + (nx + 1), d = c + 1;
            for (unsigned k : {a, b, d, a, d, c}) dl->PrimWriteIdx(ImDrawIdx(k));
        }
    // scanlines: a faint line every 4 units
    const float s = g.Scale();
    const ImU32 line = g.Col({150, 255, 90}, 0.035f);
    const float pitch = 4.0f * s, thick = std::max(1.0f, s);
    for (float y = y0 + pitch - thick; y < y0 + H; y += pitch) dl->AddRectFilled(ImVec2(x0, y), ImVec2(x0 + W, std::min(y + thick, y0 + H)), line);
    // two faint rings, in the design
    const ImVec2 mid = g.P(960, 360);
    const int segs = 128;
    dl->AddCircle(ImVec2(mid.x, mid.y), (620.0f - 1.0f) * s, g.Col(kLime, 0.07f), segs, std::max(1.0f, 2.0f * s));
    {
        // inset 0 0 120px: rings inside the first one, each with the Gaussian's alpha at its distance
        const float blur = 120, sigma = blur * 0.5f;
        constexpr int rings = 10;
        const float step = blur / rings;
        for (int k = 0; k < rings; k++) {
            const float e = (k + 0.5f) * step, f = 0.5f * std::erfc(e / (sigma * 1.41421356f));
            dl->AddCircle(mid, (620.0f - e) * s, g.Col(kLime, 0.05f * f), segs, step * s + 0.6f);
        }
    }
    dl->AddCircle(mid, 440.0f * s, g.Col(kLime, 0.06f), segs, std::max(1.0f, s));
    (void)t;
}

struct HintGlyphLook {
    Rgb bg, fg;
};

// the buttons of a controller are drawn as the controller has them; a key is a plain label
bool PadLetter(const std::string& glyph, HintGlyphLook& look) {
    if (glyph == "A") look = {{63, 174, 42}, {4, 16, 4}};
    else if (glyph == "B") look = {{200, 53, 43}, kWhite};
    else if (glyph == "X") look = {{47, 111, 214}, kWhite};
    else if (glyph == "Y") look = {kAmber, kAmberText};
    else return false;
    return true;
}

// a small label on a pill (LB, Q, Enter): its width
float PillWidth(const Look& g, const std::string& text) { return g.Width(g.Mono(), 12, text) + 16; }

void Pill(const Look& g, float x, float cy, const std::string& text) {
    const float w = PillWidth(g, text), h = 12 * kMonoLine + 4;
    g.Fill(x, cy - h * 0.5f, w, h, Same(10), kMuted, 1);
    g.TextAt(g.Mono(), 12, x + 8, cy, text, kDark, 1);
}


// ---- the Guide page ----

constexpr float kGuideBody[3] = {15, 17, 20};   // the text's size by Guide text size, in the design's units; the title is 24 over 17
constexpr float kGuideTitle[3] = {21, 24, 28};
constexpr float kGuideX = 137, kGuideW = 614;   // where the text starts, and how wide it is
constexpr float kGuidePanelTop = 165, kGuidePanelBottom = 587;  // inside the left panel's padding
constexpr float kExoCap = 13;                    // the header's and the contents' small text

// spans wrapped to `width`: lines of runs, each at its x from the line's start. Bold is the 700 face; a word is whatever has no space in it (a bold word
// with a comma after it is one word)
std::vector<std::vector<GRun>> WrapSpans(const Look& g, float css, const guide::Spans& spans, float width) {
    struct Chunk {
        std::string text;
        bool bold;
    };
    std::vector<std::vector<Chunk>> words;
    bool space = true;
    for (const guide::Span& s : spans) {
        size_t i = 0;
        while (i < s.text.size()) {
            if (s.text[i] == ' ') {
                space = true;
                i++;
                continue;
            }
            size_t j = i;
            while (j < s.text.size() && s.text[j] != ' ') j++;
            if (space || words.empty()) words.emplace_back();
            words.back().push_back({s.text.substr(i, j - i), s.bold});
            space = false;
            i = j;
        }
    }
    auto face = [&](bool bold) -> const Face& { return bold ? g.Exo7() : g.Exo4(); };
    const float gap = g.Width(g.Exo4(), css, " ");
    std::vector<std::vector<GRun>> lines;
    std::vector<GRun> cur;
    float x = 0;
    auto flush = [&] {
        lines.push_back(cur);
        cur.clear();
        x = 0;
    };
    for (const std::vector<Chunk>& word : words) {
        float w = 0;
        for (const Chunk& c : word) w += g.Width(face(c.bold), css, c.text);
        if (!cur.empty() && x + gap + w > width) flush();
        if (cur.empty() && w > width && word.size() == 1) {  // a word wider than the line (an address): broken where it must
            const Chunk& c = word[0];
            std::string piece;
            for (const char* p = c.text.c_str(); *p;) {
                const char* at = p;
                NextChar(p);
                const std::string ch(at, size_t(p - at));
                if (!piece.empty() && g.Width(face(c.bold), css, piece + ch) > width) {
                    cur.push_back({piece, 0, uint8_t(c.bold)});
                    flush();
                    piece.clear();
                }
                piece += ch;
            }
            if (!piece.empty()) {
                cur.push_back({piece, 0, uint8_t(c.bold)});
                x = g.Width(face(c.bold), css, piece);
            }
            continue;
        }
        if (!cur.empty()) x += gap;
        for (const Chunk& c : word) {
            cur.push_back({c.text, x, uint8_t(c.bold)});
            x += g.Width(face(c.bold), css, c.text);
        }
    }
    if (!cur.empty()) flush();
    return lines;
}

// the part's text laid out for this size: the title, each block
void BuildGuide(const Look& g, GuideCache& c, const GuideReaderView& rv, const guide::Doc* doc, int part, int size) {
    c = GuideCache();
    c.doc = doc;
    c.part = part;
    c.size = size;
    const float body = kGuideBody[size], title = kGuideTitle[size], lh = body * 1.6f;
    float y = 0;
    for (const std::string& t : g.Wrap(g.Exo7(), title, rv.part->title, kGuideW)) {
        c.lines.push_back({y, title * 1.2f, 1, {{t, 0, 0}}});
        y += title * 1.2f;
    }
    y += 12;
    // a paragraph or a list item: its lines at `x`, `width` wide; the dot of an item
    auto flow = [&](const guide::Block& b, float x, float width, float line_h, float after, float& at) {
        const bool item = b.kind == guide::Block::Kind::Bullet;
        const float indent = item ? 18.0f : 0.0f;
        std::vector<std::vector<GRun>> lines = WrapSpans(g, body, b.spans, width - indent);
        for (size_t i = 0; i < lines.size(); i++) {
            GLine l;
            l.y = at;
            l.h = line_h;
            l.font = 0;
            if (item && i == 0) l.runs.push_back({"\xE2\x80\xA2", x + 4, 2});
            for (GRun r : lines[i]) {
                r.x += x + indent;
                l.runs.push_back(r);
            }
            c.lines.push_back(std::move(l));
            at += line_h;
        }
        at += after;
    };
    for (const guide::Block& b : rv.part->blocks) {
        c.blocks.push_back(c.blocks.empty() ? 0.0f : y);
        if (b.kind != guide::Block::Kind::Box) {
            flow(b, 0, kGuideW, lh, b.kind == guide::Block::Kind::Bullet ? 8.0f : 14.0f, y);
            continue;
        }
        const float top = y, pad_x = 14, pad_y = 10, inner = kGuideW - 2 - 2 * pad_x, box_lh = body * 1.5f;
        float at = top + 1 + pad_y;
        if (!b.title.empty()) {
            c.lines.push_back({at, box_lh, 2, {{g.Fit(g.Exo7(), body * 0.95f, b.title, inner), 1 + pad_x, 1}}});
            at += box_lh + 6;
        }
        for (const guide::Block& item : b.items) flow(item, 1 + pad_x, inner, box_lh, 6.0f, at);
        if (!b.items.empty() || !b.title.empty()) at -= 6;
        const float h = at + pad_y + 1 - top;
        c.boxes.push_back({top, h});
        y = top + h + 14;
    }
    c.content = y + 12;
    c.line = lh;
}

using HitFn = std::function<void(float, float, float, float, Click)>;

// the small marker above or below a list or the text: ▲ MORE, ▼ MORE; a press on it says `c`
void GuideMore(const Look& g, const PaintIn& in, bool live, const std::string& text, float cy, Click c, const HitFn& hit) {
    if (text.empty()) return;
    const float tw = g.Width(g.Exo4(), 11, text, 2), tx = 112 + 664 * 0.5f - tw * 0.5f;
    const ImVec2 ha = g.P(tx - 14, cy - 11), hb = g.P(tx + tw + 14, cy + 11);
    const bool over = live && in.mouse.x >= ha.x && in.mouse.x < hb.x && in.mouse.y >= ha.y && in.mouse.y < hb.y;
    g.TextAt(g.Exo4(), 11, tx, cy, text, over ? kBright : kMuted, 1, 2);
    hit(tx - 14, cy - 11, tx + tw + 14, cy + 11, c);
}

// the mark under the reader's text once its end is reached: "NEXT ▶ name →" in the accent, bolder than MORE and a click away from the next part, or
// "END OF THE GUIDE", muted, at the last part (the words are the model's)
void GuideEnd(const Look& g, const PaintIn& in, bool live, const GuideReaderView& rv, float cy, const HitFn& hit) {
    if (rv.next.empty()) return;
    const bool go = rv.next_part >= 0;
    const Face& face = go ? g.Exo7() : g.Exo4();
    const float css = go ? 12.0f : 11.0f, track = 2.0f, pad = 14.0f;
    const std::string text = g.Fit(face, css, rv.next, kGuideW - 2 * pad - 8, track);
    const float tw = g.Width(face, css, text, track), tx = kGuideX + kGuideW * 0.5f - tw * 0.5f;
    const ImVec2 ha = g.P(tx - pad, cy - 11), hb = g.P(tx + tw + pad, cy + 11);
    const bool over = go && live && in.mouse.x >= ha.x && in.mouse.x < hb.x && in.mouse.y >= ha.y && in.mouse.y < hb.y;
    if (go) g.GlowText(face, css, tx, cy - css * face.line * 0.5f, text, kLime, over ? 0.7f : 0.45f, 10, track);
    g.TextAt(face, css, tx, cy, text, go ? (over ? kBright : kLink) : kMuted, 1, track);
    if (!go) return;
    Click c;
    c.kind = Click::GuidePart;
    c.a = rv.next_part;
    hit(tx - pad, cy - 11, tx + tw + pad, cy + 11, c);
}

// the panel's top line: what the page is on the left (LEVEL › PART, CONTENTS), a count on the right; returns where the line under it is
float GuideHead(const Look& g, const std::string& left, const std::string& right) {
    const float y = kGuidePanelTop + 4, h = kExoCap * kExoLine;
    g.Text(g.Exo7(), kExoCap, kGuideX, y, g.Fit(g.Exo7(), kExoCap, left, kGuideW - g.Width(g.Mono(), 12, right, 1) - 16, 3), kLink, 1, 3);
    g.Text(g.Mono(), 12, kGuideX + kGuideW - g.Width(g.Mono(), 12, right, 1), y + (h - 12 * kMonoLine) * 0.5f, right, kMuted, 1, 1);
    const float line = y + h + 6;
    g.FillH(kGuideX - 8, line, kGuideW + 16, 1, Same(0), kLime, 0.18f, kLime, 0.18f);
    return line + 1;
}

void PaintGuideReader(const Look& g, const PaintIn& in, const Menu& m, std::shared_ptr<GuideCache>& cache, GuideLayout& report, bool& report_ok, bool live, const HitFn& hit) {
    const GuideReaderView rv = m.GuideReader();
    if (!rv.part) return;
    const int part = m.GuidePart(), size = m.GuideTextSize();
    if (!cache) cache = std::make_shared<GuideCache>();
    if (cache->doc != m.GuideDoc() || cache->part != part || cache->size != size) BuildGuide(g, *cache, rv, m.GuideDoc(), part, size);
    const GuideCache& c = *cache;
    const float head_bottom = GuideHead(g, rv.crumb, rv.part_of);
    const float up_cy = head_bottom + 6 + 7, down_cy = kGuidePanelBottom - 7;
    const float vy0 = head_bottom + 6 + 14 + 6, vy1 = kGuidePanelBottom - 14 - 6;
    Click up, down;
    up.kind = down.kind = Click::GuideScreen;
    up.a = -1;
    down.a = 1;
    GuideMore(g, in, live, m.MoreAbove() ? "\xE2\x96\xB2  MORE" : "", up_cy, up, hit);
    if (m.MoreBelow()) GuideMore(g, in, live, "\xE2\x96\xBC  MORE", down_cy, down, hit);
    else GuideEnd(g, in, live, rv, down_cy, hit);
    const float view = vy1 - vy0, scroll = std::clamp(m.GuideScroll(in.now), 0.0f, std::max(0.0f, c.content - view));
    ImDrawList* dl = g.Dl();
    dl->PushClipRect(g.P(kGuideX - 8, vy0), g.P(kGuideX + kGuideW + 8, vy1), true);
    auto visible = [&](float y, float h) { return y + h >= scroll - 4 && y <= scroll + view + 4; };
    for (const GBox& b : c.boxes) {
        if (!visible(b.y, b.h)) continue;
        g.Fill(kGuideX, vy0 + b.y - scroll, kGuideW, b.h, Same(10), kLime, 0.08f);
        g.Stroke(kGuideX, vy0 + b.y - scroll, kGuideW, b.h, Same(10), kLime, 0.35f);
    }
    const float body = kGuideBody[size], title = kGuideTitle[size];
    for (const GLine& l : c.lines) {
        if (!visible(l.y, l.h)) continue;
        const float top = vy0 + l.y - scroll;
        for (const GRun& r : l.runs) {
            const float x = kGuideX + r.x;
            switch (l.font) {
                case 1:
                    g.GlowText(g.Exo7(), title, x, top + (l.h - title * kExoLine) * 0.5f, r.text, kLime, 0.4f, 12);
                    g.Text(g.Exo7(), title, x, top + (l.h - title * kExoLine) * 0.5f, r.text, kBright, 1);
                    break;
                case 2: g.Text(g.Exo7(), body * 0.95f, x, top + (l.h - body * 0.95f * kExoLine) * 0.5f, r.text, kLink, 1); break;
                default: {
                    const float ty = top + (l.h - body * kExoLine) * 0.5f;
                    if (r.tint == 1) {  // **bold**, in the accent
                        g.GlowText(g.Exo7(), body, x, ty, r.text, kLime, 0.55f, 10);
                        g.Text(g.Exo7(), body, x, ty, r.text, kLink, 1);
                    } else {
                        g.Text(g.Exo4(), body, x, ty, r.text, r.tint == 2 ? kLime : kKeyText, 1);
                    }
                }
            }
        }
    }
    dl->PopClipRect();
    report = GuideLayout();
    report.part = part;
    report.size = size;
    report.content = c.content;
    report.view = view;
    report.line = c.line;
    report.blocks = c.blocks;
    report_ok = true;
}

void PaintGuideContents(const Look& g, const PaintIn& in, const Menu& m, bool live, const HitFn& hit) {
    const guide::Doc* doc = m.GuideDoc();
    if (!doc) return;
    const float head_bottom = GuideHead(g, "CONTENTS", std::to_string(doc->headings.size()) + (doc->headings.size() == 1 ? " HEADING" : " HEADINGS") + "  \xC2\xB7  " +
                                                         std::to_string(doc->parts.size()) + (doc->parts.size() == 1 ? " PART" : " PARTS"));
    // the credit: the guide's title, author, version, date and source, all of them
    const float credit_y = head_bottom + 6 + 2, credit_h = 13 * 1.4f;
    g.Text(g.Exo4(), 13, kGuideX, credit_y + (credit_h - 13 * kExoLine) * 0.5f, g.Fit(g.Exo4(), 13, m.GuideCredit(), kGuideW), {169, 207, 144}, 1);
    const float up_cy = credit_y + credit_h + 2 + 6 + 7, rows_y = up_cy + 7 + 6, down_cy = kGuidePanelBottom - 7;
    Click up, down;
    up.kind = down.kind = Click::Scroll;
    up.a = -(kGuideRows - 1);
    down.a = kGuideRows - 1;
    GuideMore(g, in, live, m.MoreAbove() ? "\xE2\x96\xB2  MORE" : "", up_cy, up, hit);
    GuideMore(g, in, live, m.MoreBelow() ? "\xE2\x96\xBC  MORE" : "", down_cy, down, hit);
    const int scroll = m.GuideRowScroll(), count = m.GuideRowCount();
    ImDrawList* dl = g.Dl();
    (void)dl;
    for (int j = 0; j < kGuideRows && scroll + j < count; j++) {
        const int row = scroll + j;
        const GuideRowView r = m.GuideRowAt(row);
        const bool on = row == m.GuideFocus();
        const float indent = r.level >= 2 ? float(r.level - 1) * 14.0f : 0.0f;
        const float rx = kRowsX + indent, rw = kRowsW - indent, ry = rows_y + float(j) * 46, cy = ry + kRowH * 0.5f;
        if (on) {
            g.Glow(rx, ry, rw, kRowH, kRowR, 20, kLime, 0.35f);
            g.FillH(rx, ry, rw, kRowH, kRowR, kLime, 0.26f, kLime, 0.08f);
            g.Stroke(rx, ry, rw, kRowH, kRowR, kLime, 1);
        } else {
            g.Fill(rx, ry + kRowH - 1, rw, 1, Same(0), kLime, 0.1f);
        }
        Click c;
        c.kind = Click::Row;
        c.a = row;
        hit(rx, ry, rx + rw, ry + kRowH, c);
        const float right = rx + rw - 1 - 16;
        float limit = right;
        if (r.here) {
            const std::string side = "READING";
            const float tw = g.Width(g.Mono(), 13, side, 1);
            g.TextAt(g.Mono(), 13, right - tw, cy, side, kMuted, 1, 1);
            limit = right - tw - 12;
        }
        const bool heading = r.level <= 2;  // a # or ## is drawn as the mock's level: capitals, spaced; a ### as a part
        const float css = heading ? 15.0f : 17.0f, track = heading ? 2.0f : 0.5f;
        const std::string label = g.Fit(on ? g.Exo6() : g.Exo4(), css, heading ? guide::Upper(r.label) : r.label, limit - (rx + 17), track);
        const Face& face = heading ? g.Exo7() : on ? g.Exo6() : g.Exo4();
        if (on) {
            g.GlowText(face, css, rx + 17, cy - css * kExoLine * 0.5f, label, kLime, 0.7f, 10, track);
            g.TextAt(face, css, rx + 17, cy, label, kFocused, 1, track);
        } else {
            g.TextAt(face, css, rx + 17, cy, label, heading ? kLink : kBody, 1, track);
        }
    }
}

// the right panel's part of the Guide: the facts box, a line, the parts of the ##; `top` is where it starts and `bottom` the most it may reach
void PaintGuideSide(const Look& g, const Menu& m, float ix, float iw, float top, float bottom, bool live, const HitFn& hit) {
    const GuideSideView v = m.GuideSide();
    float cy = top;
    ImDrawList* dl = g.Dl();
    // the parts list keeps room for at least three rows (all of them if fewer); the facts box gets what is left, and one that is longer is cut with an ellipsis
    const int total = int(v.parts.size());
    const float pitch = 32, row_h = 28, lh = 14 * 1.4f;
    const float reserve = 1 + 12 + float(std::max(1, std::min(total, 3))) * pitch - 4 + 8;
    const float limit = bottom - reserve;
    if (v.facts) {
        if (!v.facts->title.empty()) {
            g.Text(g.Exo6(), 11, ix, cy, g.Fit(g.Exo6(), 11, guide::Upper(v.facts->title), iw, 3), kMuted, 1, 3);
            cy += 11 * kExoLine + 6;
        }
        // each item as its lines: "Play as: Wren, Tobias" (a short name, a colon, the rest) in two columns as the mock has them, else a plain or bulleted line
        struct Item {
            std::string key;
            std::vector<std::string> lines;
            float x = 0;
            bool bullet = false;
        };
        std::vector<Item> items;
        for (const guide::Block& block : v.facts->items) {
            std::string plain;
            for (const guide::Span& sp : block.spans) plain += sp.text;
            Item it;
            const size_t colon = plain.find(": ");
            const float kw = 84;
            if (colon != std::string::npos && colon <= 14) {
                it.key = guide::Upper(plain.substr(0, colon));
                it.x = kw + 10;
                it.lines = g.Wrap(g.Exo4(), 14, plain.substr(colon + 2), iw - kw - 10);
            } else {
                it.bullet = block.kind == guide::Block::Kind::Bullet;
                it.x = it.bullet ? 14.0f : 0.0f;
                it.lines = g.Wrap(g.Exo4(), 14, plain, iw - it.x);
            }
            if (it.lines.empty()) it.lines.push_back("");
            items.push_back(std::move(it));
        }
        float need = 0;
        for (const Item& it : items) need += lh * float(it.lines.size()) + 4;
        const bool cut = cy + need > limit;
        const float budget = cut ? limit - lh : limit;  // (a cut box keeps a line for its ellipsis)
        bool stopped = false;
        for (const Item& it : items) {
            const int room = int((budget - cy) / lh);
            const int shown = std::min(int(it.lines.size()), std::max(0, room));
            if (shown <= 0) {
                stopped = true;
                break;
            }
            if (!it.key.empty()) g.Text(g.Exo4(), 14, ix, cy + (lh - 14 * kExoLine) * 0.5f, it.key, kMuted, 1, 1);
            if (it.bullet) g.Text(g.Exo4(), 14, ix, cy + (lh - 14 * kExoLine) * 0.5f, "\xE2\x80\xA2", kLime, 1);
            for (int k = 0; k < shown; k++) g.Text(g.Exo4(), 14, ix + it.x, cy + lh * float(k) + (lh - 14 * kExoLine) * 0.5f, it.lines[size_t(k)], kBody, 1);
            cy += lh * float(shown) + (shown == int(it.lines.size()) ? 4.0f : 0.0f);
            if (shown < int(it.lines.size())) {
                stopped = true;
                break;
            }
        }
        if (cut && stopped) {
            g.Text(g.Exo4(), 14, ix + 4, cy + (lh - 14 * kExoLine) * 0.5f, "\xE2\x80\xA6", kMuted, 1);
            cy += lh + 4;
        }
        cy = std::min(cy, limit);
        cy += 8;
    }
    // the line, and the parts of the section: the one being read marked; a press reads it
    g.FillH(ix, cy, iw, 1, Same(0), kLime, 0.4f, kLime, 0.0f);
    cy += 1 + 12;
    int fit = std::max(1, int((bottom - cy + 4) / pitch)), first = 0;
    int mark = 0;
    for (int i = 0; i < total; i++)
        if (v.parts[size_t(i)].current) mark = i;
    if (total > fit) first = std::clamp(mark - fit / 2, 0, total - fit);
    for (int i = first; i < total && i < first + fit; i++) {
        const GuidePartRow& p = v.parts[size_t(i)];
        const float ry = cy + float(i - first) * pitch, ccy = ry + row_h * 0.5f;
        if (p.current) {
            g.Fill(ix, ry, iw, row_h, {12, 3, 12, 3}, kLime, 0.16f);
            g.Stroke(ix, ry, iw, row_h, {12, 3, 12, 3}, kLime, 0.55f);
            // ▸: the marker of the part being read
            dl->AddTriangleFilled(g.P(ix + 11, ccy - 4.5f), g.P(ix + 11, ccy + 4.5f), g.P(ix + 18, ccy), g.Col(kBright, 1));
        }
        const std::string label = g.Fit(p.current ? g.Exo6() : g.Exo4(), 15, p.label, iw - 34);
        g.TextAt(p.current ? g.Exo6() : g.Exo4(), 15, ix + 25, ccy, label, p.current ? kFocused : kMuted, 1);
        Click c;
        c.kind = Click::GuidePart;
        c.a = p.part;
        hit(ix, ry, ix + iw, ry + row_h, c);
    }
    (void)live;
}

}  // namespace

void Painter::Paint(const PaintIn& in, std::vector<Click>& out) {
    hits_.clear();
    if (!in.menu || !in.draw) {
        drag_ = -1;
        return;
    }
    const Menu& m = *in.menu;
    const float t = m.Transition(in.now);
    if (t <= 0.0f) {
        drag_ = -1;
        return;
    }
    Look g(in, t);
    Backdrop(g, in, t);
    g.Slide((1.0f - t) * 12.0f);  // the panels come up a little as they brighten

    const bool pad = m.LastSource() == Source::Pad;
    const bool list = !m.KeysScreen();
    const bool dialog = m.CurrentDialog() != Dialog::None;
    const bool live = m.IsOpen() && !dialog;  // what the pointer may press
    const bool guide_page = m.HasGuide() && m.PageId() == kGuidePage;
    report_ok_ = false;
    ImDrawList* dl = g.Dl();
    const float s = g.Scale();
    auto hit = [&](float x0, float y0, float x1, float y1, Click c) {
        if (!live) return;
        Hit h;
        h.a = g.P(x0, y0);
        h.b = g.P(x1, y1);
        h.click = c;
        hits_.push_back(h);
    };

    // ---- header ----
    {
        const bool has_picture = in.disc.texture != nullptr;
        const float px = 48, py = 22, side = 96;
        if (has_picture) {
            g.Glow(px - 1, py - 1, side + 2, side + 2, Same(17), 18, kBlack, 0.7f, 6);
            g.Glow(px - 1, py - 1, side + 2, side + 2, Same(17), 22, kLime, 0.35f);
            dl->AddImageRounded(ImTextureID(in.disc.texture), g.P(px, py), g.P(px + side, py + side), ImVec2(in.disc.u0, in.disc.v0), ImVec2(in.disc.u1, in.disc.v1),
                                g.Col(kWhite, 1), 16 * s);
            g.Stroke(px - 1, py - 1, side + 2, side + 2, Same(17), kLime, 0.55f);
        }
        const float tx = has_picture ? px + side + 2 + 18 : px;
        g.GlowText(g.Exo7(), 26, tx, 52, "SETTINGS", kLime, 0.55f, 14, 4);
        g.Text(g.Exo7(), 26, tx, 52, "SETTINGS", kBright, 1, 4);
        std::string status = "GAME PAUSED";
        if (in.fps >= 1) status += " \xC2\xB7 " + std::to_string(int(in.fps + 0.5f)) + " FPS";
        const float w = g.Width(g.Mono(), 13, status, 1);
        g.Text(g.Mono(), 13, 1280 - 48 - w, 40, status, kMuted, 1, 1);
    }

    // ---- page tabs ----
    {
        const std::vector<PageView>& pages = m.Pages();
        const std::string lb = pad ? "LB" : "Q", rb = pad ? "RB" : "E";
        std::vector<float> widths;
        float total = 0;
        for (const PageView& p : pages) {
            widths.push_back(g.Width(g.Exo7(), 15, p.name, 3) + 44 + 2);
            total += widths.back() + 10;
        }
        const float lbw = PillWidth(g, lb), rbw = PillWidth(g, rb);
        float x = 640 - (lbw + 10 + total + rbw) * 0.5f;
        const float ty = 92, th = 15 * kExoLine + 18 + 2, cy = ty + th * 0.5f;
        if (pages.size() > 1) {
            Pill(g, x, cy, lb);
            x += lbw + 10;
        } else {
            x = 640 - (total - 10) * 0.5f;
        }
        for (size_t i = 0; i < pages.size(); i++) {
            const bool on = pages[i].id == m.PageId();
            const float w = widths[i];
            if (on) {
                g.Glow(x, ty, w, th, kTabR, 18, kLime, 0.45f);
                g.Fill(x, ty, w, th, kTabR, kLime, 0.2f);
                g.Stroke(x, ty, w, th, kTabR, kLime, 1);
                g.GlowText(g.Exo7(), 15, x + 23, ty + 10, pages[i].name, kLime, 0.8f, 10, 3);
                g.Text(g.Exo7(), 15, x + 23, ty + 10, pages[i].name, kBright, 1, 3);
            } else {
                g.Stroke(x, ty, w, th, kTabR, kLime, 0.18f);
                g.Text(g.Exo7(), 15, x + 23, ty + 10, pages[i].name, kMuted, 1, 3);
            }
            Click c;
            c.kind = Click::Page;
            c.a = pages[i].id;
            hit(x, ty, x + w, ty + th, c);
            x += w + 10;
        }
        if (pages.size() > 1) Pill(g, x, cy, rb);
    }

    // ---- the list panel ----
    {
        const float x = 112, y = 150, w = 664, h = 452;
        g.Glow(x, y, w, h, kListR, 40, kBlack, 0.6f);
        g.Fill(x, y, w, h, kListR, kPanel, 0.72f);
        g.InsetGlow(x, y, w, h, kListR, 30, kLime, 0.06f);
        g.Stroke(x, y, w, h, kListR, kLime, 0.28f);
        const Face& more = g.Exo4();
        // the MORE marks press too: a page of rows (less one) up or down
        auto centred = [&](const std::string& text, float cy, int rows) {
            if (text.empty()) return;
            const float tw = g.Width(more, 11, text, 2), tx = 112 + w * 0.5f - tw * 0.5f;
            const ImVec2 ha = g.P(tx - 14, cy - 11), hb = g.P(tx + tw + 14, cy + 11);
            const bool over = live && in.mouse.x >= ha.x && in.mouse.x < hb.x && in.mouse.y >= ha.y && in.mouse.y < hb.y;
            g.TextAt(more, 11, tx, cy, text, over ? kBright : kMuted, 1, 2);
            Click c;
            c.kind = Click::Scroll;
            c.a = rows;
            hit(tx - 14, cy - 11, tx + tw + 14, cy + 11, c);
        };
        if (!guide_page) {
            centred(m.MoreAbove() ? "\xE2\x96\xB2  MORE" : "", 172, -(kVisibleRows - 1));
            centred(m.MoreBelow() ? "\xE2\x96\xBC  MORE" : "", 580, kVisibleRows - 1);
        }

        if (guide_page) {
            if (m.GuideContents()) PaintGuideContents(g, in, m, live, hit);
            else PaintGuideReader(g, in, m, gcache_, report_, report_ok_, live, hit);
        } else if (list) {
            const int scroll = m.Scroll(), count = m.ItemCount();
            // pictures: a page's rows have a place for one if any row has one
            std::vector<void*> icons(size_t(kVisibleRows), nullptr);
            bool any_icon = false;
            if (m.PageId() == 3 && in.icon)
                for (int j = 0; j < kVisibleRows && scroll + j < count; j++) {
                    icons[size_t(j)] = in.icon(m.ItemRow(scroll + j).id);
                    any_icon = any_icon || icons[size_t(j)];
                }
            for (int j = 0; j < kVisibleRows && scroll + j < count; j++) {
                const int item = scroll + j;
                const Row r = m.ItemRow(item);
                const bool on = item == m.Focus();
                const float ry = kRowsY + float(j) * kRowPitch, rx = kRowsX, rw = kRowsW, cy = ry + kRowH * 0.5f;
                if (on) {
                    g.Glow(rx, ry, rw, kRowH, kRowR, 20, kLime, 0.35f);
                    g.FillH(rx, ry, rw, kRowH, kRowR, kLime, 0.26f, kLime, 0.08f);
                    g.Stroke(rx, ry, rw, kRowH, kRowR, kLime, 1);
                } else {
                    dl->AddLine(g.P(rx + 8, ry + kRowH - 0.5f), g.P(rx + rw - 8, ry + kRowH - 0.5f), g.Col(kLime, 0.1f), 1.0f);
                }
                Click c;
                c.kind = Click::Row;
                c.a = item;
                hit(rx, ry, rx + rw, ry + kRowH, c);

                // the value, at the right
                const float right = rx + rw - 1 - 16;
                float value_left = right;
                switch (r.kind) {
                    case RowKind::Bool:
                    case RowKind::Achievement: {
                        std::string text = r.kind == RowKind::Bool ? r.value : (r.points ? std::to_string(r.points) + " PTS" + (r.earned ? "  \xE2\x9C\x93" : "") : (r.earned ? "\xE2\x9C\x93" : ""));
                        const bool lit = r.kind == RowKind::Bool ? r.on : r.earned;
                        // an achievement worth nothing, not earned: no pill
                        if (!text.empty()) {
                            const float pw = std::max(64.0f, g.Width(g.Mono(), 14, text, 2) + 24), ph = 24;
                            const float px = right - pw;
                            if (lit) {
                                g.Glow(px, cy - ph * 0.5f, pw, ph, Same(12), 12, kLime, 0.6f);
                                g.Fill(px, cy - ph * 0.5f, pw, ph, Same(12), kLime, 1);
                            } else {
                                g.Stroke(px, cy - ph * 0.5f, pw, ph, Same(12), kLime, 0.35f);
                            }
                            const float tw = g.Width(g.Mono(), 14, text, 2);
                            g.TextAt(g.Mono(), 14, px + (pw - tw) * 0.5f, cy, text, lit ? kDark : kMuted, 1, 2);
                            value_left = px;
                        }
                        // the count towards it ("82 / 100"), left of the pill
                        if (!r.progress.empty()) {
                            const float tw = g.Width(g.Mono(), 14, r.progress, 1), px = value_left - 14 - tw;
                            g.TextAt(g.Mono(), 14, px, cy, r.progress, kBody, 1, 1);
                            value_left = px;
                        }
                        break;
                    }
                    case RowKind::Slider: {
                        const float bw = 170, bh = 8, vw = 54, gap = 12;
                        const float vx = right - vw, bx = vx - gap - bw, by = cy - bh * 0.5f;
                        g.Fill(bx, by, bw, bh, Same(4), kLime, 0.16f);
                        const float fw = bw * std::clamp(r.fraction, 0.0f, 1.0f);
                        if (fw > 0.5f) g.Fill(bx, by, fw, bh, {4, fw >= bw ? 4.0f : 0.0f, fw >= bw ? 4.0f : 0.0f, 4}, kLime, 1);
                        const float tw = g.Width(g.Mono(), 16, r.value);
                        g.TextAt(g.Mono(), 16, right - tw, cy, r.value, kBright, 1);
                        value_left = bx;
                        Hit h;
                        h.a = g.P(bx - 6, cy - 13);
                        h.b = g.P(bx + bw + 6, cy + 13);
                        h.click.kind = Click::Slider;
                        h.click.a = item;
                        h.track_x0 = g.P(bx, 0).x;
                        h.track_x1 = g.P(bx + bw, 0).x;
                        if (live) hits_.push_back(h);
                        break;
                    }
                    case RowKind::Choice: {
                        const std::string text = (r.can_prev ? "\xE2\x80\xB9  " : "    ") + r.value + (r.can_next ? "  \xE2\x80\xBA" : "    ");
                        const float tw = g.Width(g.Mono(), 16, text, 1);
                        g.TextAt(g.Mono(), 16, right - tw, cy, text, kBright, 1, 1);
                        value_left = right - tw;
                        break;
                    }
                    case RowKind::Link:
                    case RowKind::Action: {
                        const char* word = r.kind == RowKind::Link ? "OPEN \xE2\x80\xBA" : "RUN \xE2\x80\xBA";
                        const float tw = g.Width(g.Exo4(), 14, word, 2);
                        g.TextAt(g.Exo4(), 14, right - tw, cy, word, kLink, 1, 2);
                        value_left = right - tw;
                        break;
                    }
                }
                // the label
                float lx = rx + 1 + 16;
                if (any_icon) {
                    const float side = 28, ix = lx, iy = cy - side * 0.5f;
                    if (icons[size_t(j)]) {
                        dl->AddImageRounded(ImTextureID(icons[size_t(j)]), g.P(ix, iy), g.P(ix + side, iy + side), ImVec2(0, 0), ImVec2(1, 1), g.Col(kWhite, r.earned ? 1.0f : 0.4f),
                                            side * 0.5f * s);
                    } else {
                        g.Stroke(ix, iy, side, side, Same(side * 0.5f), kLime, 0.3f);
                    }
                    lx += side + 10;
                }
                const bool dim = r.kind == RowKind::Achievement && !r.earned;
                const std::string label = g.Fit(on ? g.Exo6() : g.Exo4(), 17, r.label, value_left - 12 - lx, 0.5f);
                if (on) {
                    g.GlowText(g.Exo6(), 17, lx, cy - 17 * kExoLine * 0.5f, label, kLime, 0.7f, 10, 0.5f);
                    g.TextAt(g.Exo6(), 17, lx, cy, label, kFocused, 1, 0.5f);
                } else {
                    g.TextAt(g.Exo4(), 17, lx, cy, label, dim ? kMuted : kBody, 1, 0.5f);
                }
            }
        } else {
            // the keyboard keys screen
            const int scroll = m.KeyScroll(), count = m.KeyRowCount();
            const CaptureView cap = m.Capture(in.now);
            for (int j = 0; j < kVisibleRows && scroll + j < count; j++) {
                const int row = scroll + j;
                const KeyRowView kr = m.KeyRowAt(row);
                const bool on = row == m.KeyFocusRow();
                const float ry = kRowsY + float(j) * kRowPitch, rx = kRowsX, rw = kRowsW, cy = ry + kRowH * 0.5f;
                if (on) {
                    g.Glow(rx, ry, rw, kRowH, kRowR, 20, kLime, 0.35f);
                    g.FillH(rx, ry, rw, kRowH, kRowR, kLime, 0.26f, kLime, 0.08f);
                    g.Stroke(rx, ry, rw, kRowH, kRowR, kLime, 1);
                } else {
                    dl->AddLine(g.P(rx + 8, ry + kRowH - 0.5f), g.P(rx + rw - 8, ry + kRowH - 0.5f), g.Col(kLime, 0.1f), 1.0f);
                }
                // the caps: each key, then a + (or RESET alone)
                struct Cap {
                    std::string text;
                    bool add, waiting, sel;
                    float w;
                };
                std::vector<Cap> caps;
                const int slots = kr.reset ? 1 : int(kr.keys.size()) + 1;
                for (int i = 0; i < slots; i++) {
                    Cap c;
                    c.add = !kr.reset && i == int(kr.keys.size());
                    c.waiting = cap.on && cap.row == row && cap.slot == i;
                    c.sel = on && i == m.KeyFocusSlot();
                    c.text = c.waiting ? "PRESS A KEY\xE2\x80\xA6 " + std::to_string(cap.seconds_left) : kr.reset ? "RESET" : c.add ? "+" : kr.keys[size_t(i)];
                    c.w = g.Width(g.Mono(), 14, c.text, 1) + 24 + 2;
                    caps.push_back(c);
                }
                float total = 6.0f * float(caps.size() - 1);
                for (const Cap& c : caps) total += c.w;
                float cx = rx + rw - 1 - 16 - total;
                const float ch = 14 * kMonoLine + 8 + 2;
                for (size_t i = 0; i < caps.size(); i++) {
                    const Cap& c = caps[i];
                    const float cyt = cy - ch * 0.5f;
                    if (c.waiting) {
                        g.Glow(cx, cyt, c.w, ch, Same(12), 16, kAmber, 0.7f);
                        g.Fill(cx, cyt, c.w, ch, Same(12), kAmber, 1);
                        g.Stroke(cx, cyt, c.w, ch, Same(12), kAmber, 1);
                    } else if (c.sel) {
                        g.Glow(cx, cyt, c.w, ch, Same(12), 12, kLime, 0.6f);
                        g.Fill(cx, cyt, c.w, ch, Same(12), kLime, 1);
                        g.Stroke(cx, cyt, c.w, ch, Same(12), kLime, 1);
                    } else if (c.add) {
                        g.Dashed(cx, cyt, c.w, ch, Same(12), kLime, 0.45f, 4, 3);
                    } else {
                        g.Fill(cx, cyt, c.w, ch, Same(12), kLime, 0.1f);
                        g.Stroke(cx, cyt, c.w, ch, Same(12), kLime, 0.35f);
                    }
                    g.TextAt(g.Mono(), 14, cx + 13, cy, c.text, c.waiting ? kAmberText : c.sel ? kDark : c.add ? kMuted : kKeyText, 1, 1);
                    Click k;
                    k.kind = Click::Slot;
                    k.a = row;
                    k.b = int(i);
                    hit(cx, cyt, cx + c.w, cyt + ch, k);
                    // a key's little ×, on the one the pointer is over or that has the focus: takes it away
                    if (live && !c.add && !kr.reset && !c.waiting && !m.Capturing()) {
                        const float bx = cx + c.w - 3, by = cyt + 2, br = 7;
                        auto over = [&](float x0, float y0, float x1, float y1) {
                            const ImVec2 a = g.P(x0, y0), b = g.P(x1, y1);
                            return in.mouse.x >= a.x && in.mouse.x < b.x && in.mouse.y >= a.y && in.mouse.y < b.y;
                        };
                        const bool on_badge = over(bx - 9, by - 9, bx + 9, by + 9);
                        if ((c.sel && !pad) || on_badge || over(cx, cyt, cx + c.w, cyt + ch)) {
                            dl->AddCircleFilled(g.P(bx, by), br * s, g.Col(kDark, 0.95f), 20);
                            dl->AddCircle(g.P(bx, by), br * s, g.Col(on_badge ? kBright : kMuted, on_badge ? 1.0f : 0.8f), 20, 1.0f);
                            const float d = 2.6f, th = 1.5f * s;
                            const ImU32 col = g.Col(on_badge ? kBright : kMuted, 1);
                            dl->AddLine(g.P(bx - d, by - d), g.P(bx + d, by + d), col, th);
                            dl->AddLine(g.P(bx - d, by + d), g.P(bx + d, by - d), col, th);
                            Click rm;
                            rm.kind = Click::Remove;
                            rm.a = row;
                            rm.b = int(i);
                            hit(bx - 9, by - 9, bx + 9, by + 9, rm);
                        }
                    }
                    cx += c.w + 6;
                }
                const std::string label = g.Fit(on ? g.Exo6() : g.Exo4(), 17, kr.label, cx - rx - 40, 0.5f);
                if (on) {
                    g.GlowText(g.Exo6(), 17, rx + 17, cy - 17 * kExoLine * 0.5f, label, kLime, 0.7f, 10, 0.5f);
                    g.TextAt(g.Exo6(), 17, rx + 17, cy, label, kFocused, 1, 0.5f);
                } else {
                    g.TextAt(g.Exo4(), 17, rx + 17, cy, label, kBody, 1, 0.5f);
                }
            }
        }
    }

    // ---- the side panel ----
    {
        const float x = kInfoX, y = 150, w = kInfoW, h = 452;
        g.Fill(x, y, w, h, kInfoR, kPanel, 0.55f);
        g.Stroke(x, y, w, h, kInfoR, kLime, 0.18f);
        const Panel p = m.Info();
        const float ix = x + 1 + 26, iw = w - 2 - 52, top = y + 1 + 26, bottom = y + h - 1 - 26;
        // the foot, from the bottom up: the accent line under it (one line, cut to the width) when there is one
        const std::vector<std::string> foot = g.Wrap(g.Mono(), 13, p.foot, iw, 1);
        const float foot_line = 13 * kMonoLine, next_h = p.foot_next.empty() ? 0.0f : foot_line + 4;
        const float foot_h = 1 + 8 + foot_line * float(foot.size()) + next_h;
        const float foot_top = bottom - foot_h;
        g.FillH(ix, foot_top, iw, 1, Same(0), kLime, 0.5f, kLime, 0.0f);
        for (size_t i = 0; i < foot.size(); i++) g.Text(g.Mono(), 13, ix, foot_top + 1 + 8 + foot_line * float(i), foot[i], kMuted, 1, 1);
        if (next_h > 0) g.Text(g.Mono(), 13, ix, foot_top + 1 + 8 + foot_line * float(foot.size()) + 4, g.Fit(g.Mono(), 13, p.foot_next, iw, 1), kLink, 1, 1);
        // the rest is cut off above it
        dl->PushClipRect(g.P(ix - 30, top - 10), g.P(ix + iw + 30, foot_top - 6), true);
        float cy = top;
        g.Text(g.Exo6(), 11, ix, cy, p.kicker, kMuted, 1, 3);
        cy += 11 * kExoLine + 14;
        const std::vector<std::string> label = g.Wrap(g.Exo7(), 26, p.label, iw);
        const float label_lh = 26 * 1.15f;
        for (size_t i = 0; i < label.size(); i++) {
            const float ly = cy + label_lh * float(i) + (label_lh - 26 * kExoLine) * 0.5f;
            g.GlowText(g.Exo7(), 26, ix, ly, label[i], kLime, 0.4f, 12);
            g.Text(g.Exo7(), 26, ix, ly, label[i], kBright, 1);
        }
        cy += label_lh * float(label.size()) + 14;
        if (guide_page) PaintGuideSide(g, m, ix, iw, cy, foot_top - 8, live, hit);
        const std::vector<std::string> help = g.Wrap(g.Exo4(), 15, p.help, iw);  // (the Guide's panel has none)
        const float help_lh = 15 * 1.5f;
        for (size_t i = 0; i < help.size(); i++) g.Text(g.Exo4(), 15, ix, cy + help_lh * float(i) + (help_lh - 15 * kExoLine) * 0.5f, help[i], kBody, 1);
        cy += help_lh * float(help.size()) + 14;
        const std::string note = m.Note(in.now);
        if (!note.empty()) {
            const bool bad = m.NoteBad();
            const std::vector<std::string> lines = g.Wrap(g.Exo4(), 14, note, iw - 24 - 2);
            const float lh = 14 * 1.45f, bh = lh * float(lines.size()) + 20 + 2;
            const Rgb bg = bad ? kAmber : kLime;
            g.Fill(ix, cy, iw, bh, Same(10), bg, bad ? 0.12f : 0.1f);
            g.Stroke(ix, cy, iw, bh, Same(10), bg, bad ? 0.45f : 0.4f);
            for (size_t i = 0; i < lines.size(); i++)
                g.Text(g.Exo4(), 14, ix + 1 + 12, cy + 1 + 10 + lh * float(i) + (lh - 14 * kExoLine) * 0.5f, lines[i], bad ? kNoteBad : kNoteGood, 1);
        }
        dl->PopClipRect();
    }

    // ---- the hint row ----
    {
        const std::vector<Hint> hints = m.Hints();
        const bool sounds = m.HasSoundsSwitch() && m.IsOpen();
        const float sh = 13 * kExoLine + 12 + 2;
        const float row_h = sounds ? std::max(24.0f, sh) : 24.0f, cy = 720 - 34 - row_h * 0.5f;
        float x = 112;
        // the hints and the sounds button share the row: the space between hints closes up (to 12 units) when the Guide's six would run into the button
        float gap = 26;
        if (sounds && hints.size() > 1) {
            float used = 0;
            for (const Hint& h : hints) {
                HintGlyphLook look;
                const bool button = pad && PadLetter(h.glyph, look);
                used += (button ? 24.0f : PillWidth(g, h.glyph)) + 8 + g.Width(g.Exo4(), 14, h.text, 1);
            }
            const std::string text = m.SoundsOn() ? "MENU SOUNDS: ON" : "MENU SOUNDS: OFF";
            const float room = 1168 - (g.Width(g.Exo4(), 13, text, 1) + 28 + 2) - 20 - 112 - used;
            gap = std::clamp(room / float(hints.size() - 1), 12.0f, 26.0f);
        }
        for (const Hint& h : hints) {
            HintGlyphLook look;
            const bool button = pad && PadLetter(h.glyph, look);
            float gw;
            if (button) {
                gw = 24;
                g.Fill(x, cy - 12, 24, 24, Same(12), look.bg, 1);
                const float tw = g.Width(g.Exo7(), 13, h.glyph);
                g.TextAt(g.Exo7(), 13, x + (24 - tw) * 0.5f, cy, h.glyph, look.fg, 1);
            } else {
                gw = PillWidth(g, h.glyph);
                Pill(g, x, cy, h.glyph);
            }
            g.TextAt(g.Exo4(), 14, x + gw + 8, cy, h.text, kBody, 1, 1);
            x += gw + 8 + g.Width(g.Exo4(), 14, h.text, 1) + gap;
        }
        if (sounds) {
            const std::string text = m.SoundsOn() ? "MENU SOUNDS: ON" : "MENU SOUNDS: OFF";
            const float bw = g.Width(g.Exo4(), 13, text, 1) + 28 + 2, bx = 1168 - bw;
            g.Stroke(bx, cy - sh * 0.5f, bw, sh, Same(16), kLime, 0.4f);
            g.TextAt(g.Exo4(), 13, bx + 15, cy, text, kBody, 1, 1);
            Click c;
            c.kind = Click::Sounds;
            hit(bx, cy - sh * 0.5f, bx + bw, cy + sh * 0.5f, c);
        }
    }

    // ---- a question ----
    if (dialog) {
        const bool reset = m.CurrentDialog() == Dialog::Reset;
        g.Slide(0);
        dl->AddRectFilled(in.pos, ImVec2(in.pos.x + in.size.x, in.pos.y + in.size.y), g.Col({2, 6, 2}, 0.7f));
        const std::string title = reset ? "Reset every key?" : "Quit the game?";
        const std::string text = reset ? "Every action goes back to the keys the game started with." : "Progress since the last save is lost.";
        const float bw = 520, iw = bw - 2 * 38;
        const std::vector<std::string> lines = g.Wrap(g.Exo4(), 15, text, iw);
        const float lh = 15 * 1.5f, title_h = 26 * kExoLine, button_h = 16 * kExoLine + 24 + 2;
        const float bh = 34 + title_h + 14 + lh * float(lines.size()) + 14 + 10 + button_h + 34;
        const float bx = 640 - bw * 0.5f, by = 360 - bh * 0.5f;
        const Radii r = {30, 8, 30, 8};
        g.Glow(bx, by, bw, bh, r, 50, kLime, 0.35f);
        g.Fill(bx, by, bw, bh, r, kDialog, 1);
        g.Stroke(bx, by, bw, bh, r, kLime, 1);
        float y = by + 34;
        g.Text(g.Exo7(), 26, bx + 38, y, title, kBright, 1);
        y += title_h + 14;
        for (size_t i = 0; i < lines.size(); i++) g.Text(g.Exo4(), 15, bx + 38, y + lh * float(i) + (lh - 15 * kExoLine) * 0.5f, lines[i], kBody, 1);
        y += lh * float(lines.size()) + 14 + 10;
        const float bwid = (iw - 14) * 0.5f;
        for (int i = 0; i < 2; i++) {
            const bool yes = i == 0, sel = m.DialogSelection() == (yes ? 0 : 1);
            const float x = bx + 38 + float(i) * (bwid + 14);
            const std::string label = yes ? (reset ? "RESET" : "QUIT") : "CANCEL";
            if (sel) {
                g.Glow(x, y, bwid, button_h, kButtonR, 16, kLime, 0.6f);
                g.Fill(x, y, bwid, button_h, kButtonR, kLime, 1);
                g.Stroke(x, y, bwid, button_h, kButtonR, kLime, 1);
            } else {
                g.Stroke(x, y, bwid, button_h, kButtonR, kLime, 0.4f);
            }
            const float tw = g.Width(g.Exo7(), 16, label, 2);
            g.TextAt(g.Exo7(), 16, x + (bwid - tw) * 0.5f, y + button_h * 0.5f, label, sel ? kDark : kBody, 1, 2);
            Click c;
            c.kind = Click::Dialog;
            c.yes = yes;
            if (m.IsOpen()) {
                Hit h;
                h.a = g.P(x, y);
                h.b = g.P(x + bwid, y + button_h);
                h.click = c;
                hits_.push_back(h);
            }
        }
    }

    // ---- the pointer ----
    if (!m.IsOpen() || m.Capturing()) {
        drag_ = -1;
        return;
    }
    auto inside = [&](const Hit& h) { return in.mouse.x >= h.a.x && in.mouse.x < h.b.x && in.mouse.y >= h.a.y && in.mouse.y < h.b.y; };
    auto along = [&](const Hit& h) { return std::clamp((in.mouse.x - h.track_x0) / std::max(1.0f, h.track_x1 - h.track_x0), 0.0f, 1.0f); };
    if (in.mouse_clicked) {
        drag_ = -1;
        for (size_t i = hits_.size(); i-- > 0;) {
            const Hit& h = hits_[i];
            if (!inside(h)) continue;
            Click c = h.click;
            if (c.kind == Click::Slider) {
                c.fraction = along(h);
                drag_ = c.a;
            }
            out.push_back(c);
            break;
        }
    } else if (drag_ >= 0) {
        bool found = false;
        if (in.mouse_down)
            for (const Hit& h : hits_)
                if (h.click.kind == Click::Slider && h.click.a == drag_) {
                    Click c = h.click;
                    c.fraction = along(h);
                    out.push_back(c);
                    found = true;
                }
        if (!found) drag_ = -1;
    }
    if (!in.mouse_down) drag_ = -1;
}

}  // namespace app::menu
