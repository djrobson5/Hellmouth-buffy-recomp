#pragma once
// On-screen touch controls: where the buttons are, which finger holds what, and the pad the fingers make. Only rules, over plain numbers:
// no SDL, no drawing and no window (the host feeds the fingers and draws the shapes), so that they can be checked anywhere.
//
// Every position is in one unit, window pixels with y down: the screen's size (SetScreen), each finger and each Shape. A Controls is not
// locked: whoever shares one between threads (app/touch_host.cpp) holds a lock around every call.
#include <cstdint>
#include <vector>

#include "core/input.h"

namespace touch {

// what a game lists in GameInfo::onscreen_controls. The two sticks are floating (a touch puts the stick's centre under the thumb) and have no Shape
// until one is held; the rest are drawn as buttons, in the console controller's names
enum Control : uint8_t {
    kLeftStick, kRightStick, kA, kB, kX, kY, kBlack, kWhite, kLeftTrigger, kRightTrigger,
    kStart, kBack, kDpadUp, kDpadDown, kDpadLeft, kDpadRight, kControlCount
};

enum class Size : uint8_t { Small, Medium, Large };
enum class Phase : uint8_t { Down, Move, Up };

struct Options {
    bool touch_screen = false;  // the device has a touch screen
    bool force = false;         // shown without one (a test on a Mac: the mouse is a finger)
    bool off = false;           // [touch] controls = off
    Size size = Size::Medium;
    float opacity = 0.5f;       // 0 to 1: how solid every shape is drawn at most
};

// what is drawn now: the box each shape fills. A button, the menu button and a stick's base and knob are round or rounded as the painter
// sees fit; `control` names the button (or the stick), `alpha` is the opacity setting
struct Shape {
    enum Kind : uint8_t { kButton, kMenu, kStickBase, kStickKnob };
    Kind kind;
    Control control;
    float x, y, w, h;
    float alpha;
};

class Controls {
public:
    // the game's on-screen controls; empty: the full pad
    explicit Controls(std::vector<Control> list);

    void SetScreen(float width, float height);  // the window in pixels
    void SetOptions(const Options& o);
    void SetTopClear(float fraction);  // the top of the screen the game's HUD needs (GameInfo::onscreen_top_clear): the top row starts below it
    void Finger(int64_t id, Phase phase, float x, float y);
    void PadUsed();             // a real controller was used (a button, or a stick past its dead zone): they hide until the screen is touched
    void SetMenuOpen(bool open);  // the in-game menu is up: nothing is drawn or sent, whatever the fingers do
    void ReleaseAll() { fingers_.clear(); }  // every finger lets go (the window lost the focus, the app went to the background)
    bool Enabled() const;       // not off, and a touch screen (or forced): fingers count, and the touch pad belongs to player 1
    bool Shown() const;
    bool TakeMenuRequest();     // the menu button was tapped since the last call
    input::Pad Pad() const;     // what the fingers give player 1's pad
    bool Held(Control c) const;  // a button is held now (the painter lights it)
    std::vector<Shape> Shapes() const;  // what is drawn now (none while hidden)
    float Width() const { return width_; }
    float Height() const { return height_; }

private:
    struct Item {
        Shape::Kind kind;
        Control control;
        float x, y, w, h;
    };
    struct Finger_ {
        enum Role : uint8_t { kMenuButton, kButtonRole, kLeft, kRight, kWake };
        int64_t id;
        Role role;
        Control control;      // the button held (kButtonRole), or kControlCount for none
        float cx, cy;         // a stick: where it landed (kWake: the touch that brought the controls back, which does nothing)
        float x, y;           // where the finger is
    };

    void Layout();
    bool Listed(Control c) const { return listed_[c]; }
    int HitItem(float x, float y) const;  // the nearest item whose box (a little larger) holds the point, -1 for none
    float StickRadius() const;

    bool listed_[kControlCount] = {};
    Options options_;
    float width_ = 0, height_ = 0;
    float top_clear_ = 0;  // a fraction of the height
    bool hidden_ = false, menu_open_ = false, menu_request_ = false;
    std::vector<Item> items_;
    std::vector<Finger_> fingers_;
};

}  // namespace touch
