#pragma once
// The in-game menu's look (the approved mock, ~/Projects/Buffy-steps/menu-look/spec/mock.dc.html): paints a Menu (app/menu_model.h) with ImGui's draw
// lists in a 1280 x 720 design, scaled to fit the window and centred, over a backdrop that fills all of it. It holds no state of the menu's own and
// changes nothing: where the pointer pressed or dragged, it says (Click), and the caller (app/overlay.cpp) gives that to the model.
//
// Everything is shapes, text and (for the game's picture and the achievements') textures: no ImGui window, so the achievement notes, the subtitles
// and the frame rate counter, which are windows, stay in front.
#include <imgui.h>

#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/menu_model.h"

namespace app::menu {

// a texture and the part of it to show (u0, v0, u1, v1, fractions); none: texture is null
struct Picture {
    void* texture = nullptr;
    float u0 = 0, v0 = 0, u1 = 1, v1 = 1;
};

// what a press on the menu means, for the model's mouse entry points
struct Click {
    enum Kind : uint8_t { Row, Slider, Page, Slot, Dialog, Sounds, Scroll, Remove, GuideScreen, GuidePart } kind = Row;
    int a = 0, b = 0;    // Row, Slider: the item (on the Guide's contents, its row); Page: the page's id; Slot, Remove: the row and the slot; Scroll: the rows to move (negative: up);
                         // GuideScreen: a screen up (-1) or down (1) in the reader; GuidePart: the part of the guide
    float fraction = 0;  // Slider: how far along its width
    bool yes = false;    // Dialog: the yes button
};

struct PaintIn {
    const Menu* menu = nullptr;
    double now = 0;                 // the model's clock
    ImDrawList* draw = nullptr;
    ImVec2 pos{0, 0}, size{1280, 720};  // the window: the viewport's top left and size, in the pixels the draw list is in
    float fps = 0;                  // the game's frame rate as it was running before the pause; 0 leaves it out
    Picture disc;                   // the picture beside the title; none: the header has the title alone
    std::function<void*(const std::string& id)> icon;  // an achievement's picture; null for none
    ImVec2 mouse{-1e6f, -1e6f};
    bool mouse_down = false;        // the left button is down
    bool mouse_clicked = false;     // it went down this frame
};

struct GuideCache;  // (menu_paint.cpp)

class Painter {
public:
    // Paints one frame. `out` gets what the pointer did: a press (only while the menu is open and not waiting for a key), and a slider being dragged
    // every frame the button stays down.
    void Paint(const PaintIn& in, std::vector<Click>& out);
    // the menu closed or the pointer's press ended some other way: a drag in progress ends
    void EndDrag() { drag_ = -1; }

    // what a press where would do, from the last Paint (in `draw`'s pixels): for the check
    struct Hit {
        ImVec2 a, b;
        Click click;
        float track_x0 = 0, track_x1 = 0;  // Slider: the bar's ends
    };
    const std::vector<Hit>& Hits() const { return hits_; }

    // What the last Paint of the Guide's reader learned of the part it drew, for the model's scrolling (Menu::SetGuideLayout): null when it drew no reader
    const GuideLayout* GuideReport() const { return report_ok_ ? &report_ : nullptr; }

    // characters the last frames asked the fonts for and they don't have (and the look has no shape for): the check wants none
    static int GlyphMisses();
    // the codepoints drawn as shapes, not from a font (▲ ▼ ✓ ← →)
    static bool IsShapeGlyph(uint32_t cp);

private:
    std::vector<Hit> hits_;
    int drag_ = -1;
    std::shared_ptr<GuideCache> gcache_;  // the reader's text, wrapped: of one part at one text size
    GuideLayout report_;
    bool report_ok_ = false;
};

}  // namespace app::menu
