#pragma once
// The in-game menu's state and rules, with no drawing in it: the pages and their rows (from the settings list, as the menu shows it
// on this platform), which row has the focus and the window of rows showing, a value changed with the arrows, the keyboard keys
// screen (a row for each action, its keys and a slot for one more, waiting for a key, binding, taking a key away, putting them all back),
// the quit and reset questions, the Guide page (the reader, the contents, your place and the text size: the part is read from core/guide.h),
// which button hints to show (what the player last used), the open and close transition, and which sound each event calls for. A painter (app/overlay.cpp) turns buttons and keys into events and paints what is asked of it; the
// model never reads a clock, a window or a setting by itself: time comes in with each event, the rest through Env.
//
// Not here: reading the controller and the window's messages, the keys held down since the menu opened (the painter's masks), the
// pointer, saving the settings (the model says when: Result::save), and drawing.
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include "app/app.h"
#include "audio/menu_cue.h"
#include "core/guide.h"
#include "core/key_edit.h"

namespace app::menu {

constexpr int kVisibleRows = 9;            // rows showing at once, on a page and in the key list
constexpr double kCaptureSeconds = 5;      // a wait for a key ends after this long
constexpr double kNoteSeconds = 6;         // a note stays this long
constexpr double kTransitionSeconds = 0.15;  // fully closed to fully open (Q377)
constexpr double kBindGuardSeconds = 0.4;  // a click this soon after a key was bound is the one that bound it
constexpr int kGuidePage = 4;              // the Guide page's id (0 picture, 1 controls, 2 game, 3 achievements)
constexpr int kGuideRows = 7;              // rows of the guide's contents showing at once
constexpr int kGuideLines = 3;             // lines a press of up or down scrolls the reader
constexpr double kGuideEaseSeconds = 0.06; // a scroll of the reader settles this fast (the time constant of its ease)

// the sound an event calls for. Adjust: value 0..1 is where the slider or choice now stands.
struct Sound {
    audio::MenuCue cue = audio::MenuCue::None;
    float value = 0;
};

// where an input came from: the hints and the key names follow the last of these (Q378)
enum class Source : uint8_t { Pad, Key, Mouse };

// The buttons the menu knows, whatever pressed them: Accept is Enter, Space or A; Back is Esc, Backspace or B; Remove is X or Delete;
// Quit is Y; PagePrev and PageNext are Q and E, Page Up and Down, LB and RB; Menu is F10 or Start. ScreenPrev and ScreenNext (LT and RT, and Space
// when the Guide's reader is up: Menu::SpaceButton) scroll the reader a screen; nothing else uses them.
enum class Button : uint8_t { Up, Down, Left, Right, Accept, Back, Remove, Quit, PagePrev, PageNext, Menu, ScreenPrev, ScreenNext };

// What an event did, besides the sound.
struct Result {
    Sound sound;
    bool consumed = false;  // KeyDown: the press was the menu's (only while it waits for a key)
    bool opened = false;    // the menu opened (the painter masks what is held, and the game stands still)
    bool closed = false;    // the menu closed (the painter masks what is held and the game goes on)
    bool quit_game = false; // the quit question was answered yes: the painter saves if `save`, and ends the program. The menu stays up.
    bool save = false;      // settings changed since the last save: the painter saves them now (the menu closed, or the game quits)
};

// a row of the Achievements page, as the painter's achievements code gives it
struct AchRow {
    std::string title, desc;
    bool earned = false;
    std::string when;  // when it was earned, as the list shows it
    std::string id;    // the achievement's id: its picture is <id>.png
    uint32_t points = 0;  // what it is worth (0: the game gives none)
    uint64_t count = 0;   // the counter towards it as it stands, and what it counts to (0: none); shown capped at the target, and only until it is earned
    uint32_t target = 0;
};

// a button row: it runs something when chosen and changes no setting. `after` is the "section.key" of the (listed) setting it sits right under, on that
// setting's page; with no such setting on the menu there is no row. run's answer is a line for the menu's note, empty for none; bad marks it as a
// refusal. Not in the settings file, --describe-settings or any launcher: it is the menu's alone.
struct ActionResult {
    std::string note;
    bool bad = false;
};
struct ActionRow {
    std::string after, label, help;
    std::function<ActionResult()> run;
};

// Everything the model needs from outside. Left null, a function does nothing (and a list is empty).
struct Env {
    bool windows = false;  // which platform's menu: kLiveWindows or kLiveMac, and which hotkeys the key list refuses
    std::function<std::vector<cfg::Desc>()> settings;      // SettingsList()
    std::function<bool()> keyboard_on;                      // [keyboard] enabled: the key list is there only then
    std::function<bool()> sounds_on;                        // [audio] menu_sounds; asked after a change, so turning it off is silent
    std::function<std::vector<AchRow>()> achievements;      // the Achievements page (none: no page)
    std::string achievements_credit;                        // GameInfo::achievements_credit: under the description on that page
    std::function<keys::Map()> keys_now;                    // keys::Current
    std::function<std::string(uint32_t)> default_keys;      // DefaultKeys: an action's keys as the settings file has them by default
    std::function<void(const keys::Map&, const keys::Outcome&)> keys_apply;  // make these the keys (keys::Apply with the touched actions) and log
    std::function<void(const cfg::Desc&)> setting_changed;  // the menu changed this setting (the value is already set)
    std::vector<ActionRow> actions;                         // button rows (none: none)
    std::function<std::shared_ptr<const guide::Doc>()> guide;  // the game's guide (null for none: the menu has no Guide page)
    std::function<std::string()> guide_place;               // the text of the place file (guide::FormatPlace), empty for none
    std::function<void(const std::string&)> guide_place_save;  // write it: the place changed (a part, the menu closing, another page)
};

enum class RowKind : uint8_t { Bool, Slider, Choice, Link, Achievement, Action };
enum class Dialog : uint8_t { None, Quit, Reset };

// one row as the painter shows it, made from the settings' values as they are now
struct Row {
    RowKind kind = RowKind::Bool;
    std::string label, help;
    std::string value;    // "ON" / "OFF", the number with its unit ("50%"), the choice's name, an achievement's date
    bool on = false;      // Bool
    float fraction = 0;   // Slider: where the value is in its range; Choice: its place in the offered choices (0 to 1)
    int choice = 0, choices = 0;    // Choice: the current one (-1 for none of them) and how many are offered
    bool can_prev = false, can_next = false;  // Choice: the arrows to draw
    bool earned = false;            // Achievement
    std::string id;                 // Achievement: its id (for its picture)
    uint32_t points = 0;            // Achievement
    std::string progress;           // Achievement: "82 / 100" for one with a counter, not yet earned; else empty
    const cfg::Desc* desc = nullptr;  // the setting (valid until the next Refresh)
};

struct KeyRowView {
    std::string label;
    std::vector<std::string> keys;  // the names of the action's keys; the slot after them adds one
    bool reset = false;             // the last row: "Reset keys to defaults" (one slot)
};

// the waiting for a key
struct CaptureView {
    bool on = false;
    int row = 0, slot = 0;  // slot is keys.size() for the + slot
    int seconds_left = 0;   // as the label shows it: 5, 4, ... 1
};

struct Hint {
    std::string glyph, text;  // ("A", "Select"), ("Esc", "Back to the game")
};

// the side panel: the focused row's name and help, and the two lines around it
struct Panel {
    std::string label, help, kicker, foot;
    std::string foot_next;  // a second, accent line under the foot (the Guide's "NEXT  ▶  name"); empty for none
};

// What the painter learned of the part it drew, in the design's units, for the scrolling the model does. It is of one part at one text size; the model
// ignores one of any other (the frame before a part or the size changed).
struct GuideLayout {
    int part = -1;
    int size = -1;                // the text size it was made at (Menu::GuideTextSize)
    float content = 0;            // the height of everything that scrolls
    float view = 0;               // the height of the window it scrolls in
    float line = 0;               // one line of the text
    std::vector<float> blocks;    // where each block of the part starts
};

// the reader's two lines above the text, the mark under it, and what is drawn from the part itself
struct GuideReaderView {
    std::string crumb;     // "LEVEL  ›  PART"
    std::string part_of;   // "PART 2 OF 5"
    // The mark under the text once its end is reached (and the painter has said how tall it is): "NEXT  ▶  name  →" with next_part the part
    // a click goes to, or "END OF THE GUIDE" with next_part -1 at the last part. Empty before then (the painter shows MORE).
    std::string next;
    int next_part = -1;
    const guide::Part* part = nullptr;
};
// a row of the contents
struct GuideRowView {
    std::string label;
    int level = 0;        // the heading's depth: 1 to 3; 0 for the text before the first heading
    bool here = false;    // the part being read starts here
};
// the right panel
struct GuidePartRow {
    std::string label;
    int part = 0;
    bool current = false;
};
struct GuideSideView {
    std::string kicker, title, foot;
    std::string foot_next;                // "NEXT  ▶  name" under the foot while reading, not at the last part or in the contents
    const guide::Block* facts = nullptr;  // the ##'s facts box
    std::vector<GuidePartRow> parts;      // the parts of the section
};

struct PageView {
    int id = 0;               // 0 picture, 1 controls, 2 game, 3 achievements, 4 guide
    const char* name = "";    // "PICTURE"
};

class Menu {
public:
    explicit Menu(Env env) : env_(std::move(env)) {}

    // ---- lifecycle ----
    // Opens: rebuilds the pages from the settings, keeps the page and row from last time. `how` is what pressed the opening button.
    Result Open(double now, Source how);
    Result Close(double now);                       // closes from outside (the painter's own triggers); with the sound
    Result Toggle(double now, Source how) { return open_ ? Close(now) : Open(now, how); }
    bool IsOpen() const { return open_; }
    // The transition clock: 0 shut, 1 fully open, moving at 1 / kTransitionSeconds. A change of direction (F10 during the transition) turns
    // at once from where it is. Visible: the menu is open or still fading out.
    float Transition(double now) const;
    bool Visible(double now) const { return open_ || Transition(now) > 0; }

    // ---- input ----
    Result Press(Button b, Source s, double now);
    // A key or mouse button went down (vk as keys::kKeys has it; 256 for one the game has no code for). Consumed only while waiting.
    Result KeyDown(uint32_t vk, bool repeat, double now);
    Result Tick(double now);                        // the wait for a key running out
    void PointerMoved() { source_ = Source::Mouse; }  // the hints become key names
    // the mouse
    Result PickRow(int item, double now);           // a click: focus it, or activate it when it has the focus (a slider only takes the focus)
    Result DragSlider(int item, float fraction, double now);  // 0..1 along the slider's width; focuses it
    Result PickPage(int page_id, double now);       // a tab
    Result PickSlot(int row, int slot, double now); // a click on a key (or +) of the key list, or the reset row
    Result PickDialog(bool yes, double now);
    Result PickGuidePart(int part, double now);     // a click on a part of the right panel's list: reads it (from the contents too)
    // The wheel, and the MORE marks: the window of rows moves by `rows` (negative: up), on the list or the key list, as far as there are rows; the focus follows
    // when it is left outside, to the nearest row showing, so it stays in sight. Nothing at either end (and nothing sounding), while waiting for a key, or with a
    // question up.
    Result Scroll(int rows, double now);
    // The × of a key on the key list: that key (row, slot) is taken away, as Remove does for the focused one (the focus goes to it first).
    Result RemoveSlot(int row, int slot, double now);
    // The "menu sounds" button of the hint row: the setting [audio] menu_sounds, as the Game page's switch has it (the button is there only when
    // the list has the setting). Turning it off is silent.
    bool HasSoundsSwitch() const;
    bool SoundsOn() const;
    Result ToggleSounds(double now);

    // ---- the Guide page ----
    // The page is there when the game has a guide (Env::guide). Its reader scrolls in the design's units; how tall the text is, is for the painter to
    // say (SetGuideLayout, after each frame it draws the page), and until it has, a scroll does nothing. The place (a part and the block at the top) is
    // read when the guide is first seen, and written (Env::guide_place_save) when the part changes, the page is left, or the menu closes.
    bool HasGuide() const { return guide_ != nullptr; }
    const guide::Doc* GuideDoc() const { return guide_.get(); }
    bool GuideReading() const;     // the reader is showing (the Guide page, not its contents, no question up): Space is a screen of scrolling here
    bool GuideContents() const { return page_ == kGuidePage && gcontents_; }
    Button SpaceButton(bool shift) const;  // what the Space key is: Accept, but ScreenNext (ScreenPrev with Shift) in the reader
    int GuidePart() const { return gpart_; }
    int GuideTextSize() const;     // 0 small, 1 medium, 2 large ([menu] guide_text_size)
    float GuideScroll(double now) const;   // where the text is drawn
    int GuideTopBlock() const;     // the block at the top, as the place keeps it
    void SetGuideLayout(const GuideLayout& layout, double now);
    // the right stick and the wheel: a smooth scroll by `px`, no sound (the keys and the shoulder triggers go through Press)
    Result GuideScrollBy(float px, Source s, double now);
    GuideReaderView GuideReader() const;
    GuideSideView GuideSide() const;
    std::string GuideCredit() const;
    int GuideRowCount() const;
    GuideRowView GuideRowAt(int row) const;
    int GuideFocus() const { return gfocus_; }       // the contents' row with the focus
    int GuideRowScroll() const { return gcscroll_; }

    // Rebuild the rows from the settings now (the painter may do this each frame; Open and every change do it).
    void Refresh();

    // ---- what to paint ----
    const std::vector<PageView>& Pages() const { return pages_; }
    int PageId() const { return page_; }
    int ItemCount() const;
    Row ItemRow(int item) const;
    int Focus() const { return focus_; }
    int Scroll() const { return scroll_; }
    bool MoreAbove() const;
    bool MoreBelow() const;

    bool KeysScreen() const { return keys_screen_; }
    int KeyRowCount() const { return int(keys::kCount) + 1; }
    KeyRowView KeyRowAt(int row) const;
    int KeyFocusRow() const { return krow_; }
    int KeyFocusSlot() const { return kslot_; }
    int KeyScroll() const { return kscroll_; }
    CaptureView Capture(double now) const;
    bool Capturing() const { return cap_.on; }

    Dialog CurrentDialog() const { return dialog_; }
    int DialogSelection() const { return dialog_sel_; }  // 0 the yes button (Quit, Reset), 1 the other: it starts there

    std::string Note(double now) const;             // the line about what moved or why a key was refused; empty when none (or past kNoteSeconds)
    bool NoteBad() const { return note_bad_; }
    std::vector<Hint> Hints() const;                // the button hints for the state, by the last input
    Panel Info() const;
    Source LastSource() const { return source_; }
    bool Dirty() const { return dirty_; }           // a setting or key changed since the last save

private:
    struct Item {
        RowKind kind;
        size_t desc = 0;   // index in list_ (Bool, Slider, Choice)
        size_t ach = 0;    // index in ach_ (Achievement)
        size_t act = 0;    // index in env_.actions (Action)
    };
    struct Cap {
        bool on = false;
        uint32_t action = 0;
        int slot = 0;
        double since = 0;
    };

    Sound S(audio::MenuCue cue, float value = 0) const;
    Result R(audio::MenuCue cue, float value = 0) const { Result r; r.sound = S(cue, value); return r; }
    void SetNote(const std::string& text, bool bad, double now);
    void ClearNote();
    const std::vector<Item>& Items() const { return items_[page_]; }
    void ClampFocus();
    void ScrollTo(int& scroll, int index) const;
    void StopCapture() { cap_.on = false; }
    Result FinishClose(double now);
    Result MoveFocus(int to);
    bool TakeDirty() { bool d = dirty_; dirty_ = false; return d; }
    int Slots(int row) const;
    Result Change(int dir);
    Result Activate(double now);
    Result SetFraction(int item, float f);
    Result GoPage(int delta);
    Result GoPageId(int id);
    Result KeysPress(Button b, double now);
    Result KeyRow(int to);
    Result KeySlot(int to);
    Result KeyActivate(double now);
    Result KeyRemove(double now);
    Result StartCapture(int row, int slot, double now);
    Result AnswerDialog(bool yes, double now);
    Result ListPress(Button b, double now);
    Result GuidePress(Button b, double now);
    Result GuideContentsPress(Button b, double now);
    Result GuideScrollTo(float target, double now, bool sound);
    void GuideMoveTo(float target, double now);
    float GuideMax() const;
    float GuideLine() const;
    Result GoPart(int to, audio::MenuCue cue);
    Result GuideOpenContents();
    Result GuideOpenEntry(double now);
    Result GuidePick(int row, double now);
    int GuideEntryOfPart() const;
    void SyncGuide();
    void SavePlace();
    void SetBool(const cfg::Desc& d, bool v);
    void NotifyChanged(const cfg::Desc& d);
    int ChoiceIndex(const cfg::Desc& d) const;
    void SetChoice(const cfg::Desc& d, int i);

    Env env_;
    std::vector<cfg::Desc> list_;
    std::vector<AchRow> ach_;
    std::vector<Item> items_[5];
    std::vector<PageView> pages_;
    bool open_ = false;
    int page_ = 0, focus_ = 0, scroll_ = 0;
    bool keys_screen_ = false;
    int krow_ = 0, kslot_ = 0, kscroll_ = 0;
    Cap cap_;
    Dialog dialog_ = Dialog::None;
    int dialog_sel_ = 1;
    std::string note_;
    bool note_bad_ = false;
    double note_until_ = 0;
    double last_bind_ = -1e9;
    Source source_ = Source::Key;
    bool dirty_ = false;
    // the Guide page: the guide, the part being read and its scroll (where it is going, where it was and since when: eased between), what the painter
    // has said of the part's height, the block to scroll to once it says (a restored place, a text size changed), the place as last written
    std::shared_ptr<const guide::Doc> guide_;
    int gpart_ = 0;
    bool gcontents_ = false;
    int gfocus_ = 0, gcscroll_ = 0;
    float gtarget_ = 0, gfrom_ = 0;
    double gfrom_at_ = 0;
    GuideLayout glay_;
    bool glay_ok_ = false;
    int gpend_ = -1, gtop_ = 0;
    std::string gsaved_;
    // the transition: where it was when the direction last changed, and when
    float from_ = 0;
    double from_at_ = 0;
};

// A slider's step with the arrows. Without cfg::Desc::step it follows the range (Float ranges are in hundredths): up to 50 wide 1, to 100
// 5, to 200 10, wider 25.
int64_t SliderStep(int64_t min, int64_t max);
// the step of this setting's slider: its own (cfg::Desc::step) or the range's
int64_t SliderStep(const cfg::Desc& d);

// the actions' names as the menu shows them: the game's own for the buttons it names
void ActionLabels(const char* out[keys::kCount]);

// A held direction becoming repeated presses: one at once, then after kRepeatDelay one every kRepeatRate (as ImGui's navigation did).
// The painter keeps one for each of up, down, left and right and calls Update with the button's state each frame it has one.
class HoldRepeat {
public:
    static constexpr double kRepeatDelay = 0.275, kRepeatRate = 0.05;
    // true when a press is due now
    bool Update(bool held, double now);

private:
    bool held_ = false;
    double next_ = 0;
};

}  // namespace app::menu
