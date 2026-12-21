// On-screen touch controls' rules: the layout, which finger holds what, the pad the fingers make (core/touch.h)
#include "core/touch.h"

#include <algorithm>
#include <cmath>

namespace touch {

namespace {
constexpr float kSizeScale[3] = {0.8f, 1.0f, 1.25f};
constexpr float kStickReach = 0.10f;  // a floating stick reads full this far (of the screen's height, at Medium) from where the thumb landed
}  // namespace

Controls::Controls(std::vector<Control> list) {
    for (Control c : list)
        if (c < kControlCount) listed_[c] = true;
    if (list.empty())
        for (bool& l : listed_) l = true;
}

void Controls::SetTopClear(float fraction) {
    const float f = std::clamp(fraction, 0.0f, 0.3f);
    if (f == top_clear_) return;
    top_clear_ = f;
    ReleaseAll();
    Layout();
}

void Controls::SetScreen(float width, float height) {
    if (width == width_ && height == height_) return;
    width_ = width;
    height_ = height;
    ReleaseAll();
    Layout();
}

void Controls::SetOptions(const Options& o) {
    const bool changed = o.size != options_.size;
    options_ = o;
    options_.opacity = std::clamp(o.opacity, 0.0f, 1.0f);
    if (changed) {
        ReleaseAll();
        Layout();
    }
    if (!Enabled()) ReleaseAll();
}

bool Controls::Enabled() const { return !options_.off && (options_.touch_screen || options_.force) && width_ > 0 && height_ > 0; }

bool Controls::Shown() const { return Enabled() && !hidden_ && !menu_open_; }

void Controls::PadUsed() {
    if (!Enabled()) return;
    hidden_ = true;
    ReleaseAll();
}

void Controls::SetMenuOpen(bool open) {
    if (open == menu_open_) return;
    menu_open_ = open;
    menu_request_ = false;
    ReleaseAll();  // nothing is held across the menu, in or out
}

bool Controls::TakeMenuRequest() {
    const bool r = menu_request_;
    menu_request_ = false;
    return r;
}

// The layout, from the screen's height and width: a button's diameter is a share of the height (of the width on a narrow screen), the size
// setting scales it. Sticks have no place: they float.
//   top left: the menu button, then LT and White   top right: Black and RT   bottom right: A B X Y as a diamond   bottom left: the D-pad
//   bottom middle: Back and Start
// The margins keep the buttons off the screen's edges, where Android's own gestures are.
void Controls::Layout() {
    items_.clear();
    if (width_ <= 0 || height_ <= 0) return;
    const float W = width_, H = height_;
    const float d = std::min(0.115f * H, 0.07f * W) * kSizeScale[int(options_.size)];  // a round button's diameter
    const float mx = 0.065f * H, my = 0.05f * H;                                        // from the screen's sides, top and bottom
    const float top = std::max(my, top_clear_ * H);                                     // the top row: below the game's HUD
    const float g = 0.15f * d;
    const float c = 1.1f * d;  // centre to centre in the diamond and the cross
    auto add = [&](Control ctl, float x, float y, float w, float h) {
        if (Listed(ctl)) items_.push_back({Shape::kButton, ctl, x, y, w, h});
    };
    items_.push_back({Shape::kMenu, kControlCount, mx, top, 0.7f * d, 0.7f * d});
    const float lt_x = mx + 0.7f * d + g;
    add(kLeftTrigger, lt_x, top, 1.5f * d, 0.8f * d);
    add(kWhite, lt_x + 1.5f * d + g, top, 1.1f * d, 0.8f * d);
    const float rt_x = W - mx - 1.5f * d;
    add(kRightTrigger, rt_x, top, 1.5f * d, 0.8f * d);
    add(kBlack, rt_x - g - 1.1f * d, top, 1.1f * d, 0.8f * d);
    {
        const float cx = W - mx - 1.6f * d, cy = H - my - 1.6f * d;
        add(kA, cx - d / 2, cy + c - d / 2, d, d);
        add(kB, cx + c - d / 2, cy - d / 2, d, d);
        add(kX, cx - c - d / 2, cy - d / 2, d, d);
        add(kY, cx - d / 2, cy - c - d / 2, d, d);
    }
    {
        const float cx = mx + 1.6f * d, cy = H - my - 1.6f * d;
        add(kDpadUp, cx - d / 2, cy - c - d / 2, d, d);
        add(kDpadDown, cx - d / 2, cy + c - d / 2, d, d);
        add(kDpadLeft, cx - c - d / 2, cy - d / 2, d, d);
        add(kDpadRight, cx + c - d / 2, cy - d / 2, d, d);
    }
    const float sw = 1.2f * d, sh = 0.5f * d, sy = H - my - sh, gap = 0.3f * d;
    add(kBack, W / 2 - gap / 2 - sw, sy, sw, sh);
    add(kStart, W / 2 + gap / 2, sy, sw, sh);
}

float Controls::StickRadius() const { return kStickReach * height_ * kSizeScale[int(options_.size)]; }

// the nearest item (by its centre) whose box, made a little larger so that a thumb need not be exact, holds the point
int Controls::HitItem(float x, float y) const {
    const float slop = 0.012f * height_;
    int best = -1;
    float best_d = 0;
    for (size_t i = 0; i < items_.size(); i++) {
        const Item& it = items_[i];
        if (x < it.x - slop || x > it.x + it.w + slop || y < it.y - slop || y > it.y + it.h + slop) continue;
        const float dx = x - (it.x + it.w / 2), dy = y - (it.y + it.h / 2);
        const float dist = dx * dx + dy * dy;
        if (best < 0 || dist < best_d) {
            best = int(i);
            best_d = dist;
        }
    }
    return best;
}

void Controls::Finger(int64_t id, Phase phase, float x, float y) {
    if (!Enabled()) return;
    auto known = std::find_if(fingers_.begin(), fingers_.end(), [&](const Finger_& f) { return f.id == id; });
    if (phase == Phase::Down) {
        if (menu_open_) return;  // the menu's taps are the menu's: they neither press nor bring the controls back
        if (known != fingers_.end()) phase = Phase::Move;
    }
    if (phase == Phase::Down && hidden_) {
        // the touch that brings them back only shows them: it presses nothing, asks for no menu, and its moves do nothing either
        hidden_ = false;
        fingers_.push_back({id, Finger_::kWake, kControlCount, x, y, x, y});
        return;
    }
    if (phase == Phase::Down) {
        Finger_ f{id, Finger_::kLeft, kControlCount, x, y, x, y};
        const int hit = HitItem(x, y);
        if (hit >= 0) {
            f.role = items_[size_t(hit)].kind == Shape::kMenu ? Finger_::kMenuButton : Finger_::kButtonRole;
            f.control = items_[size_t(hit)].control;
        } else {
            // a floating stick, for the half of the screen the touch is in; one finger a stick
            const bool left = x < width_ / 2;
            const Control stick = left ? kLeftStick : kRightStick;
            f.role = left ? Finger_::kLeft : Finger_::kRight;
            if (!Listed(stick)) return;
            for (const Finger_& o : fingers_)
                if (o.role == f.role) return;
        }
        fingers_.push_back(f);
        return;
    }
    if (known == fingers_.end()) return;
    known->x = x;
    known->y = y;
    if (phase == Phase::Move) {
        if (known->role == Finger_::kButtonRole) {
            // the thumb rolling from one button to the next
            const int hit = HitItem(x, y);
            known->control = hit >= 0 && items_[size_t(hit)].kind == Shape::kButton ? items_[size_t(hit)].control : kControlCount;
        }
        return;
    }
    if (known->role == Finger_::kMenuButton) {
        const int hit = HitItem(x, y);
        if (hit >= 0 && items_[size_t(hit)].kind == Shape::kMenu) menu_request_ = true;
    }
    fingers_.erase(known);
}

bool Controls::Held(Control c) const {
    if (!Shown()) return false;
    for (const Finger_& f : fingers_)
        if (f.role == Finger_::kButtonRole && f.control == c) return true;
    return false;
}

input::Pad Controls::Pad() const {
    input::Pad p;
    if (!Shown()) return p;
    const float reach = StickRadius();
    for (const Finger_& f : fingers_) {
        if (f.role == Finger_::kButtonRole) {
            switch (f.control) {
                case kA: case kB: case kX: case kY: case kBlack: case kWhite: case kLeftTrigger: case kRightTrigger:
                    p.analog[f.control - kA] = 255;
                    break;
                case kStart: p.buttons |= 0x10; break;
                case kBack: p.buttons |= 0x20; break;
                case kDpadUp: p.buttons |= 0x1; break;
                case kDpadDown: p.buttons |= 0x2; break;
                case kDpadLeft: p.buttons |= 0x4; break;
                case kDpadRight: p.buttons |= 0x8; break;
                default: break;
            }
            continue;
        }
        if (f.role != Finger_::kLeft && f.role != Finger_::kRight) continue;
        // how far the thumb is from where it landed, a circle's worth at most; up on the screen is up on the stick
        float dx = (f.x - f.cx) / reach, dy = (f.cy - f.y) / reach;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len > 1) dx /= len, dy /= len;
        const int16_t sx = int16_t(std::lround(dx * 32767)), sy = int16_t(std::lround(dy * 32767));
        if (f.role == Finger_::kLeft) p.lx = sx, p.ly = sy;
        else p.rx = sx, p.ry = sy;
    }
    return p;
}

std::vector<Shape> Controls::Shapes() const {
    std::vector<Shape> out;
    if (!Shown()) return out;
    const float a = options_.opacity;
    for (const Item& it : items_) out.push_back({it.kind, it.control, it.x, it.y, it.w, it.h, a});
    // a held stick: its base where the thumb landed (kept on the screen), the knob where the thumb is, no further than the stick reads full
    const float reach = StickRadius();
    for (const Finger_& f : fingers_) {
        if (f.role != Finger_::kLeft && f.role != Finger_::kRight) continue;
        const Control ctl = f.role == Finger_::kLeft ? kLeftStick : kRightStick;
        const float r = std::min({reach * 1.25f, width_ / 2, height_ / 2});
        const float bx = std::clamp(f.cx - r, 0.0f, width_ - 2 * r), by = std::clamp(f.cy - r, 0.0f, height_ - 2 * r);
        out.push_back({Shape::kStickBase, ctl, bx, by, 2 * r, 2 * r, a});
        float dx = f.x - f.cx, dy = f.y - f.cy;
        const float len = std::sqrt(dx * dx + dy * dy);
        if (len > reach) dx *= reach / len, dy *= reach / len;
        const float k = 0.5f * r;  // the knob's radius
        const float kx = std::clamp(bx + r + dx - k, 0.0f, width_ - 2 * k), ky = std::clamp(by + r + dy - k, 0.0f, height_ - 2 * k);
        out.push_back({Shape::kStickKnob, ctl, kx, ky, 2 * k, 2 * k, a});
    }
    return out;
}

}  // namespace touch
