// The in-game menu's look (runtime/app/menu_paint.h), painted with no window, no game and no graphics card: Dear ImGui's draw lists for each screen
// of the menu (the three settings pages and the achievements, the keyboard keys screen with a wait, a refusal and a moved key, both questions, a half
// open menu, windows of other shapes and sizes, with and without the game's picture) rasterized here by a small software renderer that takes the
// triangles as a graphics card would (clipped, the vertex colours and the font atlas' texels, blended by alpha), and written as PNG files to look at.
// It checks what can be checked of a picture without looking: that every vertex is a number and inside what a window can hold, that no character
// was asked of a font that lacks it (the seven drawn as shapes are known), the backdrop's colours at the corners and the middle, that the design is
// where the mock has it (the focused row's border, the tabs, the title), that what each press means is what the model should be told (a tab, a row, a
// slider's two ends, a key, a button of a question), and that a drag follows the pointer. Prints PASS or FAIL for each; tools/checks/check_menu_paint.sh
// builds and runs it, with the folder for the pictures as its argument (none: they are not written).
#include <imgui.h>

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#define STB_IMAGE_WRITE_IMPLEMENTATION
#define STBI_WRITE_NO_STDIO
#include "gpu/stb/stb_image_write.h"

#include "app/menu_fonts.h"
#include "app/menu_paint.h"
#include "core/guide.h"

namespace app {
// as the harness's Get(): the SDK's values, then what the game's declaration turns off
Settings& Get() {
    static Settings s = [] {
        Settings d;
        ApplyGameSettings(d);
        return d;
    }();
    return s;
}
const std::vector<std::string>& ScreenNames() {
    static const std::vector<std::string> n{"main"};
    return n;
}
}  // namespace app

namespace {

using namespace app::menu;

int g_fail = 0, g_pass = 0;
void Check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    (ok ? g_pass : g_fail)++;
}

// ---- what the menu needs from the outside ----
struct Rig {
    bool windows = false;
    bool keyboard = true;
    std::shared_ptr<const guide::Doc> guide;  // the made up guide of tools/checks/fixture/guide.md, for the scenes that have one
    keys::Map map;
    Rig() {
        std::string t[keys::kCount];
        for (uint32_t a = 0; a < keys::kCount; a++) t[a] = keys::kDefaults[a];
        map = keys::ParseMap(t);
    }
    Env MakeEnv() {
        Env e;
        e.windows = windows;
        e.settings = [] { return app::SettingsList(); };
        e.keyboard_on = [this] { return keyboard; };
        e.sounds_on = [] { return true; };
        e.achievements = [] {
            std::vector<AchRow> v;
            const char* titles[] = {"Welcome to the Test Town", "The Gathering", "Tough School", "Bad Habits", "Test Pilot's Party", "Reptile Room", "Go Fish Again", "Homeward",
                                    "Becoming Seven", "Doubleland", "Restful", "Prophecy of Tests"};
            for (int i = 0; i < 12; i++)
                v.push_back({titles[i], "Beat the boss of the place number " + std::to_string(i + 1) + ", with a description that is a little long to see how it wraps.", i < 3,
                             i < 3 ? "2026-12-0" + std::to_string(i + 1) + " 20:15" : "", "ach" + std::to_string(i), uint32_t(i == 11 ? 25 : i == 5 ? 0 : 10),
                             // a counter: earned (nothing shown), short of the target, past it, with no points (the count has the row to itself)
                             uint64_t(i == 0 ? 100 : i == 3 ? 82 : i == 4 ? 250 : i == 5 ? 7 : 0), uint32_t(i == 0 || i == 3 || i == 4 || i == 5 ? 100 : 0)});
            return v;
        };
        e.keys_now = [this] { return map; };
        e.default_keys = [](uint32_t a) { return std::string(keys::kDefaults[a]); };
        e.keys_apply = [this](const keys::Map& m, const keys::Outcome&) { map = m; };
        e.setting_changed = [](const cfg::Desc&) {};
        e.guide = [this] { return guide; };
        e.actions.push_back({"achievements.notify", "Show a test note", "Shows a note like the one an earned achievement gets, in the corner of the screen.", [] { return ActionResult{}; }});
        return e;
    }
};

// ---- a graphics card's part, in software ----
struct Texture {
    int w = 0, h = 0;
    std::vector<uint8_t> rgba;
};

struct Image {
    int w, h;
    std::vector<float> px;  // rgb, 0..1
    Image(int w_, int h_) : w(w_), h(h_), px(size_t(w_) * size_t(h_) * 3, 0.0f) {}
    float* at(int x, int y) { return &px[(size_t(y) * size_t(w) + size_t(x)) * 3]; }
};

void Sample(const Texture& t, float u, float v, float out[4]) {
    // bilinear, clamped, as a sampler with linear filtering
    const float fx = u * float(t.w) - 0.5f, fy = v * float(t.h) - 0.5f;
    const int x0 = int(std::floor(fx)), y0 = int(std::floor(fy));
    const float ax = fx - float(x0), ay = fy - float(y0);
    auto texel = [&](int x, int y, int c) {
        x = std::clamp(x, 0, t.w - 1);
        y = std::clamp(y, 0, t.h - 1);
        return float(t.rgba[(size_t(y) * size_t(t.w) + size_t(x)) * 4 + size_t(c)]) / 255.0f;
    };
    for (int c = 0; c < 4; c++) {
        const float top = texel(x0, y0, c) * (1 - ax) + texel(x0 + 1, y0, c) * ax, bot = texel(x0, y0 + 1, c) * (1 - ax) + texel(x0 + 1, y0 + 1, c) * ax;
        out[c] = top * (1 - ay) + bot * ay;
    }
}

struct Frame {
    int vertices = 0, triangles = 0;
    bool finite = true;
    float min_x = 1e9f, min_y = 1e9f, max_x = -1e9f, max_y = -1e9f;
};

Frame Rasterize(const ImDrawData* dd, Image& img, const Texture& atlas, const void* atlas_id, const Texture* picture, const void* picture_id, const Texture* icon, const void* icon_id) {
    Frame f;
    for (int n = 0; n < dd->CmdListsCount; n++) {
        const ImDrawList* dl = dd->CmdLists[n];
        for (const ImDrawCmd& cmd : dl->CmdBuffer) {
            if (cmd.UserCallback) continue;
            const Texture* tex = nullptr;
            const void* id = reinterpret_cast<const void*>(cmd.GetTexID());
            if (id == atlas_id) tex = &atlas;
            else if (picture && id == picture_id) tex = picture;
            else if (icon && id == icon_id) tex = icon;
            const int cx0 = std::max(0, int(cmd.ClipRect.x)), cy0 = std::max(0, int(cmd.ClipRect.y)), cx1 = std::min(img.w, int(std::ceil(cmd.ClipRect.z))),
                      cy1 = std::min(img.h, int(std::ceil(cmd.ClipRect.w)));
            for (unsigned i = 0; i + 2 < cmd.ElemCount; i += 3) {
                const ImDrawVert* v[3];
                for (int k = 0; k < 3; k++) {
                    v[k] = &dl->VtxBuffer[int(cmd.VtxOffset) + int(dl->IdxBuffer[int(cmd.IdxOffset + i) + k])];
                    f.vertices++;
                    if (!std::isfinite(v[k]->pos.x) || !std::isfinite(v[k]->pos.y) || !std::isfinite(v[k]->uv.x) || !std::isfinite(v[k]->uv.y)) f.finite = false;
                    f.min_x = std::min(f.min_x, v[k]->pos.x);
                    f.max_x = std::max(f.max_x, v[k]->pos.x);
                    f.min_y = std::min(f.min_y, v[k]->pos.y);
                    f.max_y = std::max(f.max_y, v[k]->pos.y);
                }
                f.triangles++;
                const float x0 = v[0]->pos.x, y0 = v[0]->pos.y, x1 = v[1]->pos.x, y1 = v[1]->pos.y, x2 = v[2]->pos.x, y2 = v[2]->pos.y;
                const float area = (x1 - x0) * (y2 - y0) - (x2 - x0) * (y1 - y0);
                if (std::fabs(area) < 1e-6f) continue;
                const int bx0 = std::max(cx0, int(std::floor(std::min({x0, x1, x2})))), bx1 = std::min(cx1, int(std::ceil(std::max({x0, x1, x2}))));
                const int by0 = std::max(cy0, int(std::floor(std::min({y0, y1, y2})))), by1 = std::min(cy1, int(std::ceil(std::max({y0, y1, y2}))));
                for (int y = by0; y < by1; y++)
                    for (int x = bx0; x < bx1; x++) {
                        const float px = float(x) + 0.5f, py = float(y) + 0.5f;
                        const float w0 = ((x1 - px) * (y2 - py) - (x2 - px) * (y1 - py)) / area, w1 = ((x2 - px) * (y0 - py) - (x0 - px) * (y2 - py)) / area, w2 = 1 - w0 - w1;
                        if (w0 < -1e-5f || w1 < -1e-5f || w2 < -1e-5f) continue;
                        float c[4] = {0, 0, 0, 0};
                        for (int k = 0; k < 4; k++) {
                            auto comp = [&](const ImDrawVert* q) { return float((q->col >> (8 * k)) & 0xFF) / 255.0f; };
                            c[k] = w0 * comp(v[0]) + w1 * comp(v[1]) + w2 * comp(v[2]);
                        }
                        if (tex) {
                            float t[4];
                            Sample(*tex, w0 * v[0]->uv.x + w1 * v[1]->uv.x + w2 * v[2]->uv.x, w0 * v[0]->uv.y + w1 * v[1]->uv.y + w2 * v[2]->uv.y, t);
                            for (int k = 0; k < 4; k++) c[k] *= t[k];
                        }
                        float* d = img.at(x, y);
                        for (int k = 0; k < 3; k++) d[k] = c[k] * c[3] + d[k] * (1 - c[3]);
                    }
            }
        }
    }
    return f;
}

void WritePng(const std::string& path, Image& img) {
    std::vector<uint8_t> out(size_t(img.w) * size_t(img.h) * 3);
    for (size_t i = 0; i < out.size(); i++) out[i] = uint8_t(std::clamp(img.px[i], 0.0f, 1.0f) * 255.0f + 0.5f);
    std::vector<uint8_t> png;
    stbi_write_png_to_func([](void* ctx, void* data, int n) { static_cast<std::vector<uint8_t>*>(ctx)->insert(static_cast<std::vector<uint8_t>*>(ctx)->end(), static_cast<uint8_t*>(data), static_cast<uint8_t*>(data) + n); },
                           &png, img.w, img.h, 3, out.data(), img.w * 3);
    if (FILE* f = std::fopen(path.c_str(), "wb")) {
        std::fwrite(png.data(), 1, png.size(), f);
        std::fclose(f);
    }
}

// a test picture: a diagonal of colours with a ring, 256 square (never anything from a game)
Texture MakePicture(bool round) {
    Texture t;
    t.w = t.h = 256;
    t.rgba.resize(size_t(t.w) * size_t(t.h) * 4);
    for (int y = 0; y < t.h; y++)
        for (int x = 0; x < t.w; x++) {
            uint8_t* p = &t.rgba[(size_t(y) * size_t(t.w) + size_t(x)) * 4];
            const float u = float(x) / 255.0f, v = float(y) / 255.0f, d = std::hypot(u - 0.5f, v - 0.5f);
            p[0] = uint8_t(60 + 140 * u);
            p[1] = uint8_t(40 + 120 * v);
            p[2] = uint8_t(120 + 80 * (1 - u));
            p[3] = 255;
            if (round && d > 0.48f) p[0] = p[1] = p[2] = 20;
            if (std::fabs(d - 0.3f) < 0.03f) p[0] = p[1] = p[2] = 240;
        }
    return t;
}

struct Rect {
    int x, y, w, h;
};

// how many pixels in `r` are (near) this colour
int Count(Image& img, Rect r, float cr, float cg, float cb, float tol) {
    int n = 0;
    for (int y = std::max(0, r.y); y < std::min(img.h, r.y + r.h); y++)
        for (int x = std::max(0, r.x); x < std::min(img.w, r.x + r.w); x++) {
            const float* p = img.at(x, y);
            if (std::fabs(p[0] - cr) <= tol && std::fabs(p[1] - cg) <= tol && std::fabs(p[2] - cb) <= tol) n++;
        }
    return n;
}

// the brightest pixel's value in a region
float Brightest(Image& img, Rect r) {
    float best = 0;
    for (int y = std::max(0, r.y); y < std::min(img.h, r.y + r.h); y++)
        for (int x = std::max(0, r.x); x < std::min(img.w, r.x + r.w); x++) {
            const float* p = img.at(x, y);
            best = std::max(best, std::max(p[0], std::max(p[1], p[2])));
        }
    return best;
}

struct Shot {
    std::string name;
    int w = 1280, h = 720;
    bool picture = true, icons = true, sounds_off = false;
};

}  // namespace

int main(int argc, char** argv) {
    const std::string out_dir = argc > 1 ? argv[1] : "";
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGuiIO& io = ImGui::GetIO();
    io.IniFilename = nullptr;
    io.DeltaTime = 1.0f / 60.0f;
    io.DisplaySize = ImVec2(1280, 720);
    io.BackendFlags |= ImGuiBackendFlags_RendererHasVtxOffset;  // as both of the game's backends say: a dense screen may have more than 65535 vertices in a list
    Check(LoadFonts(io), "the four fonts load into the atlas");
    io.Fonts->AddFontDefault();  // the font the game's other windows would have
    unsigned char* pixels = nullptr;
    int aw = 0, ah = 0;
    io.Fonts->GetTexDataAsRGBA32(&pixels, &aw, &ah);
    Texture atlas;
    atlas.w = aw;
    atlas.h = ah;
    atlas.rgba.assign(pixels, pixels + size_t(aw) * size_t(ah) * 4);
    static int atlas_id_object, picture_id_object, icon_id_object;
    const void* atlas_id = &atlas_id_object;
    io.Fonts->SetTexID(ImTextureID(&atlas_id_object));
    Check(aw <= 4096 && ah <= 4096, "the atlas is " + std::to_string(aw) + " x " + std::to_string(ah) + ", within 4096");
    const Texture picture = MakePicture(false), icon = MakePicture(true);

    const Fonts& fonts = GetFonts();
    Check(fonts.exo400 && fonts.exo600 && fonts.exo700 && fonts.mono && fonts.exo400->FontSize == 36.0f && fonts.mono->FontSize == 28.0f, "Exo 2 at 400, 600 and 700 and Share Tech Mono are made, at the sizes the atlas draws them");
    // the line heights the look assumes are the fonts' own (ImGui's size is from the highest ascender to the lowest descender)
    Check(std::fabs((fonts.exo400->Ascent - fonts.exo400->Descent) - fonts.exo400->FontSize) < 2.0f && std::fabs((fonts.mono->Ascent - fonts.mono->Descent) - fonts.mono->FontSize) < 2.0f,
          "a font's ascent and descent span its size, which the CSS-to-ImGui size factors assume");
    // the characters the look draws from the fonts, and the eight it draws as shapes
    {
        std::string missing;
        for (uint32_t c : {0x20u, 0x41u, 0x7Au, 0xB7u, 0xD7u, 0x2026u, 0x2039u, 0x203Au, 0xE9u})
            for (ImFont* f : {fonts.exo400, fonts.exo600, fonts.exo700, fonts.mono})
                if (!f->FindGlyphNoFallback(ImWchar(c))) missing += " U+" + std::to_string(c) + " in " + f->ConfigData->Name + ";";
        Check(missing.empty(), "every character the look takes from a font is in it" + (missing.empty() ? std::string() : " (not:" + missing + ")"));
        std::string wrongly;
        for (uint32_t c : {0x25B2u, 0x25BCu, 0x25B6u, 0x2713u, 0x2190u, 0x2192u, 0x2191u, 0x2193u})
            for (ImFont* f : {fonts.exo400, fonts.exo600, fonts.exo700, fonts.mono})
                if (f->FindGlyphNoFallback(ImWchar(c))) wrongly += " U+" + std::to_string(c);
        Check(wrongly.empty() && Painter::IsShapeGlyph(0x25B2) && Painter::IsShapeGlyph(0x2713) && Painter::IsShapeGlyph(0x2190) && Painter::IsShapeGlyph(0x2192) &&
                  Painter::IsShapeGlyph(0x25BC) && Painter::IsShapeGlyph(0x25B6) && Painter::IsShapeGlyph(0x2191) && Painter::IsShapeGlyph(0x2193) && !Painter::IsShapeGlyph(0x2039),
              "the eight characters no font has (the three triangles, the check mark, the four arrows) are the ones drawn as shapes");
    }

    int shot_no = 0;
    // one frame of the menu, as `setup` leaves it, in a window of `shot.w` x `shot.h`; the picture is written when a folder was given
    struct Result {
        Image img;
        Frame frame;
        std::vector<Painter::Hit> hits;
        Result() : img(1, 1) {}
    };
    auto frame_of = [&](Menu& m, double now, const Shot& shot, Painter& painter, std::vector<Click>* clicks = nullptr, ImVec2 mouse = {-1e6f, -1e6f}, bool down = false,
                        bool clicked = false, float fps = 60) {
        Result r;
        r.img = Image(shot.w, shot.h);
        io.DisplaySize = ImVec2(float(shot.w), float(shot.h));
        ImGui::NewFrame();
        PaintIn in;
        in.menu = &m;
        in.now = now;
        in.draw = ImGui::GetBackgroundDrawList();
        in.pos = ImVec2(0, 0);
        in.size = io.DisplaySize;
        in.fps = fps;
        if (shot.picture) in.disc = {const_cast<int*>(&picture_id_object), 0.0f, 0.0f, 1.0f, 1.0f};
        if (shot.icons) in.icon = [&](const std::string& id) -> void* { return id == "ach1" || id == "ach4" ? nullptr : static_cast<void*>(&icon_id_object); };
        in.mouse = mouse;
        in.mouse_down = down;
        in.mouse_clicked = clicked;
        std::vector<Click> local;
        painter.Paint(in, clicks ? *clicks : local);
        if (const GuideLayout* l = painter.GuideReport()) m.SetGuideLayout(*l, now);  // what the game's overlay does after each frame
        ImGui::Render();
        r.frame = Rasterize(ImGui::GetDrawData(), r.img, atlas, atlas_id, &picture, &picture_id_object, &icon, &icon_id_object);
        r.hits = painter.Hits();
        if (!out_dir.empty() && !shot.name.empty()) {
            char no[8];
            std::snprintf(no, sizeof no, "%02d-", ++shot_no);
            WritePng(out_dir + "/" + no + shot.name + ".png", r.img);
        }
        return r;
    };
    auto sane = [&](const Result& r, const Shot& shot) {
        // glows and the scanlines may reach past the window (the clip rectangle cuts them); a vertex far off is a bug
        const float m = 0.25f * float(std::max(shot.w, shot.h));
        return r.frame.finite && r.frame.triangles > 100 && r.frame.min_x >= -m && r.frame.min_y >= -m && r.frame.max_x <= float(shot.w) + m && r.frame.max_y <= float(shot.h) + m;
    };

    // ---- each screen ----
    const int before_misses = Painter::GlyphMisses();
    struct Scene {
        Shot shot;
        std::function<void(Menu&)> setup;
        bool pad = false;
        bool windows = false;
        bool guide = false;  // the game has the made up guide (tools/checks/fixture/guide.md)
        bool big_facts = false;  // ... or one whose facts box is far too long for the side panel (made up here)
    };
    const std::shared_ptr<const guide::Doc> made_up = std::make_shared<const guide::Doc>(guide::Parse(guide::ReadText(GUIDE_FIXTURE)));
    Check(made_up->parts.size() == 9, "the made up guide is the one the other checks have: 9 parts");
    // a guide whose first section has a facts box of 40 long items, and four parts
    const std::shared_ptr<const guide::Doc> big_facts = [] {
        std::string t = "# Overgrown\n\n## The Long Level\n\n> **At a glance**\n";
        for (int i = 1; i <= 40; i++)
            t += "> - Fact " + std::to_string(i) + ": a made up fact about the level that runs on for long enough to need a second line or even a third one in the panel\n";
        t += "\n### First\n\nText of the first.\n\n### Second\n\nText of the second.\n\n### Third\n\nText of the third.\n\n### Fourth\n\nText of the fourth.\n";
        return std::make_shared<const guide::Doc>(guide::Parse(t));
    }();
    Check(big_facts->parts.size() == 4 && big_facts->Facts(0) && big_facts->Facts(0)->items.size() == 40, "the made up guide with the oversized facts box: 4 parts, 40 facts");
    // a frame of the menu on its own, for the painter to tell the model how tall the part is (a scene's setup is before its own first frame)
    auto lay = [&](Menu& m) {
        Painter p;
        frame_of(m, 2.0, Shot{}, p);
    };
    auto to_guide = [&](Menu& m, int part) {
        m.PickPage(kGuidePage, 0);
        if (part) m.PickGuidePart(part, 0);
        lay(m);
    };
    auto vk = [](const char* name) -> uint32_t {
        for (const keys::Key& k : keys::kKeys)
            if (keys::SameName(k.name, name)) return k.vk;
        return 0;
    };
    auto to_page = [](Menu& m, int id) { m.PickPage(id, 0); };
    auto to_keys = [&](Menu& m) {
        m.PickPage(1, 0);
        for (int i = 0; i < m.ItemCount(); i++)
            if (m.ItemRow(i).kind == RowKind::Link) {
                m.PickRow(i, 0);
                m.PickRow(i, 0);
            }
    };
    std::vector<Scene> scenes;
    scenes.push_back({{"picture-keys"}, [&](Menu&) {}});
    scenes.push_back({{"picture-pad-scrolled"}, [&](Menu& m) {
                          for (int i = 0; i < 12; i++) m.Press(Button::Down, Source::Pad, 0);
                      },
                      true});
    scenes.push_back({{"controls"}, [&](Menu& m) { to_page(m, 1); for (int i = 0; i < 3; i++) m.Press(Button::Down, Source::Key, 0); }});
    scenes.push_back({{"game"}, [&](Menu& m) { to_page(m, 2); }});
    scenes.push_back({{"achievements"}, [&](Menu& m) { to_page(m, 3); m.Press(Button::Down, Source::Key, 0); }});
    scenes.push_back({{"achievements-no-icons", 1280, 720, true, false}, [&](Menu& m) { to_page(m, 3); }});
    scenes.push_back({{"keys"}, [&](Menu& m) { to_keys(m); for (int i = 0; i < 5; i++) m.Press(Button::Down, Source::Key, 0); m.Press(Button::Right, Source::Key, 0); }});
    scenes.push_back({{"keys-pad-end"}, [&](Menu& m) { to_keys(m); for (int i = 0; i < 21; i++) m.Press(Button::Down, Source::Pad, 0); }, true});
    scenes.push_back({{"keys-capture"}, [&](Menu& m) { to_keys(m); m.Press(Button::Accept, Source::Key, 1); }});
    scenes.push_back({{"keys-refused"}, [&](Menu& m) { to_keys(m); m.Press(Button::Accept, Source::Key, 1); m.KeyDown(0x75, false, 1.5); }});
    scenes.push_back({{"keys-moved"}, [&](Menu& m) { to_keys(m); m.Press(Button::Accept, Source::Key, 1); m.KeyDown(vk("Q"), false, 1.5); }});
    scenes.push_back({{"dialog-quit"}, [&](Menu& m) { m.Press(Button::Quit, Source::Key, 0); }});
    scenes.push_back({{"dialog-reset"}, [&](Menu& m) { to_keys(m); for (int i = 0; i < 21; i++) m.Press(Button::Down, Source::Key, 0); m.Press(Button::Accept, Source::Key, 0); m.Press(Button::Left, Source::Key, 0); }});
    scenes.push_back({{"picture-no-disc", 1280, 720, false, false}, [&](Menu&) {}});
    scenes.push_back({{"picture-4x3", 1024, 768}, [&](Menu&) {}});
    scenes.push_back({{"picture-21x9", 2560, 1080}, [&](Menu&) {}});
    scenes.push_back({{"picture-1080p", 1920, 1080}, [&](Menu&) {}});
    scenes.push_back({{"picture-small", 640, 360}, [&](Menu&) {}});
    scenes.push_back({{"picture-windows"}, [&](Menu&) {}, false, true});
    // the Guide: the first text, a part with a facts box, boxes, a list and bold words; scrolled on the pad; the contents; the other text sizes; other windows
    scenes.push_back({{"game-with-guide"}, [&](Menu& m) { to_page(m, 2); for (int i = 0; i < 12; i++) m.Press(Button::Down, Source::Key, 0); }, false, false, true});
    scenes.push_back({{"guide-intro"}, [&](Menu& m) { to_guide(m, 0); }, false, false, true});
    scenes.push_back({{"guide-reader"}, [&](Menu& m) { to_guide(m, 3); }, false, false, true});
    scenes.push_back({{"guide-reader-pad-scrolled"}, [&](Menu& m) {
                          to_guide(m, 3);
                          for (int i = 0; i < 4; i++) m.Press(Button::Down, Source::Pad, 0);
                      },
                      true, false, true});
    scenes.push_back({{"guide-reader-end"}, [&](Menu& m) {
                          to_guide(m, 8);
                          for (int i = 0; i < 3; i++) m.Press(Button::Down, Source::Key, 0);
                      },
                      false, false, true});
    scenes.push_back({{"guide-contents"}, [&](Menu& m) {
                          to_guide(m, 3);
                          m.Press(Button::Remove, Source::Key, 0);
                      },
                      false, false, true});
    scenes.push_back({{"guide-contents-pad-end"}, [&](Menu& m) {
                          to_guide(m, 0);
                          m.Press(Button::Remove, Source::Pad, 0);
                          for (int i = 0; i < 12; i++) m.Press(Button::Down, Source::Pad, 0);
                      },
                      true, false, true});
    scenes.push_back({{"guide-large"}, [&](Menu& m) {
                          app::Get().guide_text_size = 2;
                          to_guide(m, 3);
                      },
                      false, false, true});
    scenes.push_back({{"guide-small"}, [&](Menu& m) {
                          app::Get().guide_text_size = 0;
                          to_guide(m, 3);
                      },
                      false, false, true});
    scenes.push_back({{"guide-4x3", 1024, 768}, [&](Menu& m) { to_guide(m, 3); }, false, false, true});
    scenes.push_back({{"guide-small-window", 640, 360}, [&](Menu& m) { to_guide(m, 3); }, true, false, true});
    scenes.push_back({{"guide-windows"}, [&](Menu& m) { to_guide(m, 3); }, false, true, true});
    scenes.push_back({{"guide-big-facts"}, [&](Menu& m) { to_guide(m, 2); }, false, false, true, true});

    for (Scene& sc : scenes) {
        Rig rig;
        rig.windows = sc.windows;
        rig.guide = sc.big_facts ? big_facts : sc.guide ? made_up : nullptr;
        guide::SetCurrent(rig.guide);  // (the setting of the text size is listed while there is a guide)
        app::Get().guide_text_size = 1;
        Painter painter;
        Menu m(rig.MakeEnv());
        m.Open(0, sc.pad ? Source::Pad : Source::Key);
        sc.setup(m);
        const double now = 2.0;  // the menu has been open for a while; a wait for a key began at 1
        Result r = frame_of(m, now, sc.shot, painter);
        Check(sane(r, sc.shot), sc.shot.name + ": " + std::to_string(r.frame.triangles) + " triangles, every vertex is a number and near the window (" + std::to_string(int(r.frame.min_x)) + ".." + std::to_string(int(r.frame.max_x)) + " x " + std::to_string(int(r.frame.min_y)) + ".." + std::to_string(int(r.frame.max_y)) + ")");
        // the backdrop reaches every corner of the window, near black there (the scanlines and the glows are a little above #020402), brighter at the middle
        const auto dark = [&](int x, int y) { return Brightest(r.img, {x, y, 3, 3}) < 0.08f; };
        Check(dark(0, 0) && dark(sc.shot.w - 3, 0) && dark(0, sc.shot.h - 3) && dark(sc.shot.w - 3, sc.shot.h - 3) && Brightest(r.img, {sc.shot.w / 2 - 20, sc.shot.h / 2 - 20, 40, 40}) > 0.04f,
              sc.shot.name + ": the backdrop is near black at the four corners of the window, edge to edge");
        // the title is bright text in the header, at the design's scale
        const float s = std::min(float(sc.shot.w) / 1280.0f, float(sc.shot.h) / 720.0f), ox = (float(sc.shot.w) - 1280 * s) * 0.5f, oy = (float(sc.shot.h) - 720 * s) * 0.5f;
        const bool has_disc = sc.shot.picture;
        const bool dialog = m.CurrentDialog() != Dialog::None;  // the screen is dimmed behind a question
        const Rect title{int(ox + (has_disc ? 164 : 48) * s), int(oy + 52 * s), int(220 * s), int(34 * s)};
        if (!dialog) Check(Brightest(r.img, title) > 0.8f, sc.shot.name + ": SETTINGS is drawn bright where the mock has it");
        if (has_disc && !dialog) {
            const Rect disc{int(ox + 48 * s), int(oy + 22 * s), int(96 * s), int(96 * s)};
            Check(Count(r.img, disc, 0.5f, 0.5f, 0.7f, 0.5f) > int(disc.w * disc.h / 2), sc.shot.name + ": the game's picture fills the 96 unit square");
        }
        // the key rows' selected row border: lime pixels where the focused row is (list screens)
        if (!m.KeysScreen() && m.ItemCount() > 0 && !dialog) {
            const int j = m.Focus() - m.Scroll();
            const Rect row{int(ox + 129 * s), int(oy + (181 + 42 * j) * s), int(630 * s), int(40 * s)};
            Check(Count(r.img, row, 139 / 255.0f, 226 / 255.0f, 58 / 255.0f, 0.2f) > int(row.w), sc.shot.name + ": the focused row has its lime border");
        }
        // the hits: a tab for each page, a row for each of the rows showing, and no others
        int tabs = 0, rows = 0, sliders = 0, slots = 0, buttons = 0, sounds = 0, screens = 0, parts = 0, more = 0, nexts = 0;
        for (const Painter::Hit& h : r.hits) {
            tabs += h.click.kind == Click::Page;
            rows += h.click.kind == Click::Row;
            sliders += h.click.kind == Click::Slider;
            slots += h.click.kind == Click::Slot;
            buttons += h.click.kind == Click::Dialog;
            sounds += h.click.kind == Click::Sounds;
            screens += h.click.kind == Click::GuideScreen;
            // the part list is in the side panel (right of x 780); the NEXT mark under the reader's text is in the left one
            if (h.click.kind == Click::GuidePart) (h.a.x >= ox + 780 * s ? parts : nexts)++;
            more += h.click.kind == Click::Scroll;
        }
        const bool on_guide = m.HasGuide() && m.PageId() == kGuidePage;
        const int shown = std::min(kVisibleRows, m.KeysScreen() ? 0 : m.ItemCount() - m.Scroll());
        if (m.CurrentDialog() != Dialog::None) {
            Check(buttons == 2 && tabs == 0 && rows == 0 && sounds == 0, sc.shot.name + ": with a question up, its two buttons are all there is to press");
        } else if (on_guide) {
            const GuideSideView side = m.GuideSide();
            const bool contents = m.GuideContents();
            Check(tabs == int(m.Pages().size()) && rows == (contents ? std::min(kGuideRows, m.GuideRowCount()) : 0) && parts >= std::min(3, int(side.parts.size())) && parts <= int(side.parts.size()) && sounds <= 1 && slots == 0 &&
                      screens == (contents ? 0 : int(m.MoreAbove()) + int(m.MoreBelow())) && more == (contents ? int(m.MoreAbove()) + int(m.MoreBelow()) : 0),
                  sc.shot.name + ": a tab for each page, " + std::to_string(rows) + " rows, a hit for each of " + std::to_string(parts) + " parts shown, a MORE mark for each way there is more (" +
                      std::to_string(screens + more) + ")");
            if (!contents) {
                // the mark under the text: NEXT (a press on it goes to the next part) at the end of a part that has one, the model's say
                const GuideReaderView nv = m.GuideReader();
                Check(nexts == (nv.next_part >= 0 ? 1 : 0), sc.shot.name + ": the NEXT mark is there exactly when the model gives a next part (" + std::to_string(nexts) + ", " + (nv.next.empty() ? "no mark" : nv.next) + ")");
            }
            // the text: bright in the window, the crumb over it in the accent, nothing past the panel (a line of text may not reach the gap between the panels)
            const Rect view{int(ox + 137 * s), int(oy + 215 * s), int(614 * s), int(352 * s)};
            const Rect crumb{int(ox + 137 * s), int(oy + 165 * s), int(614 * s), int(24 * s)};
            const Rect gap{int(ox + 780 * s), int(oy + 160 * s), int(24 * s), int(420 * s)};
            Check(Brightest(r.img, view) > 0.7f && Count(r.img, crumb, 166 / 255.0f, 239 / 255.0f, 92 / 255.0f, 0.12f) > int(20 * s) && Brightest(r.img, gap) < 0.25f,
                  sc.shot.name + ": bright text in the window, the crumb in the accent, nothing in the gap between the panels");
            if (sc.big_facts) {
                // the parts list keeps its rows inside the side panel, above its foot (the foot's rule, with the NEXT line under the foot, is at about y 530), however long the facts box
                bool inside = parts >= 3, current = false;
                for (const Painter::Hit& h : r.hits)
                    if (h.click.kind == Click::GuidePart && h.a.x >= ox + 780 * s) {
                        inside = inside && h.a.y >= oy + 300 * s && h.b.y <= oy + 530 * s && h.b.x <= ox + 1168 * s;
                        current = current || h.click.a == m.GuidePart();
                    }
                Check(inside && current, sc.shot.name + ": 40 long facts: at least three of the four parts keep their rows (the one being read among them), inside the side panel above its foot (" + std::to_string(parts) + " rows)");
            }
            if (!contents) {
                const GuideReaderView rv = m.GuideReader();
                // bold words are in the accent: the part with them in it, whatever its size
                bool bold = false;
                for (const guide::Block& b : rv.part->blocks)
                    for (const guide::Span& sp : b.spans) bold = bold || sp.bold;
                const int lime = Count(r.img, view, 166 / 255.0f, 239 / 255.0f, 92 / 255.0f, 0.1f);
                if (bold && sc.shot.name.find("scrolled") == std::string::npos && sc.shot.name != "guide-reader-end") Check(lime > int(40 * s), sc.shot.name + ": the bold words are in the accent colour (" + std::to_string(lime) + " pixels)");
            } else {
                // a row of the contents in the window: the focused one has its border
                const Rect rows_rect{int(ox + 129 * s), int(oy + 215 * s), int(630 * s), int(352 * s)};
                Check(Count(r.img, rows_rect, 139 / 255.0f, 226 / 255.0f, 58 / 255.0f, 0.15f) > int(rows_rect.w), sc.shot.name + ": the focused row of the contents has its lime border");
            }
        } else if (m.KeysScreen()) {
            Check(tabs == int(m.Pages().size()) && slots > 0 && rows == 0 && sounds == 1, sc.shot.name + ": a tab for each page, a hit for each key and +, the sounds button; " + std::to_string(slots) + " slots");
        } else {
            Check(tabs == int(m.Pages().size()) && rows == shown && sounds == 1, sc.shot.name + ": a tab for each page, a row for each row showing (" + std::to_string(rows) + "), the sounds button");
        }
        (void)sliders;
        // a half open menu: the same, dimmer
        if (sc.shot.name == "picture-keys") {
            Result half = frame_of(m, now, {"", 1280, 720}, painter);
            m.Close(now + 1);
            Result closing = frame_of(m, now + 1.0 + kTransitionSeconds * 0.5, {"half-open", 1280, 720}, painter);
            Result gone = frame_of(m, now + 1.0 + kTransitionSeconds + 0.01, {"", 1280, 720}, painter);
            Check(closing.frame.triangles > 100 && Brightest(closing.img, {0, 0, 1280, 720}) < Brightest(half.img, {0, 0, 1280, 720}) && gone.frame.triangles == 0,
                  "a menu half way through closing is drawn, dimmer, and none is drawn once it has shut");
        }
    }
    Check(Painter::GlyphMisses() == before_misses, "no character was asked of a font that lacks it, on any screen");

    // ---- the pointer ----
    {
        Rig rig;
        Painter painter;
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        Shot shot{"", 1920, 1080};
        Result r = frame_of(m, 5, shot, painter);
        auto find = [&](Click::Kind kind, int a, int b = 0) -> const Painter::Hit* {
            for (const Painter::Hit& h : r.hits)
                if (h.click.kind == kind && h.click.a == a && ((kind != Click::Slot && kind != Click::Remove) || h.click.b == b)) return &h;
            return nullptr;
        };
        auto centre = [](const Painter::Hit& h) { return ImVec2((h.a.x + h.b.x) * 0.5f, (h.a.y + h.b.y) * 0.5f); };
        // a tab
        const Painter::Hit* tab = find(Click::Page, 2);
        std::vector<Click> clicks;
        if (tab) frame_of(m, 5, shot, painter, &clicks, centre(*tab), true, true);
        Check(tab && clicks.size() == 1 && clicks[0].kind == Click::Page && clicks[0].a == 2, "a press on the third tab says page 2");
        // a row: the third of the page
        clicks.clear();
        const Painter::Hit* row = find(Click::Row, 2);
        if (row) frame_of(m, 5, shot, painter, &clicks, centre(*row), true, true);
        Check(row && clicks.size() == 1 && clicks[0].kind == Click::Row && clicks[0].a == 2, "a press on the third row says row 2");
        // outside everything
        clicks.clear();
        frame_of(m, 5, shot, painter, &clicks, ImVec2(3, 3), true, true);
        Check(clicks.empty(), "a press on the backdrop says nothing");
        // the MORE mark below the list presses: a page less a row down; there is none above at the top
        {
            const Painter::Hit* more = nullptr;
            int scrolls = 0;
            for (const Painter::Hit& h : r.hits)
                if (h.click.kind == Click::Scroll) {
                    scrolls++;
                    more = &h;
                }
            clicks.clear();
            if (more) frame_of(m, 5, shot, painter, &clicks, centre(*more), true, true);
            Check(scrolls == 1 && more && clicks.size() == 1 && clicks[0].kind == Click::Scroll && clicks[0].a == kVisibleRows - 1, "at the top of the list the one MORE mark (below) says: scroll a page less a row down");
        }
        // a slider: its two ends and the middle; a drag follows the pointer; letting go ends it
        r = frame_of(m, 5, shot, painter);
        const Painter::Hit* slider = nullptr;
        for (const Painter::Hit& h : r.hits)
            if (h.click.kind == Click::Slider) { slider = &h; break; }
        Check(slider != nullptr, "the Picture page has a slider with a hit rect of its own");
        if (slider) {
            const float y = (slider->a.y + slider->b.y) * 0.5f;
            clicks.clear();
            frame_of(m, 5, shot, painter, &clicks, ImVec2(slider->track_x0 - 2, y), true, true);
            const bool low = clicks.size() == 1 && clicks[0].kind == Click::Slider && clicks[0].fraction == 0.0f;
            clicks.clear();
            frame_of(m, 5, shot, painter, &clicks, ImVec2(slider->track_x1 + 3, y), true, false);
            const bool far = clicks.size() == 1 && clicks[0].fraction == 1.0f;
            clicks.clear();
            frame_of(m, 5, shot, painter, &clicks, ImVec2((slider->track_x0 + slider->track_x1) * 0.5f, y + 200), true, false);
            const bool mid = clicks.size() == 1 && std::fabs(clicks[0].fraction - 0.5f) < 0.01f;
            clicks.clear();
            frame_of(m, 5, shot, painter, &clicks, ImVec2((slider->track_x0 + slider->track_x1) * 0.5f, y), false, false);
            const bool up = clicks.empty();
            clicks.clear();
            frame_of(m, 5, shot, painter, &clicks, ImVec2(slider->track_x1, y), true, false);
            Check(low && far && mid && up && clicks.empty(), "a slider: a press at its left end says 0, a drag past its right end says 1 (the pointer may leave the bar), the middle 0.5, nothing after letting go");
        }
        // the keys screen: a key and a +
        m.PickPage(1, 6);
        for (int i = 0; i < m.ItemCount(); i++)
            if (m.ItemRow(i).kind == RowKind::Link) { m.PickRow(i, 6); m.PickRow(i, 6); }
        painter.EndDrag();
        r = frame_of(m, 7, shot, painter);
        const Painter::Hit* key = find(Click::Slot, 0, 0);
        const KeyRowView first = m.KeyRowAt(0);
        const Painter::Hit* plus = find(Click::Slot, 0, int(first.keys.size()));
        clicks.clear();
        if (plus) frame_of(m, 7, shot, painter, &clicks, centre(*plus), true, true);
        Check(key && plus && clicks.size() == 1 && clicks[0].kind == Click::Slot && clicks[0].a == 0 && clicks[0].b == int(first.keys.size()), "a press on a key's + says that row and slot");
        // the key list's wheel and MORE marks: scrolled to the middle both marks are there, and press the other way
        {
            m.Scroll(4, 7);
            r = frame_of(m, 7, shot, painter);
            int up = 0, down = 0;
            for (const Painter::Hit& h : r.hits)
                if (h.click.kind == Click::Scroll) (h.click.a < 0 ? up : down)++;
            Check(up == 1 && down == 1, "scrolled into the key list both MORE marks are there");
            m.Scroll(-4, 7);
        }
        // the × of a key: not there at rest on a row without the focus, there when the pointer is over the key, and it presses to remove that key
        {
            r = frame_of(m, 7, shot, painter);
            const Painter::Hit* key2 = find(Click::Slot, 2, 0);
            Check(key2 && !find(Click::Remove, 2, 0), "a key that nothing points at has no ×");
            if (key2) {
                Shot hover = shot;  // the picture of it, at the size of the hits
                hover.name = "keys-hover-remove";
                r = frame_of(m, 7, hover, painter, nullptr, centre(*key2));
                const Painter::Hit* rm = find(Click::Remove, 2, 0);
                Check(rm && !find(Click::Remove, 2, int(m.KeyRowAt(2).keys.size())), "the pointer over a key gives it a ×, and the + has none");
                if (rm) {
                    hover.name = "keys-hover-remove-badge";
                    frame_of(m, 7, hover, painter, nullptr, centre(*rm));
                    clicks.clear();
                    r = frame_of(m, 7, shot, painter);  // (the × shows at the pointer: it is the pointer that is moved on, in the next frame)
                    frame_of(m, 7, shot, painter, &clicks, centre(*rm), true, true);
                    Check(clicks.size() == 1 && clicks[0].kind == Click::Remove && clicks[0].a == 2 && clicks[0].b == 0, "a press on a key's × says: remove that row's that key (and not: change it)");
                }
            }
        }
        // a question: Quit
        m.Press(Button::Quit, Source::Key, 8);
        r = frame_of(m, 8, shot, painter);
        const Painter::Hit* yes = nullptr;
        const Painter::Hit* no = nullptr;
        for (const Painter::Hit& h : r.hits)
            if (h.click.kind == Click::Dialog) (h.click.yes ? yes : no) = &h;
        clicks.clear();
        if (yes) frame_of(m, 8, shot, painter, &clicks, centre(*yes), true, true);
        const bool said_yes = clicks.size() == 1 && clicks[0].yes;
        clicks.clear();
        if (no) frame_of(m, 8, shot, painter, &clicks, centre(*no), true, true);
        Check(yes && no && said_yes && clicks.size() == 1 && !clicks[0].yes && yes->a.x < no->a.x, "the question's buttons: Quit on the left says yes, Cancel on the right says no");
        // waiting for a key: the pointer says nothing (the window's own code takes the press)
        m.PickDialog(false, 9);
        m.PickSlot(0, 0, 10);
        r = frame_of(m, 10.1, shot, painter);
        clicks.clear();
        frame_of(m, 10.1, shot, painter, &clicks, centre(r.hits[r.hits.size() / 2]), true, true);
        Check(m.Capturing() && clicks.empty(), "while the menu waits for a key a press on the menu says nothing");
    }

    // ---- the Guide's reader: what the painter tells the model, and what a press on it says ----
    {
        Rig rig;
        rig.guide = made_up;
        guide::SetCurrent(made_up);
        Shot shot{"", 1280, 720};
        float content[3] = {0, 0, 0}, line[3] = {0, 0, 0};
        bool ok = true;
        for (int size = 0; size < 3; size++) {
            app::Get().guide_text_size = uint32_t(size);
            Painter painter;
            Menu m(rig.MakeEnv());
            m.Open(0, Source::Key);
            m.PickPage(kGuidePage, 0);
            m.PickGuidePart(3, 0);
            frame_of(m, 2, shot, painter);
            const GuideLayout* l = painter.GuideReport();
            ok = ok && l && l->part == 3 && l->size == size && l->view > 300 && l->view < 380 && l->blocks.size() == made_up->parts[3].blocks.size() && l->blocks[0] == 0 && l->content > l->view * 0.8f;
            for (size_t i = 1; l && i < l->blocks.size(); i++) ok = ok && l->blocks[i] > l->blocks[i - 1] && l->blocks[i] < l->content;
            if (l) content[size] = l->content, line[size] = l->line;
        }
        Check(ok, "the painter's report of the reader: this part and size, a window of about 350 units, where each of the 5 blocks starts, rising");
        Check(content[0] < content[1] && content[1] < content[2] && line[0] < line[1] && line[1] < line[2], "a bigger text size lays the part out taller: " + std::to_string(int(content[0])) + ", " + std::to_string(int(content[1])) + ", " + std::to_string(int(content[2])));
        app::Get().guide_text_size = 1;

        Painter painter;
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        m.PickPage(kGuidePage, 0);
        m.PickGuidePart(3, 0);
        frame_of(m, 2, shot, painter);  // (the first frame of a part tells the model how tall it is; the MORE marks follow in the next)
        Result r = frame_of(m, 2, shot, painter);
        auto find = [&](Click::Kind kind, int a) -> const Painter::Hit* {
            for (const Painter::Hit& h : r.hits)
                if (h.click.kind == kind && h.click.a == a) return &h;
            return nullptr;
        };
        auto centre = [](const Painter::Hit& h) { return ImVec2((h.a.x + h.b.x) * 0.5f, (h.a.y + h.b.y) * 0.5f); };
        std::vector<Click> clicks;
        const Painter::Hit* part = find(Click::GuidePart, 5);
        if (part) frame_of(m, 2, shot, painter, &clicks, centre(*part), true, true);
        Check(part && clicks.size() == 1 && clicks[0].kind == Click::GuidePart && clicks[0].a == 5, "a press on a part of the side list says: that part");
        // the MORE mark below (this part is taller than its window), and none above at the top
        const Painter::Hit* down = find(Click::GuideScreen, 1);
        clicks.clear();
        if (down) frame_of(m, 2, shot, painter, &clicks, centre(*down), true, true);
        Check(down && !find(Click::GuideScreen, -1) && clicks.size() == 1 && clicks[0].kind == Click::GuideScreen && clicks[0].a == 1, "at the top of a long part the one MORE mark (below) says: a screen down");
        // scrolled to the end: the end line is in the window and there is no more below; a MORE above
        m.GuideScrollBy(1e6f, Source::Pad, 3);
        r = frame_of(m, 4, {"guide-end-of-part", 1280, 720}, painter);
        const Rect foot{137, 535, 614, 32};
        Check(!m.MoreBelow() && m.MoreAbove() && find(Click::GuideScreen, -1) && !find(Click::GuideScreen, 1) && Brightest(r.img, foot) > 0.35f,
              "scrolled to the end of a part: the end of the text is in the window, MORE only above");
        // the NEXT mark under the text (the side list has the same part to press, at the right): in the accent, and a press on it says: the next part
        {
            const Painter::Hit* mark = nullptr;
            for (const Painter::Hit& h : r.hits)
                if (h.click.kind == Click::GuidePart && h.click.a == 4 && h.b.x < 780) mark = &h;
            const GuideReaderView rv = m.GuideReader();
            const Rect strip{137, 566, 614, 24};
            Check(mark && rv.next_part == 4 && Count(r.img, strip, 166 / 255.0f, 239 / 255.0f, 92 / 255.0f, 0.25f) > 20,
                  "at the end of a part the NEXT mark is under the text: a hit for the next part, in the accent colour");
            clicks.clear();
            if (mark) frame_of(m, 4, shot, painter, &clicks, centre(*mark), true, true);
            Check(clicks.size() == 1 && clicks[0].kind == Click::GuidePart && clicks[0].a == 4, "a press on the NEXT mark says: the next part");
        }
        // on the other pages, and in the contents, the painter reports no reader
        m.Press(Button::Remove, Source::Key, 5);
        frame_of(m, 6, shot, painter);
        Check(painter.GuideReport() == nullptr, "in the contents there is no reader to report");
        m.Press(Button::Back, Source::Key, 7);
        m.PickPage(2, 8);
        frame_of(m, 9, shot, painter);
        Check(painter.GuideReport() == nullptr, "on a settings page there is no reader to report");
        // the contents: a click on a row says that row
        m.PickPage(kGuidePage, 10);
        m.Press(Button::Remove, Source::Key, 11);
        r = frame_of(m, 12, shot, painter);
        const Painter::Hit* row = find(Click::Row, 4);
        clicks.clear();
        if (row) frame_of(m, 12, shot, painter, &clicks, centre(*row), true, true);
        Check(row && clicks.size() == 1 && clicks[0].kind == Click::Row && clicks[0].a == 4, "a press on a row of the contents says that row");
        guide::SetCurrent(nullptr);
    }

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
