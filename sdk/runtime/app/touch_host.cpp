// The on-screen touch controls' owner and painter (app/touch_host.h). The lock is here, not in core/touch.h: fingers arrive on the window thread, the pad
// is read by the game's poll thread and the shapes by the renderer's frame, and each call holds it for the moment it takes. The frame draws with it released
// and UiLock held, the window thread's finger calls never take UiLock, so the two locks are never taken the other way round.
#include "app/touch_host.h"

#include <algorithm>
#include <atomic>
#include <cfloat>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <mutex>
#include <vector>

#include <imgui.h>

#include "app/app.h"

namespace touchhost {

namespace {

std::mutex g_lock;
std::atomic<bool> g_active{false};  // Controls::Enabled, for the threads that only ask
bool g_touch_screen = false, g_force = false;

// the game's list (GameInfo::onscreen_controls), made at the first use
touch::Controls& C() {
    static touch::Controls controls = [] {
        touch::Controls c(app::kGame.onscreen_controls);
        c.SetTopClear(app::kGame.onscreen_top_clear);
        return c;
    }();
    return controls;
}

touch::Options Wanted() {
    const app::Settings& s = app::Get();
    touch::Options o;
    o.touch_screen = g_touch_screen;
    o.force = g_force;
    o.off = s.touch_controls == 1;
    o.size = touch::Size(std::min<uint32_t>(s.touch_size, 2));
    o.opacity = float(std::clamp<uint32_t>(s.touch_opacity, 10, 100)) / 100.0f;
    return o;
}

void Apply() {  // g_lock held
    C().SetOptions(Wanted());
    g_active = C().Enabled();
}

}  // namespace

void SetDevice(bool touch_screen, bool force) {
    std::lock_guard lock(g_lock);
    g_touch_screen = touch_screen;
    g_force = force;
    Apply();
}

void SetScreen(float width, float height) {
    std::lock_guard lock(g_lock);
    C().SetScreen(width, height);
    g_active = C().Enabled();
}

void Finger(int64_t id, touch::Phase phase, float x, float y) {
    if (!Active()) return;
    std::lock_guard lock(g_lock);
    C().Finger(id, phase, x, y);
}

void PadUsed() {
    std::lock_guard lock(g_lock);
    C().PadUsed();
}

void ReleaseAll() {
    std::lock_guard lock(g_lock);
    C().ReleaseAll();
}

void SetMenuOpen(bool open) {
    std::lock_guard lock(g_lock);
    C().SetMenuOpen(open);
}

bool TakeMenuRequest() {
    std::lock_guard lock(g_lock);
    return C().TakeMenuRequest();
}

void Sync() {
    std::lock_guard lock(g_lock);
    Apply();
}

// without ImGui (the picture from the CPU, or Vulkan that did not start) there is nothing to draw them with and no menu to open: not active, and it
// follows if the UI comes up after SetDevice
bool Active() { return g_active.load() && app::g_ui_ready.load(); }

bool Possible() {
#ifdef __ANDROID__
    return true;
#else
    static const bool forced = [] {
        const char* f = std::getenv("XBE_TOUCH_FORCE");
        return f && f[0] == '1';
    }();
    return forced;
#endif
}

bool Unavailable(const cfg::Desc& d) { return std::strcmp(d.section, "touch") == 0 && !Possible(); }

namespace {
// A thumb's push as the game should read it: a little jitter under the thumb is nothing, and a game that says what its own dead zone is
// (GameInfo::stick_deadzone) gets a push that is just past it from the first, rising to its full reading at full travel, as input.cpp does
// for the controller's sticks when [input] stick_deadzone is set. Otherwise the push is as it is.
void Stick(int16_t tx, int16_t ty, int16_t& x, int16_t& y) {
    const float fx = tx / 32767.0f, fy = ty / 32767.0f, mag = std::sqrt(fx * fx + fy * fy);
    if (mag < 0.04f) {
        x = y = 0;
        return;
    }
    float k = 1.0f;
    if (const float own = app::kGame.stick_deadzone, full = app::kGame.stick_full; own > 0 && full > own)
        k = (own + std::min(1.0f, mag) * (full - own)) / mag;
    x = int16_t(std::clamp(int(std::lround(fx * k * 32767)), -32767, 32767));
    y = int16_t(std::clamp(int(std::lround(fy * k * 32767)), -32767, 32767));
}
}  // namespace

void Merge(int port, input::Pad& p) {
    if (port != 0 || !Active()) return;
    p.connected = true;  // the game sees a controller on player 1's port, so the touch controls work without one plugged in
    if (app::OverlayOpen()) return;
    input::Pad t;
    {
        std::lock_guard lock(g_lock);
        t = C().Pad();
    }
    p.buttons = uint16_t(p.buttons | t.buttons);
    for (int i = 0; i < 8; i++) p.analog[i] = std::max(p.analog[i], t.analog[i]);
    // a stick the thumb holds is the stick; the controller's own is read when it is not
    if (t.lx || t.ly) Stick(t.lx, t.ly, p.lx, p.ly);
    if (t.rx || t.ry) Stick(t.rx, t.ry, p.rx, p.ry);
}

namespace {

ImU32 Col(int r, int g, int b, float a) { return IM_COL32(r, g, b, int(std::clamp(a, 0.0f, 1.0f) * 255.0f + 0.5f)); }

void Label(ImDrawList* dl, float cx, float cy, float size, const char* text, ImU32 col) {
    const ImVec2 t = ImGui::GetFont()->CalcTextSizeA(size, FLT_MAX, 0.0f, text);
    dl->AddText(nullptr, size, ImVec2(cx - t.x / 2, cy - t.y / 2), col, text);
}

void DrawShape(ImDrawList* dl, const touch::Shape& s, bool held, float kx, float ky) {
    const float x = s.x * kx, y = s.y * ky, w = s.w * kx, h = s.h * ky;
    const float cx = x + w / 2, cy = y + h / 2, r = std::min(w, h) / 2;
    const float a = s.alpha;
    // what is held is lit: more solid and lighter
    const float fill_a = held ? std::min(1.0f, a + 0.3f) : a * 0.8f;
    const int lift = held ? 70 : 0;
    const ImU32 line = Col(255, 255, 255, a), ink = Col(255, 255, 255, std::min(1.0f, a + 0.2f));
    const float thick = std::max(1.5f, r * 0.07f);
    switch (s.kind) {
        case touch::Shape::kStickBase:
            dl->AddCircleFilled(ImVec2(cx, cy), r, Col(255, 255, 255, a * 0.25f), 48);
            dl->AddCircle(ImVec2(cx, cy), r, line, 48, thick);
            return;
        case touch::Shape::kStickKnob:
            dl->AddCircleFilled(ImVec2(cx, cy), r, Col(255, 255, 255, std::min(1.0f, a + 0.15f)), 32);
            return;
        case touch::Shape::kMenu: {
            dl->AddCircleFilled(ImVec2(cx, cy), r, Col(30, 30, 30, fill_a), 32);
            dl->AddCircle(ImVec2(cx, cy), r, line, 32, thick);
            for (int i = -1; i <= 1; i++) dl->AddRectFilled(ImVec2(cx - r * 0.5f, cy + i * r * 0.36f - r * 0.07f), ImVec2(cx + r * 0.5f, cy + i * r * 0.36f + r * 0.07f), ink);
            return;
        }
        case touch::Shape::kButton: break;
    }
    int cr = 30, cg = 30, cb = 30;
    const char* label = nullptr;
    bool round = false;
    switch (s.control) {
        case touch::kA: cr = 60, cg = 170, cb = 60, label = "A", round = true; break;
        case touch::kB: cr = 200, cg = 50, cb = 50, label = "B", round = true; break;
        case touch::kX: cr = 50, cg = 100, cb = 210, label = "X", round = true; break;
        case touch::kY: cr = 220, cg = 175, cb = 40, label = "Y", round = true; break;
        case touch::kBlack: label = "BLACK"; break;
        case touch::kWhite: label = "WHITE"; break;
        case touch::kLeftTrigger: label = "LT"; break;
        case touch::kRightTrigger: label = "RT"; break;
        case touch::kStart: label = "START"; break;
        case touch::kBack: label = "BACK"; break;
        default: break;  // the D-pad's arrows
    }
    const ImU32 fill = Col(std::min(255, cr + lift), std::min(255, cg + lift), std::min(255, cb + lift), fill_a);
    if (round) {
        dl->AddCircleFilled(ImVec2(cx, cy), r, fill, 40);
        dl->AddCircle(ImVec2(cx, cy), r, line, 40, thick);
    } else {
        dl->AddRectFilled(ImVec2(x, y), ImVec2(x + w, y + h), fill, std::min(w, h) * 0.3f);
        dl->AddRect(ImVec2(x, y), ImVec2(x + w, y + h), line, std::min(w, h) * 0.3f, 0, thick);
    }
    if (label) {
        // longer words in the small buttons need a smaller size
        const float size = round ? r * 1.0f : std::min(h * 0.5f, w / (0.62f * float(std::strlen(label))));
        Label(dl, cx, cy, size, label, ink);
        return;
    }
    // the D-pad: an arrow in the direction
    float dx = 0, dy = 0;
    switch (s.control) {
        case touch::kDpadUp: dy = -1; break;
        case touch::kDpadDown: dy = 1; break;
        case touch::kDpadLeft: dx = -1; break;
        case touch::kDpadRight: dx = 1; break;
        default: return;
    }
    const float t = r * 0.5f;
    const ImVec2 tip(cx + dx * t, cy + dy * t), a1(cx - dx * t - dy * t, cy - dy * t + dx * t), a2(cx - dx * t + dy * t, cy - dy * t - dx * t);
    dl->AddTriangleFilled(tip, a1, a2, ink);
}

}  // namespace

void Draw() {
    if (!Active()) return;
    std::vector<touch::Shape> shapes;
    std::vector<bool> held;
    float width = 0, height = 0;
    {
        std::lock_guard lock(g_lock);
        touch::Controls& c = C();
        shapes = c.Shapes();
        for (const touch::Shape& s : shapes) held.push_back(s.kind == touch::Shape::kButton && c.Held(s.control));
        width = c.Width();
        height = c.Height();
    }
    if (shapes.empty() || width <= 0 || height <= 0) return;
    // the shapes are in window pixels; the frame's own size is what the renderer draws in
    const float kx = ImGui::GetIO().DisplaySize.x / width, ky = ImGui::GetIO().DisplaySize.y / height;
    ImDrawList* dl = ImGui::GetForegroundDrawList();
    for (size_t i = 0; i < shapes.size(); i++) DrawShape(dl, shapes[i], held[i], kx, ky);
}

}  // namespace touchhost
