// Acceptance tests for the on-screen touch controls (T142, design ~/Projects/Buffy-steps/touch/design.md, Q449-Q454).
// They are the contract of sdk/runtime/core/touch.h, which does not exist yet:
//
//   namespace touch {
//   enum Control : uint8_t { kLeftStick, kRightStick, kA, kB, kX, kY, kBlack, kWhite, kLeftTrigger, kRightTrigger,
//                            kStart, kBack, kDpadUp, kDpadDown, kDpadLeft, kDpadRight, kControlCount };
//   enum class Size : uint8_t { Small, Medium, Large };
//   enum class Phase : uint8_t { Down, Move, Up };
//   struct Options { bool touch_screen = false; bool force = false; bool off = false; Size size = Size::Medium; float opacity = 0.5f; };
//   struct Shape { enum Kind : uint8_t { kButton, kMenu, kStickBase, kStickKnob }; Kind kind; Control control; float x, y, w, h; float alpha; };
//   class Controls {
//   public:
//       explicit Controls(std::vector<Control> list);  // the game's on-screen controls; empty: the full pad
//       void SetScreen(float width, float height);      // the window in pixels
//       void SetOptions(const Options& o);
//       void Finger(int64_t id, Phase phase, float x, float y);  // window pixels, y down
//       void PadUsed();                                  // a real controller was used (a button, or a stick past its dead zone)
//       void SetMenuOpen(bool open);
//       bool Shown() const;
//       bool TakeMenuRequest();                          // the menu button was tapped since the last call
//       input::Pad Pad() const;                          // what the fingers give player 1's pad
//       std::vector<Shape> Shapes() const;               // what is drawn now (none while hidden)
//   };
//   }
//
// Expected pad values come from the console's controller report, not from this code: XINPUT_GAMEPAD's digital bits D-pad up 0x1,
// down 0x2, left 0x4, right 0x8, Start 0x10, Back 0x20; its eight analog buttons A, B, X, Y, Black, White, left trigger, right
// trigger, 0 to 255; sticks -32768 to 32767 with up and right positive.
#include <cmath>
#include <cstdio>
#include <string>
#include <vector>

#include "core/input.h"
#include "core/touch.h"

using namespace touch;

static int g_fail = 0;
static void Check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) g_fail++;
}

constexpr float W = 2424, H = 1080;  // a Pixel 9a held sideways

// Hellmouth's list (Q450)
const std::vector<Control> kBuffy = {kLeftStick, kRightStick, kA, kB, kX, kY, kBlack, kWhite, kLeftTrigger, kRightTrigger, kStart, kBack};

Controls Phone(const std::vector<Control>& list, Size size = Size::Medium, float opacity = 0.5f) {
    Controls c(list);
    c.SetScreen(W, H);
    Options o;
    o.touch_screen = true;
    o.size = size;
    o.opacity = opacity;
    c.SetOptions(o);
    return c;
}

bool Inside(const Shape& s, float x, float y, float margin = 0) {
    return x >= s.x - margin && x <= s.x + s.w + margin && y >= s.y - margin && y <= s.y + s.h + margin;
}

// a point in [x0, x1) of the screen's width, in its lower 70%, at least `margin` from every drawn shape
bool FreePoint(const Controls& c, float x0, float x1, float& px, float& py) {
    const float margin = 0.05f * H;
    for (float y = 0.3f * H; y < 0.95f * H; y += 0.02f * H)
        for (float x = x0 * W; x < x1 * W; x += 0.02f * H) {
            bool clear = true;
            for (const Shape& s : c.Shapes())
                if (Inside(s, x, y, margin)) clear = false;
            if (clear) {
                px = x;
                py = y;
                return true;
            }
        }
    return false;
}

// what a single button sets in the pad: its digital bit or its analog slot
bool OnlyThisButton(const input::Pad& p, Control ctl) {
    uint16_t bit = 0;
    int slot = -1;
    switch (ctl) {
        case kA: slot = 0; break;
        case kB: slot = 1; break;
        case kX: slot = 2; break;
        case kY: slot = 3; break;
        case kBlack: slot = 4; break;
        case kWhite: slot = 5; break;
        case kLeftTrigger: slot = 6; break;
        case kRightTrigger: slot = 7; break;
        case kDpadUp: bit = 0x1; break;
        case kDpadDown: bit = 0x2; break;
        case kDpadLeft: bit = 0x4; break;
        case kDpadRight: bit = 0x8; break;
        case kStart: bit = 0x10; break;
        case kBack: bit = 0x20; break;
        default: return false;
    }
    if (p.buttons != bit) return false;
    for (int i = 0; i < 8; i++)
        if (p.analog[i] != (i == slot ? 255 : 0)) return false;
    return p.lx == 0 && p.ly == 0 && p.rx == 0 && p.ry == 0;
}

bool Idle(const input::Pad& p) {
    if (p.buttons) return false;
    for (int i = 0; i < 8; i++)
        if (p.analog[i]) return false;
    return p.lx == 0 && p.ly == 0 && p.rx == 0 && p.ry == 0;
}

int CountButtons(const std::vector<Shape>& shapes, Control ctl) {
    int n = 0;
    for (const Shape& s : shapes)
        if (s.kind == Shape::kButton && s.control == ctl) n++;
    return n;
}

const Shape* Find(const std::vector<Shape>& shapes, Shape::Kind kind, Control ctl = kA) {
    for (const Shape& s : shapes)
        if (s.kind == kind && (kind != Shape::kButton || s.control == ctl)) return &s;
    return nullptr;
}

// 1. Every button the game lists is drawn once, and pressing where it is drawn holds exactly that pad button until the finger lifts.
void TestButtons(const std::vector<Control>& list, const char* name) {
    Controls c = Phone(list);
    const std::vector<Shape> shapes = c.Shapes();
    std::vector<Control> every = list;
    if (every.empty())
        for (int ctl = 0; ctl < kControlCount; ctl++) every.push_back(Control(ctl));
    for (Control ctl : every) {
        if (ctl == kLeftStick || ctl == kRightStick) continue;
        const Shape* s = Find(shapes, Shape::kButton, ctl);
        Check(CountButtons(shapes, ctl) == 1, std::string(name) + ": control " + std::to_string(ctl) + " is drawn once");
        if (!s) continue;
        c.Finger(1, Phase::Down, s->x + s->w / 2, s->y + s->h / 2);
        Check(OnlyThisButton(c.Pad(), ctl), std::string(name) + ": pressing control " + std::to_string(ctl) + " holds that button alone");
        c.Finger(1, Phase::Up, s->x + s->w / 2, s->y + s->h / 2);
        Check(Idle(c.Pad()), std::string(name) + ": lifting the finger lets control " + std::to_string(ctl) + " go");
    }
}

// 2. Only the listed buttons are drawn (plus the menu button); an empty list is the full pad.
void TestLists() {
    {
        const std::vector<Shape> shapes = Phone(kBuffy).Shapes();
        int dpad = 0;
        for (Control d : {kDpadUp, kDpadDown, kDpadLeft, kDpadRight}) dpad += CountButtons(shapes, d);
        Check(dpad == 0, "Hellmouth's list: no D-pad drawn");
        int menus = 0;
        for (const Shape& s : shapes) menus += s.kind == Shape::kMenu;
        Check(menus == 1, "one menu button");
    }
    {
        const std::vector<Shape> shapes = Phone({}).Shapes();
        bool all = true;
        for (int ctl = kA; ctl < kControlCount; ctl++) all = all && CountButtons(shapes, Control(ctl)) == 1;
        Check(all, "an empty list draws the full pad: every button and the D-pad");
    }
}

// 3. Floating left stick: the centre is where the thumb lands; right and up on screen are + on the stick; it is analog; letting go centres it.
void TestStick(bool left) {
    Controls c = Phone(kBuffy);
    float x, y;
    const bool found = left ? FreePoint(c, 0.02f, 0.4f, x, y) : FreePoint(c, 0.6f, 0.98f, x, y);
    const char* side = left ? "left stick" : "right stick";
    Check(found, std::string(side) + ": a free place to put a thumb");
    if (!found) return;
    auto sx = [&](const input::Pad& p) { return left ? p.lx : p.rx; };
    auto sy = [&](const input::Pad& p) { return left ? p.ly : p.ry; };
    c.Finger(7, Phase::Down, x, y);
    Check(sx(c.Pad()) == 0 && sy(c.Pad()) == 0, std::string(side) + ": centred under the thumb as it lands");
    // drag right in steps: never falling, some value in between, full by 30% of the screen's height
    int prev = 0;
    bool rising = true, between = false;
    for (float d = 0.01f * H; d <= 0.3f * H; d += 0.01f * H) {
        c.Finger(7, Phase::Move, x + d, y);
        const int v = sx(c.Pad());
        rising = rising && v >= prev;
        between = between || (v > 1000 && v < 31000);
        prev = v;
    }
    Check(rising && between && prev >= 30000, std::string(side) + ": dragging right moves it right, smoothly, to full");
    Check(std::abs(sy(c.Pad())) < 2000, std::string(side) + ": a drag to the right leaves it level");
    c.Finger(7, Phase::Move, x, y - 0.3f * H);  // up on screen
    Check(sy(c.Pad()) >= 30000 && std::abs(sx(c.Pad())) < 2000, std::string(side) + ": dragging up on the screen is up on the stick");
    c.Finger(7, Phase::Up, x, y - 0.3f * H);
    Check(Idle(c.Pad()), std::string(side) + ": letting go centres it");
}

// 4. A game that lists no right stick gets nothing from a drag on the right.
void TestNoRightStick() {
    Controls c = Phone({kLeftStick, kA, kB, kStart});
    float x, y;
    if (!FreePoint(c, 0.6f, 0.98f, x, y)) {
        Check(false, "no right stick: a free place on the right");
        return;
    }
    c.Finger(3, Phase::Down, x, y);
    c.Finger(3, Phase::Move, x + 0.3f * H, y - 0.3f * H);
    Check(Idle(c.Pad()), "no right stick listed: a drag on the right does nothing");
}

// 5. Several fingers at once: the stick held while A is tapped.
void TestMultiTouch() {
    Controls c = Phone(kBuffy);
    float x, y;
    const std::vector<Shape> shapes = c.Shapes();  // kept: Find points into it
    const Shape* a = Find(shapes, Shape::kButton, kA);
    if (!FreePoint(c, 0.02f, 0.4f, x, y) || !a) {
        Check(false, "multi-touch: a stick place and an A button");
        return;
    }
    c.Finger(10, Phase::Down, x, y);
    c.Finger(10, Phase::Move, x + 0.3f * H, y);
    c.Finger(11, Phase::Down, a->x + a->w / 2, a->y + a->h / 2);
    Check(c.Pad().lx >= 30000 && c.Pad().analog[0] == 255, "multi-touch: stick and A together");
    c.Finger(11, Phase::Up, a->x + a->w / 2, a->y + a->h / 2);
    Check(c.Pad().lx >= 30000 && c.Pad().analog[0] == 0, "multi-touch: A lets go, the stick stays");
}

// 6. When they are shown (Q451, Q452).
void TestShown() {
    {
        Controls c = Phone(kBuffy);
        Check(c.Shown() && !c.Shapes().empty(), "a touch screen with no controller used: shown");
        c.PadUsed();
        Check(!c.Shown() && c.Shapes().empty(), "a real controller used: hidden");
        float x = 0.2f * W, y = 0.6f * H;
        c.Finger(1, Phase::Down, x, y);
        c.Finger(1, Phase::Up, x, y);
        Check(c.Shown(), "a touch brings them back");
    }
    {
        Controls c(kBuffy);
        c.SetScreen(W, H);
        c.SetOptions(Options{});  // a Mac or a PC: no touch screen
        c.Finger(1, Phase::Down, 0.2f * W, 0.6f * H);
        c.Finger(1, Phase::Move, 0.2f * W + 0.3f * H, 0.6f * H);
        Check(!c.Shown() && c.Shapes().empty() && Idle(c.Pad()), "no touch screen: never shown, fingers (the mouse) do nothing");
        Options o;
        o.force = true;
        c.SetOptions(o);
        Check(c.Shown() && !c.Shapes().empty(), "no touch screen, forced for a test: shown");
    }
    {
        Controls c(kBuffy);
        c.SetScreen(W, H);
        Options o;
        o.touch_screen = true;
        o.off = true;
        c.SetOptions(o);
        c.Finger(1, Phase::Down, 0.2f * W, 0.6f * H);
        c.Finger(1, Phase::Move, 0.2f * W + 0.3f * H, 0.6f * H);
        Check(!c.Shown() && c.Shapes().empty() && Idle(c.Pad()), "set to Off: never shown, fingers do nothing");
    }
}

// 7. The menu button (Q454): a tap asks for the menu once; while the menu is open nothing is drawn or sent.
void TestMenu() {
    Controls c = Phone(kBuffy);
    const std::vector<Shape> shapes = c.Shapes();  // kept: Find points into it
    const Shape* m = Find(shapes, Shape::kMenu);
    if (!m) {
        Check(false, "menu: a menu button");
        return;
    }
    const float mx = m->x + m->w / 2, my = m->y + m->h / 2;
    Check(my < 0.25f * H, "menu: the button sits at the top");
    c.Finger(4, Phase::Down, mx, my);
    c.Finger(4, Phase::Up, mx, my);
    Check(Idle(c.Pad()), "menu: its tap reaches no pad button");
    Check(c.TakeMenuRequest() && !c.TakeMenuRequest(), "menu: one tap, one request");
    c.SetMenuOpen(true);
    float x, y;
    const bool free = FreePoint(Phone(kBuffy), 0.02f, 0.4f, x, y);
    c.Finger(5, Phase::Down, free ? x : 0.2f * W, free ? y : 0.6f * H);
    c.Finger(5, Phase::Move, (free ? x : 0.2f * W) + 0.3f * H, free ? y : 0.6f * H);
    Check(!c.Shown() && c.Shapes().empty() && Idle(c.Pad()), "menu open: nothing drawn, nothing sent");
    c.Finger(5, Phase::Up, 0, 0);
    c.SetMenuOpen(false);
    Check(c.Shown(), "menu closed: shown again");
}

// 8. Layout on several screens and sizes: on the screen, no two buttons overlap, Large > Medium > Small, opacity is the setting's.
void TestLayout() {
    const float screens[][2] = {{2424, 1080}, {2400, 1080}, {1920, 1080}, {1280, 720}, {2048, 1536}, {2560, 1600}};
    for (const auto& sc : screens) {
        float area[3] = {};
        for (int z = 0; z < 3; z++) {
            Controls c({});
            c.SetScreen(sc[0], sc[1]);
            Options o;
            o.touch_screen = true;
            o.size = Size(z);
            c.SetOptions(o);
            const std::vector<Shape> shapes = c.Shapes();
            bool on = true, apart = true;
            for (size_t i = 0; i < shapes.size(); i++) {
                const Shape& s = shapes[i];
                on = on && s.x >= 0 && s.y >= 0 && s.x + s.w <= sc[0] && s.y + s.h <= sc[1] && s.w > 0 && s.h > 0;
                if (s.kind == Shape::kButton) area[z] += s.w * s.h;
                for (size_t j = i + 1; j < shapes.size(); j++) {
                    const Shape& t = shapes[j];
                    if ((s.kind != Shape::kButton && s.kind != Shape::kMenu) || (t.kind != Shape::kButton && t.kind != Shape::kMenu)) continue;
                    const bool overlap = s.x < t.x + t.w && t.x < s.x + s.w && s.y < t.y + t.h && t.y < s.y + s.h;
                    apart = apart && !overlap;
                }
            }
            const std::string where = std::to_string(int(sc[0])) + "x" + std::to_string(int(sc[1])) + " size " + std::to_string(z);
            Check(on, where + ": every shape on the screen");
            Check(apart, where + ": no two buttons overlap");
        }
        Check(area[2] > area[1] && area[1] > area[0], std::to_string(int(sc[0])) + "x" + std::to_string(int(sc[1])) + ": Large > Medium > Small");
    }
    float lo = 1, hi = 0;
    for (const Shape& s : Phone(kBuffy, Size::Medium, 0.3f).Shapes()) lo = std::min(lo, s.alpha), hi = std::max(hi, s.alpha);
    float lo2 = 1;
    for (const Shape& s : Phone(kBuffy, Size::Medium, 0.8f).Shapes()) lo2 = std::min(lo2, s.alpha);
    Check(hi <= 0.3f + 1e-4f && lo2 > hi, "opacity: shapes are no more opaque than the setting, and follow it");
}

int main() {
    TestButtons(kBuffy, "Hellmouth's list");
    TestButtons({}, "full pad");
    TestLists();
    TestStick(true);
    TestStick(false);
    TestNoRightStick();
    TestMultiTouch();
    TestShown();
    TestMenu();
    TestLayout();
    std::printf("%s\n", g_fail ? "touch acceptance: some checks did not pass" : "touch acceptance: all passed");
    return g_fail ? 1 : 0;
}
