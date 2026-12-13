// The in-game menu's model (runtime/app/menu_model.h), run on this machine with no window, game, ImGui or settings file: scripted buttons,
// keys and times over the settings list of the fixture game (tools/checks/fixture/game_info.cpp) and over made up lists for the kinds of setting it has none of.
// It checks the pages and their rows on both platforms, the focus and the window of nine rows at both ends, a value changed with the arrows
// (switches, whole and fractional sliders, choices of each kind, a value the build does not offer), the page change round the pages that
// there are, the keyboard keys screen (waiting for a key and its five seconds, binding, moving a key from another action, the refused hotkeys,
// taking a key away, putting them all back), the two questions, the hints that follow the last input, the open and close transition, the
// sound each event calls for, and the held direction's repeat. tools/checks/check_menu_model.sh builds and runs it.
#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <set>
#include <string>
#include <vector>

#include "app/achievement_notes.h"
#include "app/menu_model.h"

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
using audio::MenuCue;

int g_fail = 0, g_pass = 0;
void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    (ok ? g_pass : g_fail)++;
}
void Check(bool ok, const std::string& what) { Check(ok, what.c_str()); }

std::string Key(const cfg::Desc& d) { return std::string(d.section) + "." + d.key; }

uint8_t Vk(const char* name) {
    for (const keys::Key& k : keys::kKeys)
        if (keys::SameName(k.name, name)) return k.vk;
    std::printf("FAIL  no key named %s\n", name);
    g_fail++;
    return 0;
}

// the cues the events returned, to see that each of the twelve is called for by something
std::set<MenuCue> g_seen;
MenuCue Cue(const Result& r) {
    g_seen.insert(r.sound.cue);
    return r.sound.cue;
}

// what the menu needs from the outside, over the fixture game's list or a made up one
struct Rig {
    bool windows = false;
    bool keyboard = true, sounds = true;
    bool achievements = true;
    bool progress = false;  // counters on the achievements
    bool sounds_from_setting = false;  // sounds_on reads [audio] menu_sounds, as the painter's does
    std::vector<cfg::Desc> made_up;  // when not empty, the settings list
    keys::Map map;
    std::vector<std::string> changed;     // the settings the menu said it changed
    std::vector<uint32_t> touched;        // the actions each key change touched
    std::vector<std::string> unlisted;    // (never filled: a place for a check to look)
    std::vector<ActionRow> actions;       // button rows

    Rig() { Defaults(); }
    void Defaults() {
        std::string t[keys::kCount];
        for (uint32_t a = 0; a < keys::kCount; a++) t[a] = keys::kDefaults[a];
        map = keys::ParseMap(t);
    }
    Env MakeEnv() {
        Env e;
        e.windows = windows;
        e.settings = [this] { return made_up.empty() ? app::SettingsList() : made_up; };
        e.keyboard_on = [this] { return keyboard; };
        e.sounds_on = [this] { return sounds_from_setting ? app::Get().menu_sounds : sounds; };
        e.achievements = [this] {
            std::vector<AchRow> v;
            if (achievements) {
                v.push_back({"First", "Do the first thing.", true, "2026-12-01", "first", 10, progress ? 100u : 0u, progress ? 100u : 0u});
                v.push_back({"Second", "Do the second thing.", false, "", "second", 25, progress ? 82u : 0u, progress ? 100u : 0u});
                v.push_back({"Third", "Do the third thing.", false, "", "third", 0, progress ? 250u : 0u, progress ? 100u : 0u});
                if (progress) v.push_back({"Fourth", "Do the fourth thing.", false, "", "fourth", 5, 0, 5});
            }
            return v;
        };
        e.keys_now = [this] { return map; };
        e.default_keys = [](uint32_t a) { return std::string(keys::kDefaults[a]); };
        e.keys_apply = [this](const keys::Map& m, const keys::Outcome& o) {
            map = m;
            touched.push_back(o.touched);
        };
        e.setting_changed = [this](const cfg::Desc& d) { changed.push_back(Key(d)); };
        e.actions = actions;
        return e;
    }
};

// the settings of a page as the menu shows them, by the settings list: what the check expects the model to build from
std::vector<std::string> Expected(bool windows, int page, bool keyboard) {
    std::vector<std::string> out;
    for (const cfg::Desc& d : app::SettingsList()) {
        if (!app::IsLiveOn(windows, d) || d.type == cfg::Type::String || app::PageOf(d) != page) continue;
        out.push_back(Key(d));
        if (page == 1 && keyboard && Key(d) == "keyboard.player") out.push_back("<keys>");
    }
    return out;
}

std::vector<std::string> Shown(const Menu& m) {
    std::vector<std::string> out;
    for (int i = 0; i < m.ItemCount(); i++) {
        const Row r = m.ItemRow(i);
        out.push_back(r.kind == RowKind::Link ? "<keys>" : r.desc ? Key(*r.desc) : "<" + r.label + ">");
    }
    return out;
}

int IndexOf(const Menu& m, const char* key) {
    for (int i = 0; i < m.ItemCount(); i++) {
        const Row r = m.ItemRow(i);
        if (r.desc && Key(*r.desc) == key) return i;
    }
    return -1;
}
int LinkIndex(const Menu& m) {
    for (int i = 0; i < m.ItemCount(); i++)
        if (m.ItemRow(i).kind == RowKind::Link) return i;
    return -1;
}

// go to a page by its id with the page buttons
void ToPage(Menu& m, int id, double t) {
    for (int i = 0; i < 6 && m.PageId() != id; i++) m.Press(Button::PageNext, Source::Key, t);
}
void FocusOn(Menu& m, int item, double t) {
    while (m.Focus() < item) m.Press(Button::Down, Source::Key, t);
    while (m.Focus() > item) m.Press(Button::Up, Source::Key, t);
}
void ToKeysScreen(Menu& m, double t) {
    ToPage(m, 1, t);
    FocusOn(m, LinkIndex(m), t);
    m.Press(Button::Accept, Source::Key, t);
}

bool SameFloat(float a, float b) { return std::fabs(a - b) < 1e-4f; }

// a made up list with one setting of each kind of storage, under names the menu's lists have
std::vector<cfg::Desc> MadeUp(app::Settings& s, bool& flag_choice, uint32_t& word, uint32_t& number, uint32_t& unoffered, std::string& text, uint32_t& whole,
                              float& real) {
    (void)s;
    using cfg::Type;
    std::vector<cfg::Desc> l;
    cfg::Desc d{"display", "show_fps", Type::Choice, "Flag choice", "Stored as a bool.", &flag_choice};
    d.choices = {"off", "on"};
    d.labels = {"Off", "On"};
    l.push_back(d);
    cfg::Desc w{"graphics", "colour_look", Type::Choice, "Word choice", "The place in the list is stored.", nullptr, &word};
    w.choices = {"original", "film", "vivid", "dark"};
    w.labels = {"Original", "Film", "Vivid", "Dark fantasy"};
    l.push_back(w);
    cfg::Desc n{"display", "render_percent", Type::Choice, "Number choice", "The number is stored.", nullptr, &number};
    n.choices = {"50", "75", "100", "150"};
    l.push_back(n);
    cfg::Desc u{"graphics", "anisotropic_filtering", Type::Choice, "Offered two of four", "Only the first two are offered.", nullptr, &unoffered};
    u.choices = {"auto", "stereo", "5.1", "headphones"};
    u.labels = {"Auto", "Stereo", "5.1 surround", "Spatial headphones"};
    u.offered = 2;
    l.push_back(u);
    cfg::Desc t{"graphics", "smaa", Type::Choice, "Text choice", "The word is stored.", nullptr, nullptr, &text};
    t.choices = {"a", "b", "c"};
    l.push_back(t);
    l.push_back({"graphics", "sharpening", Type::Int, "Whole slider", "0 to 100.", nullptr, &whole, nullptr, 0, 100});
    cfg::Desc f{"graphics", "lod_bias", Type::Float, "Real slider", "-1 to 1.", nullptr, nullptr, nullptr, -100, 100};
    f.real = &real;
    l.push_back(f);
    return l;
}

}  // namespace

int main() {
    // ---- the pages, from the settings list ----
    for (bool windows : {false, true}) {
        Rig rig;
        rig.windows = windows;
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        const std::string p = windows ? "windows: " : "mac: ";
        Check(m.Pages().size() == 4 && std::string(m.Pages()[0].name) == "PICTURE" && std::string(m.Pages()[1].name) == "CONTROLS" &&
                  std::string(m.Pages()[2].name) == "GAME" && std::string(m.Pages()[3].name) == "ACHIEVEMENTS",
              p + "four pages: picture, controls, game, achievements");
        for (int page = 0; page < 3; page++) {
            ToPage(m, page, 0);
            const std::vector<std::string> want = Expected(windows, page, true), got = Shown(m);
            std::string line;
            for (const std::string& k : got) line += (line.empty() ? "" : " ") + k;
            Check(got == want && !got.empty(), p + "page " + std::to_string(page) + " lists the settings of the platform's menu, " + std::to_string(got.size()) + " rows");
            if (got != want) std::printf("     got: %s\n", line.c_str());
        }
        ToPage(m, 1, 0);
        const int link = LinkIndex(m), player = IndexOf(m, "keyboard.player");
        Check(link >= 0 && player >= 0 && link == player + 1, p + "the key list's door is the row under Keyboard player");
        ToPage(m, 3, 0);
        Check(m.ItemCount() == 3 && m.ItemRow(0).label == "First" && m.ItemRow(0).earned && m.ItemRow(1).label == "Second" && !m.ItemRow(1).earned,
              p + "the achievements page has a row for each, earned or not");
        Check(m.Info().kicker == "1 OF 3 EARNED" && m.Info().foot.find("2026-12-01") != std::string::npos, p + "the panel says 1 OF 3 EARNED and when");
        m.Press(Button::Down, Source::Key, 0);
        Check(m.Info().foot == "NOT EARNED YET  \xC2\xB7  25 POINTS" && m.Info().help == "Do the second thing.", p + "a row not earned says so, with its description and what it is worth");
        Check(m.ItemRow(1).id == "second" && m.ItemRow(1).points == 25 && m.ItemRow(0).points == 10, p + "an achievement's row has its id (for its picture) and its points");
        m.Press(Button::Down, Source::Key, 0);
        Check(m.Info().foot == "NOT EARNED YET", p + "an achievement worth nothing says no points");
        m.Press(Button::Up, Source::Key, 0);
        m.Press(Button::Up, Source::Key, 0);
        Check(m.Info().foot.find("EARNED  \xC2\xB7  10 POINTS  \xC2\xB7  2026-12-01") == 0, p + "an earned row says so, its points and when");
    }
    {
        Rig rig;
        rig.keyboard = false;
        rig.achievements = false;
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        Check(m.Pages().size() == 3, "keyboard off and no achievements: three pages, none for the achievements");
        ToPage(m, 1, 0);
        Check(LinkIndex(m) < 0 && Shown(m) == Expected(false, 1, false), "keyboard off: no door to the key list");
        for (int i = 0; i < 3; i++) m.Press(Button::PageNext, Source::Key, 0);
        Check(m.PageId() == 1, "three steps round three pages come back to the page they began on");
    }
    {
        Rig rig;
        rig.made_up = {};
        Menu m(rig.MakeEnv());
        rig.keyboard = true;
        m.Open(0, Source::Key);
        ToPage(m, 1, 0);
        FocusOn(m, IndexOf(m, "keyboard.enabled"), 0);
        const int before = m.ItemCount();
        const Result r = m.Press(Button::Accept, Source::Key, 0);  // the keyboard switch
        Check(Cue(r) == MenuCue::Off && !m.ItemRow(m.Focus()).on, "the keyboard switch goes off");
        rig.keyboard = false;                                       // (the setting is behind the hook here)
        m.Refresh();
        Check(m.ItemCount() == before - 1 && LinkIndex(m) < 0, "a refresh with the keyboard off takes the key list's door away");
        rig.keyboard = true;
        m.Press(Button::Accept, Source::Key, 0);
    }

    // ---- focus and the window of nine rows ----
    {
        Rig rig;
        Menu m(rig.MakeEnv());
        const Result open = m.Open(1, Source::Pad);
        Check(open.opened && Cue(open) == MenuCue::Open && m.IsOpen() && m.Focus() == 0 && m.Scroll() == 0, "open: the Open sound, the first row, the top of the list");
        Check(Cue(m.Press(Button::Up, Source::Pad, 1)) == MenuCue::Edge && m.Focus() == 0, "up at the first row is refused with the end sound");
        const int n = m.ItemCount();
        Check(n > kVisibleRows, "the picture page has more rows than fit");
        bool moves = true;
        for (int i = 1; i <= kVisibleRows - 1; i++) moves = moves && Cue(m.Press(Button::Down, Source::Pad, 1)) == MenuCue::Move && m.Focus() == i && m.Scroll() == 0;
        Check(moves && !m.MoreAbove() && m.MoreBelow(), "down to the ninth row: the window has not moved, there is more below");
        m.Press(Button::Down, Source::Pad, 1);
        Check(m.Focus() == kVisibleRows && m.Scroll() == 1 && m.MoreAbove(), "down past the ninth row: the window moves one");
        while (m.Focus() < n - 1) m.Press(Button::Down, Source::Pad, 1);
        Check(m.Focus() == n - 1 && m.Scroll() == n - kVisibleRows && !m.MoreBelow(), "the last row: the window ends on it");
        Check(Cue(m.Press(Button::Down, Source::Pad, 1)) == MenuCue::Edge && m.Focus() == n - 1, "down at the last row is refused");
        m.Press(Button::Up, Source::Pad, 1);
        Check(m.Scroll() == n - kVisibleRows && m.Focus() == n - 2, "up from the last row: the window stays where it is while the row is in it");
        while (m.Focus() > 0) m.Press(Button::Up, Source::Pad, 1);
        Check(m.Scroll() == 0 && !m.MoreAbove(), "back at the top: the window is at the top");
        // the page change resets it
        FocusOn(m, 12, 1);
        m.Press(Button::PageNext, Source::Pad, 1);
        Check(m.PageId() == 1 && m.Focus() == 0 && m.Scroll() == 0, "another page starts at its first row");
        const Panel pp = m.Info();
        Check(pp.kicker == "CONTROLS  \xC2\xB7  1 OF " + std::to_string(m.ItemCount()), "the panel's kicker counts the rows of the page");
    }

    // ---- value changes ----
    {
        Rig rig;
        Menu m(rig.MakeEnv());
        app::Settings& s = app::Get();
        m.Open(0, Source::Key);
        // a switch
        FocusOn(m, IndexOf(m, "display.show_fps"), 0);
        s.show_fps = false;
        Result r = m.Press(Button::Right, Source::Key, 0);
        Check(Cue(r) == MenuCue::On && s.show_fps && rig.changed.size() == 1 && rig.changed[0] == "display.show_fps" && m.Dirty(),
              "a switch: right turns it on, with the on sound; the setting and the change hook agree; the menu is dirty");
        r = m.Press(Button::Left, Source::Key, 0);
        Check(Cue(r) == MenuCue::Off && !s.show_fps && m.ItemRow(m.Focus()).value == "OFF", "a switch: left turns it off, with the off sound");
        r = m.Press(Button::Accept, Source::Key, 0);
        Check(Cue(r) == MenuCue::On && s.show_fps && m.ItemRow(m.Focus()).value == "ON", "a switch: accept toggles it");
        // a whole slider: Sharpening 0 to 100
        s.sharpening = 0;
        FocusOn(m, IndexOf(m, "graphics.sharpening"), 0);
        r = m.Press(Button::Left, Source::Key, 0);
        Check(Cue(r) == MenuCue::Edge && s.sharpening == 0, "a slider at its low end: left is refused, nothing changes");
        r = m.Press(Button::Right, Source::Key, 0);
        Check(Cue(r) == MenuCue::Adjust && s.sharpening == 5 && SameFloat(r.sound.value, 0.05f) && m.ItemRow(m.Focus()).value == "5%",
              "a slider: right steps by 5 over a range of 100 (shown with its unit, 5%), the sound's pitch value is where it stands (0.05)");
        for (int i = 0; i < 40; i++) m.Press(Button::Right, Source::Key, 0);
        Check(s.sharpening == 100 && SameFloat(m.ItemRow(m.Focus()).fraction, 1.0f), "a slider runs to its high end and stops there");
        r = m.Press(Button::Right, Source::Key, 0);
        Check(Cue(r) == MenuCue::Edge && s.sharpening == 100, "a slider at its high end: right is refused");
        Check(SameFloat(m.Press(Button::Left, Source::Key, 0).sound.value, 0.95f), "a slider: the pitch value follows the position down too");
        // a fractional slider: Brightness 0.50 to 2.00, in hundredths
        s.brightness = 1.0f;
        FocusOn(m, IndexOf(m, "graphics.brightness"), 0);
        Check(m.ItemRow(m.Focus()).value == "1.00", "a real slider shows two places (1.00)");
        r = m.Press(Button::Right, Source::Key, 0);
        Check(Cue(r) == MenuCue::Adjust && SameFloat(s.brightness, 1.10f) && m.ItemRow(m.Focus()).value == "1.10", "a real slider: right steps by 0.10 (a range of 150 hundredths)");
        for (int i = 0; i < 30; i++) m.Press(Button::Left, Source::Key, 0);
        Check(SameFloat(s.brightness, 0.50f) && Cue(m.Press(Button::Left, Source::Key, 0)) == MenuCue::Edge, "a real slider stops at 0.50");
        // a choice by number: Render resolution {50, 75, Native (0), 100, 125, ...}
        s.render_percent = 100;
        FocusOn(m, IndexOf(m, "display.render_percent"), 0);
        const Row row = m.ItemRow(m.Focus());
        Check(row.kind == RowKind::Choice && row.choice == 3 && row.choices == 9 && row.can_prev && row.can_next && row.value == "100% (screen's height)",
              "a choice by number: the current one is found by its number (100 is fourth of nine)");
        r = m.Press(Button::Right, Source::Key, 0);
        Check(Cue(r) == MenuCue::Adjust && s.render_percent == 125 && SameFloat(r.sound.value, 4.0f / 8.0f), "a choice by number: right stores the number 125, the pitch value is 4/8");
        m.Press(Button::Left, Source::Key, 0);
        r = m.Press(Button::Left, Source::Key, 0);
        Check(Cue(r) == MenuCue::Adjust && s.render_percent == 0 && m.ItemRow(m.Focus()).value == "Native", "a choice by number: Native, left of 100, stores 0");
        for (int i = 0; i < 10; i++) m.Press(Button::Left, Source::Key, 0);
        Check(s.render_percent == 50 && !m.ItemRow(m.Focus()).can_prev && Cue(m.Press(Button::Left, Source::Key, 0)) == MenuCue::Edge, "a choice: the first is the end on the left");
        for (int i = 0; i < 10; i++) m.Press(Button::Right, Source::Key, 0);
        Check(s.render_percent == 300 && Cue(m.Press(Button::Right, Source::Key, 0)) == MenuCue::Edge, "a choice: the last is the end on the right");
        r = m.Press(Button::Accept, Source::Key, 0);
        Check(Cue(r) == MenuCue::Adjust && s.render_percent == 50 && SameFloat(r.sound.value, 0.0f), "a choice: accept goes round from the last to the first");
        // changes are said and the save is asked for once, when the menu closes
        Check(rig.changed.size() > 10, "every change called the setting_changed hook");
        const Result close = m.Press(Button::Back, Source::Key, 0);
        Check(close.closed && close.save && Cue(close) == MenuCue::Close && !m.IsOpen() && !m.Dirty(), "closing with changes asks for the save, once");
        m.Open(1, Source::Key);
        Check(Cue(m.Press(Button::Back, Source::Key, 1)) == MenuCue::Close && !m.Press(Button::Back, Source::Key, 2).closed, "closing again with nothing changed asks for no save; a closed menu takes no buttons");
        s.sharpening = 0;
        s.brightness = 1.0f;
        s.render_percent = 100;
        s.show_fps = false;
    }
    {
        // the kinds of storage the fixture game's list does not have
        Rig rig;
        app::Settings& s = app::Get();
        rig.keyboard = false;
        rig.achievements = false;
        bool flag = false;
        uint32_t word = 3, number = 100, unoffered = 3, whole = 98;
        std::string text = "b";
        float real = 0.0f;
        rig.made_up = MadeUp(s, flag, word, number, unoffered, text, whole, real);
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        const int n = m.ItemCount();
        Check(n == 7 && m.Pages().size() == 1, "a made up list: seven rows, all on the picture page, which is the only page");
        // flag choice
        m.Press(Button::Right, Source::Key, 0);
        Check(flag && m.ItemRow(0).value == "On" && !m.ItemRow(0).can_next, "a choice stored as a bool: right is index 1, true, labelled On");
        Check(Cue(m.Press(Button::Right, Source::Key, 0)) == MenuCue::Edge, "a choice stored as a bool: no further right");
        m.Press(Button::Left, Source::Key, 0);
        Check(!flag, "a choice stored as a bool: left is false again");
        // word choice, the place in the list
        m.Press(Button::Down, Source::Key, 0);
        Check(m.ItemRow(1).value == "Dark fantasy" && !m.ItemRow(1).can_next, "a choice by word: the stored place 3 is the fourth, Dark fantasy");
        m.Press(Button::Left, Source::Key, 0);
        Check(word == 2 && m.ItemRow(1).value == "Vivid", "a choice by word: left stores the place, 2");
        // number choice
        m.Press(Button::Down, Source::Key, 0);
        m.Press(Button::Right, Source::Key, 0);
        Check(number == 150 && m.ItemRow(2).value == "150", "a choice by number in a list of four stores 150");
        // a value this build does not offer: speakers 3 with two offered
        m.Press(Button::Down, Source::Key, 0);
        const Row u = m.ItemRow(3);
        Check(u.choice == 3 && u.choices == 2 && u.value == "Spatial headphones (not available here)", "a value not offered shows as it is, with the note");
        Check(Cue(m.Press(Button::Right, Source::Key, 0)) == MenuCue::Edge && unoffered == 3, "a value not offered: right is refused and nothing changes");
        m.Press(Button::Left, Source::Key, 0);
        Check(unoffered == 1 && m.ItemRow(3).value == "Stereo", "a value not offered: left goes to the last one offered");
        Check(Cue(m.Press(Button::Right, Source::Key, 0)) == MenuCue::Edge && unoffered == 1, "only the offered choices can be reached: right of the second of two offered is refused");
        // text choice
        m.Press(Button::Down, Source::Key, 0);
        m.Press(Button::Right, Source::Key, 0);
        Check(text == "c" && m.ItemRow(4).choice == 2, "a choice stored as text stores the word");
        // whole slider near the end and a real slider
        m.Press(Button::Down, Source::Key, 0);
        m.Press(Button::Right, Source::Key, 0);
        Check(whole == 100, "a slider 2 short of its end goes to the end, not past it (98 to 100)");
        m.Press(Button::Down, Source::Key, 0);
        Check(m.ItemRow(6).value == "0.00" && SameFloat(m.ItemRow(6).fraction, 0.5f), "a real slider from -1 to 1 at 0: the middle");
        m.Press(Button::Right, Source::Key, 0);
        Check(SameFloat(real, 0.10f), "a real slider over 200 hundredths steps by 0.10");
        m.Press(Button::Left, Source::Key, 0);
        m.Press(Button::Left, Source::Key, 0);
        Check(SameFloat(real, -0.10f), "a real slider goes below zero");
        // the mouse
        m.PickRow(3, 0);
        Check(Cue(m.PickRow(0, 0)) == MenuCue::Move && m.Focus() == 0, "a click on another row moves the focus to it");
        Check(Cue(m.PickRow(0, 0)) == MenuCue::Adjust && flag, "a click on the focused row activates it (a choice goes to the next)");
        Check(m.PickRow(5, 0).sound.cue == MenuCue::Move && m.PickRow(5, 0).sound.cue == MenuCue::None && whole == 100,
              "a click on a slider only focuses it (another click does nothing)");
        Result r = m.DragSlider(5, 0.25f, 0);
        Check(Cue(r) == MenuCue::Adjust && whole == 25 && SameFloat(r.sound.value, 0.25f), "dragging a slider sets it along its width");
        Check(m.DragSlider(5, 0.25f, 0).sound.cue == MenuCue::None, "dragging to the same value says nothing");
        m.DragSlider(5, 7.0f, 0);
        Check(whole == 100, "dragging past the end sets the end");
        m.DragSlider(6, 0.0f, 0);
        Check(SameFloat(real, -1.0f), "a real slider dragged to the left end is -1.00");
        Check(m.DragSlider(0, 0.5f, 0).sound.cue == MenuCue::None && flag, "dragging on a row that is not a slider does nothing");
        Check(m.Info().kicker == "PICTURE  \xC2\xB7  " + std::to_string(m.Focus() + 1) + " OF 7", "the panel counts the rows of the page: " + m.Info().kicker);
        Check(rig.changed.size() >= 10, "the hook heard the changes of every storage kind");
    }
    {
        Check(SliderStep(0, 50) == 1 && SliderStep(0, 51) == 5 && SliderStep(0, 100) == 5 && SliderStep(-100, 100) == 10 && SliderStep(25, 300) == 25 && SliderStep(50, 200) == 10,
              "slider steps by range: 1 to 50 wide, 5 to 100, 10 to 200, 25 beyond");
        bool few = true;
        std::string worst;
        for (bool windows : {false, true}) {
            app::Settings plain;
            for (const cfg::Desc& d : app::SettingsList()) {
                if (!app::IsLiveOn(windows, d) || (d.type != cfg::Type::Int && d.type != cfg::Type::Float)) continue;
                const int64_t presses = (d.max - d.min) / SliderStep(d);
                if (presses > 60 || presses < 2) {
                    few = false;
                    worst += " " + Key(d) + "=" + std::to_string(presses);
                }
            }
            (void)plain;
        }
        Check(few, "every live slider takes between 2 and 60 presses from end to end" + (worst.empty() ? std::string() : " (not:" + worst + ")"));
    }
    {
        // a slider with a step of its own (cfg::Desc::step): the arrows move by it and a drag lands on it
        Rig rig;
        uint32_t level = 40;
        cfg::Desc d{"graphics", "sharpening", cfg::Type::Int, "Stepped slider", "0 to 100 by 10.", nullptr, &level, nullptr, 0, 100};
        d.step = 10;
        rig.made_up = {d};
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        Check(SliderStep(d) == 10 && SliderStep(0, 100) == 5, "a slider's own step is used, and the range's rule is left as it was for the others");
        m.Press(Button::Right, Source::Key, 0);
        Check(level == 50, "a stepped slider: right moves by its step (40 to 50)");
        m.Press(Button::Left, Source::Key, 0);
        m.Press(Button::Left, Source::Key, 0);
        Check(level == 30, "a stepped slider: left moves by its step (30)");
        m.DragSlider(0, 0.46f, 0);
        Check(level == 50, "a stepped slider dragged to 46% lands on 50");
        m.DragSlider(0, 0.44f, 0);
        Check(level == 40, "a stepped slider dragged to 44% lands on 40");
        m.DragSlider(0, 1.0f, 0);
        Check(level == 100 && Cue(m.Press(Button::Right, Source::Key, 0)) == MenuCue::Edge, "a stepped slider reaches its end by a drag, and right of the end is refused");
        m.DragSlider(0, 0.0f, 0);
        Check(level == 0 && Cue(m.Press(Button::Left, Source::Key, 0)) == MenuCue::Edge, "a stepped slider reaches 0 by a drag, and left of 0 is refused");
    }

    // ---- the menu sounds setting ----
    for (bool windows : {false, true}) {
        Rig rig;
        rig.windows = windows;
        rig.sounds_from_setting = true;
        Menu m(rig.MakeEnv());
        app::Settings& s = app::Get();
        const std::string p = windows ? "windows: " : "mac: ";
        Check(s.menu_sounds, p + "[audio] menu_sounds is on by default");
        m.Open(0, Source::Key);
        ToPage(m, 2, 0);
        const int at = IndexOf(m, "audio.menu_sounds");
        const Row row = at >= 0 ? m.ItemRow(at) : Row{};
        Check(at >= 0 && row.kind == RowKind::Bool && row.label == "Menu sounds" && row.help == "Sounds as you move around this menu and change settings." && row.on,
              p + "Menu sounds is a switch on the Game page, on, with its help");
        FocusOn(m, at, 0);
        Result r = m.Press(Button::Right, Source::Key, 0);
        Check(Cue(r) == MenuCue::None && !s.menu_sounds, p + "turning menu sounds off is silent itself (it is asked after the change)");
        Check(Cue(m.Press(Button::Up, Source::Key, 0)) == MenuCue::None && Cue(m.Press(Button::Down, Source::Key, 0)) == MenuCue::None &&
                  Cue(m.Press(Button::PageNext, Source::Key, 0)) == MenuCue::None,
              p + "with them off, moving and changing page make no sound");
        m.Press(Button::PagePrev, Source::Key, 0);
        FocusOn(m, at, 0);
        r = m.Press(Button::Right, Source::Key, 0);
        Check(Cue(r) == MenuCue::On && s.menu_sounds, p + "turning them on has its On sound");
        // the hint row's button does the same, from the mouse
        Check(m.HasSoundsSwitch() && m.SoundsOn(), p + "the sounds button is there and says on");
        r = m.ToggleSounds(1);
        Check(Cue(r) == MenuCue::None && !s.menu_sounds && !m.SoundsOn() && m.ItemRow(at).on == false, p + "the sounds button turns them off, silently, and the switch follows");
        r = m.ToggleSounds(2);
        Check(Cue(r) == MenuCue::On && s.menu_sounds && m.SoundsOn() && m.Dirty() && m.LastSource() == Source::Mouse, p + "and on again with the On sound; the settings are to be saved");
        m.Press(Button::Quit, Source::Key, 3);
        Check(m.ToggleSounds(3).sound.cue == MenuCue::None && s.menu_sounds, p + "with a question up the button does nothing");
        m.Press(Button::Back, Source::Key, 3);
        Menu closed(rig.MakeEnv());
        Check(closed.ToggleSounds(0).sound.cue == MenuCue::None && s.menu_sounds, p + "a closed menu takes no click on it");
    }

    // ---- the page change ----
    {
        Rig rig;
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        Check(Cue(m.Press(Button::PagePrev, Source::Key, 0)) == MenuCue::Page && m.PageId() == 3, "previous page from the first wraps to the last");
        Check(Cue(m.Press(Button::PageNext, Source::Key, 0)) == MenuCue::Page && m.PageId() == 0, "next page from the last wraps to the first");
        for (int want : {1, 2, 3, 0}) {
            m.Press(Button::PageNext, Source::Key, 0);
            if (m.PageId() != want) Check(false, "next page goes picture, controls, game, achievements, round");
        }
        Check(m.PageId() == 0, "next page goes picture, controls, game, achievements, round");
        Check(m.PickPage(2, 0).sound.cue == MenuCue::Page && m.PageId() == 2, "a click on a tab goes to its page");
        Check(m.PickPage(2, 0).sound.cue == MenuCue::None, "a click on the tab of the page showing does nothing");
        Check(m.PickPage(9, 0).sound.cue == MenuCue::None && m.PageId() == 2, "a click on a tab there is none of does nothing");
        // a single page has nowhere to go
        Rig one;
        one.keyboard = false;
        one.achievements = false;
        bool flag = false;
        uint32_t a = 0, b = 0, c = 0, d = 0;
        std::string t;
        float f = 0;
        app::Settings s;
        one.made_up = MadeUp(s, flag, a, b, c, t, d, f);
        one.made_up.resize(1);  // one choice on the picture page
        Menu mm(one.MakeEnv());
        mm.Open(0, Source::Key);
        Check(mm.Pages().size() == 1 && Cue(mm.Press(Button::PageNext, Source::Key, 0)) == MenuCue::Edge && Cue(mm.Press(Button::PagePrev, Source::Key, 0)) == MenuCue::Edge,
              "one page only: the page buttons are refused");
        Check(mm.Hints().size() == 3, "one page only: no pages hint");
    }

    // ---- hints follow the last input ----
    {
        Rig rig;
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        auto text = [&] {
            std::string s;
            for (const Hint& h : m.Hints()) s += (s.empty() ? "" : " | ") + h.glyph + " " + h.text;
            return s;
        };
        Check(text() == "Enter Select | Esc Back to the game | Y Quit the game | Q / E Pages", "key hints after opening with a key: " + text());
        m.Press(Button::Down, Source::Pad, 0);
        Check(text() == "A Select | B Back to the game | Y Quit the game | LB/RB Pages", "pad hints after a pad press: " + text());
        m.PointerMoved();
        Check(m.LastSource() == Source::Mouse, "a pointer move is the last input");
        Check(text().rfind("Enter Select", 0) == 0, "key hints after the pointer moves");
        m.Press(Button::Down, Source::Pad, 0);
        m.PickRow(0, 0);
        Check(text().rfind("Enter Select", 0) == 0, "key hints after a click");
        m.Press(Button::Down, Source::Pad, 0);
        Check(text().rfind("A Select", 0) == 0, "pad hints again after the next pad press");
        m.Press(Button::Quit, Source::Pad, 0);
        Check(text() == "A Choose | B Cancel", "the question's hints: " + text());
        m.Press(Button::Back, Source::Key, 0);
        Check(text().rfind("Enter Select", 0) == 0, "after the question, key hints once a key was pressed");
        ToKeysScreen(m, 0);
        Check(m.KeysScreen() && text() == "Enter Change | X Remove | Esc Back to Controls | Q / E Pages", "the key screen's hints: " + text());
        m.Press(Button::Accept, Source::Pad, 0);
        Check(m.Capturing() && text() == "B Cancel", "waiting for a key, by pad: B cancels is the only hint");
        m.Press(Button::Back, Source::Pad, 0);
        m.Press(Button::Accept, Source::Key, 0);
        Check(m.Capturing() && text() == "F10 Cancel", "waiting for a key, by keyboard: F10 cancels");
    }

    // ---- the keyboard keys screen ----
    for (bool windows : {false, true}) {
        Rig rig;
        rig.windows = windows;
        Menu m(rig.MakeEnv());
        const std::string p = windows ? "windows keys: " : "mac keys: ";
        m.Open(0, Source::Key);
        ToPage(m, 1, 0);
        FocusOn(m, LinkIndex(m), 0);
        Check(m.Info().foot == "ENTER  OPENS THE KEY LIST" && m.ItemRow(m.Focus()).help.find("key list") != std::string::npos, p + "the door row's panel says what it opens");
        Result r = m.Press(Button::Accept, Source::Key, 0);
        Check(Cue(r) == MenuCue::Select && m.KeysScreen() && m.KeyFocusRow() == 0 && m.KeyFocusSlot() == 0 && m.KeyRowCount() == int(keys::kCount) + 1,
              p + "accept on the door opens the key screen on the first row, with a row for each action and the reset row");
        Check(m.KeyRowAt(0).label == "Move forward" && m.KeyRowAt(0).keys == std::vector<std::string>{"W"} && m.KeyRowAt(5).keys == std::vector<std::string>({"Mouse1", "Enter"}),
              p + "the rows hold the actions' names and their keys");
        Check(m.KeyRowAt(21).reset && m.KeyRowAt(21).label == "Reset keys to defaults", p + "the last row is the reset row");
        // slots
        Check(Cue(m.Press(Button::Left, Source::Key, 0)) == MenuCue::Edge && m.KeyFocusSlot() == 0, p + "left of the first key is refused");
        Check(Cue(m.Press(Button::Right, Source::Key, 0)) == MenuCue::Move && m.KeyFocusSlot() == 1, p + "right goes to the + slot");
        Check(Cue(m.Press(Button::Right, Source::Key, 0)) == MenuCue::Edge && m.KeyFocusSlot() == 1, p + "no slot after +");
        m.Press(Button::Down, Source::Key, 0);
        Check(m.KeyFocusRow() == 1 && m.KeyFocusSlot() == 1, p + "down keeps the slot (a one key row has + at 1)");
        // rows to the ends
        for (int i = 0; i < 40; i++) m.Press(Button::Down, Source::Key, 0);
        Check(m.KeyFocusRow() == 21 && m.KeyScroll() == 22 - kVisibleRows && m.KeyFocusSlot() == 0 && !m.MoreBelow() && m.MoreAbove(),
              p + "down to the reset row: nine rows showing at the end, one slot");
        Check(Cue(m.Press(Button::Down, Source::Key, 0)) == MenuCue::Edge, p + "down at the reset row is refused");
        Check(m.Info().label == "Reset keys to defaults" && m.Info().kicker.find("22 OF 22") != std::string::npos, p + "the panel on the reset row");
        for (int i = 0; i < 40; i++) m.Press(Button::Up, Source::Key, 0);
        Check(m.KeyFocusRow() == 0 && m.KeyScroll() == 0 && Cue(m.Press(Button::Up, Source::Key, 0)) == MenuCue::Edge, p + "up to the first row; up there is refused");

        // replacing a key: row A (5), slot 0 "Mouse1"
        for (int i = 0; i < 5; i++) m.Press(Button::Down, Source::Key, 0);
        double t = 10;
        r = m.Press(Button::Accept, Source::Key, t);
        Check(Cue(r) == MenuCue::Listen && m.Capturing() && m.Capture(t).row == 5 && m.Capture(t).slot == 0 && m.Capture(t).seconds_left == 5, p + "accept on a key waits for one: the Listen sound, 5 seconds");
        Check(m.Capture(t + 1.2).seconds_left == 4 && m.Capture(t + 4.5).seconds_left == 1 && m.Capture(t + 4.99).seconds_left == 1, p + "the count runs 5, 4, 3, 2, 1");
        Check(m.Info().foot.find("PRESS THE KEY OR MOUSE BUTTON") == 0, p + "the panel says to press a key");
        Check(m.Press(Button::Down, Source::Key, t).sound.cue == MenuCue::None && m.KeyFocusRow() == 5, p + "while waiting the arrows do nothing");
        r = m.KeyDown(Vk("Z"), false, t);
        Check(r.consumed && Cue(r) == MenuCue::Bound, p + "a key press while waiting is the menu's, with the Bound sound");
        Check(rig.map.vk[keys::kA][0] == Vk("Z") && rig.map.vk[keys::kA][1] == Vk("Enter") && !m.Capturing(), p + "a key press replaced Mouse1 with Z, keeping Enter, and ended the wait");
        Check(rig.touched.size() == 1 && rig.touched.back() == (1u << keys::kA) && m.Dirty(), p + "only A's keys were touched, and the menu is dirty");
        Check(m.Note(t) == "", p + "no note for a plain rebind");

        // repeat, F10, B, timeout
        auto listen = [&](double at) { return m.Press(Button::Accept, Source::Key, at); };
        listen(t);
        r = m.KeyDown(Vk("Q"), true, t);
        Check(r.consumed && r.sound.cue == MenuCue::None && m.Capturing() && rig.map.vk[keys::kA][0] == Vk("Z"), p + "a held key repeating is taken and ignored: still waiting");
        r = m.KeyDown(0x79, false, t);
        Check(r.consumed && Cue(r) == MenuCue::Off && !m.Capturing() && m.IsOpen(), p + "F10 cancels the wait and does not close the menu");
        listen(t);
        Check(Cue(m.Press(Button::Back, Source::Pad, t)) == MenuCue::Off && !m.Capturing() && m.IsOpen(), p + "B cancels the wait");
        listen(t);
        Check(Cue(m.Tick(t + 4.99)) == MenuCue::None && m.Capturing(), p + "4.99 seconds: still waiting");
        r = m.Tick(t + 5.0);
        Check(Cue(r) == MenuCue::Off && !m.Capturing() && m.Note(t + 5.0) == "Nothing was pressed, so the key stays as it was." && !m.NoteBad(), p + "5 seconds: the wait ends with the off sound and a note");
        Check(m.Note(t + 5.0 + 5.9) != "" && m.Note(t + 5.0 + 6.0) == "", p + "a note stays 6 seconds");
        r = m.KeyDown(Vk("Q"), false, t + 20);
        Check(!r.consumed && rig.map.vk[keys::kA][0] == Vk("Z"), p + "a key press while not waiting is not the menu's");
        // Start closes the menu while waiting; a pad press of the menu button
        listen(t);
        r = m.Press(Button::Menu, Source::Pad, t);
        Check(r.closed && !m.IsOpen() && !m.Capturing(), p + "Start while waiting closes the menu and ends the wait");
        m.Open(t, Source::Key);
        Check(!m.KeysScreen(), p + "reopening starts on the page, not the key screen");
        ToKeysScreen(m, t);
        for (int i = 0; i < 5; i++) m.Press(Button::Down, Source::Key, t);
        listen(t);
        r = m.Press(Button::Menu, Source::Key, t);
        Check(Cue(r) == MenuCue::Off && m.IsOpen() && !m.Capturing(), p + "the menu key (F10) while waiting cancels and does not close");

        // moving a key from another action: Space is the right trigger's; give it to A's slot 1
        m.Press(Button::Right, Source::Key, t);
        listen(t);
        r = m.KeyDown(Vk("Space"), false, t);
        Check(Cue(r) == MenuCue::Bound && rig.map.vk[keys::kA][1] == Vk("Space") && !keys::Has(rig.map.vk[keys::kRightTrigger], Vk("Space")), p + "Space moved from the right trigger to A");
        Check(m.Note(t) == "Space was Xbox right trigger, now Xbox A" && !m.NoteBad(), p + "the note says where it came from: " + m.Note(t));
        Check(rig.touched.back() == ((1u << keys::kA) | (1u << keys::kRightTrigger)), p + "both actions' keys are said to have changed");
        // the same key again: nothing changes, still the bound sound
        const size_t calls = rig.touched.size();
        listen(t);
        r = m.KeyDown(Vk("Space"), false, t);
        Check(Cue(r) == MenuCue::Bound && rig.touched.size() == calls && m.Note(t) == "", p + "binding the key a slot already has changes nothing and says nothing");
        // the + slot adds
        m.Press(Button::Right, Source::Key, t);
        Check(m.KeyFocusSlot() == 2, p + "the + slot of A (two keys)");
        listen(t);
        m.KeyDown(Vk("F"), false, t);
        Check(rig.map.vk[keys::kA].size() == 3 && rig.map.vk[keys::kA][2] == Vk("F") && m.KeyFocusSlot() == 2 && m.KeyRowAt(5).keys.size() == 3,
              p + "a key on the + slot is added after the others, and the focus is on it");
        // refused hotkeys
        listen(t);
        r = m.KeyDown(Vk("F8"), false, t);
        Check(Cue(r) == MenuCue::Edge && m.NoteBad() && m.Note(t) == "F8 can't be used: it turns the texture packs off and on." && !m.Capturing() && rig.map.vk[keys::kA].size() == 3,
              p + "F8 is refused with the end sound, a bad note and nothing changed: " + m.Note(t));
        listen(t);
        m.KeyDown(Vk("F7"), false, t);
        Check(m.Note(t) == (windows ? "F7 can't be used: it takes a pair of screenshots, with and without texture packs." : "F7 can't be used: it shows the frame rate."),
              p + "F7 reads as the platform's own: " + m.Note(t));
        listen(t);
        r = m.KeyDown(0x79, false, t);  // (F10 is a cancel, not a refusal)
        Check(!m.NoteBad() && m.Note(t) == "", p + "F10 is a cancel, not a refused key");
        listen(t);
        m.KeyDown(256, false, t);
        Check(m.NoteBad() && m.Note(t) == "The game can't use that key.", p + "a key the game has no code for is refused: " + m.Note(t));
        listen(t);
        m.KeyDown(0xDB, false, t);
        Check(m.NoteBad() && m.Note(t).find("[ can't be used") == 0, p + "the [ key is refused");
        // a mouse button binds like a key
        listen(t);
        m.KeyDown(0x05, false, t);  // Mouse4
        Check(keys::Has(rig.map.vk[keys::kA], Vk("Mouse4")) && keys::NameOf(0x05) == std::string("Mouse4"), p + "a mouse button binds as a key does");

        // taking a key away: X on A's slot 0 (Z)
        for (int i = 0; i < 4; i++) m.Press(Button::Left, Source::Key, t);
        Check(m.KeyFocusSlot() == 0, p + "(on the first key)");
        const size_t before = rig.map.vk[keys::kA].size();
        r = m.Press(Button::Remove, Source::Key, t);
        Check(Cue(r) == MenuCue::Off && rig.map.vk[keys::kA].size() == before - 1 && !keys::Has(rig.map.vk[keys::kA], Vk("Z")), p + "X takes the key away with the off sound");
        Check(m.Note(t) == "Z no longer presses Xbox A." && !m.NoteBad(), p + "the note says what it no longer does: " + m.Note(t));
        // the + slot has nothing to remove
        while (m.KeyFocusSlot() < int(rig.map.vk[keys::kA].size())) m.Press(Button::Right, Source::Key, t);
        Check(Cue(m.Press(Button::Remove, Source::Key, t)) == MenuCue::Edge, p + "X on the + slot is refused");
        // removing the last slot key leaves the focus on the + slot
        while (m.KeyFocusRow() != 17) m.Press(Button::Down, Source::Key, t);  // D-pad up, one key
        m.Press(Button::Left, Source::Key, t);
        Check(m.KeyFocusSlot() == 0, p + "(D-pad up's key)");
        m.Press(Button::Remove, Source::Key, t);
        Check(m.KeyRowAt(17).keys.empty() && m.KeyFocusSlot() == 0 && m.Info().help.find("No key presses this") == 0, p + "an action with no key: its panel says so: " + m.Info().help);
        // reset
        while (m.KeyFocusRow() != 21) m.Press(Button::Down, Source::Key, t);
        r = m.Press(Button::Accept, Source::Key, t);
        Check(Cue(r) == MenuCue::Dialog && m.CurrentDialog() == Dialog::Reset && m.DialogSelection() == 1, p + "accept on the reset row asks, with the answer on the other button");
        Check(Cue(m.Press(Button::Accept, Source::Key, t)) == MenuCue::Off && m.CurrentDialog() == Dialog::None && !keys::Has(rig.map.vk[keys::kRightTrigger], Vk("Space")),
              p + "accepting the answer that is there (no) leaves the keys as they are");
        m.Press(Button::Accept, Source::Key, t);
        m.Press(Button::Left, Source::Key, t);
        Check(m.DialogSelection() == 0, p + "left moves to the yes button");
        r = m.Press(Button::Accept, Source::Key, t);
        std::string defaults[keys::kCount];
        for (uint32_t a = 0; a < keys::kCount; a++) defaults[a] = keys::kDefaults[a];
        const keys::Map want = keys::ParseMap(defaults);
        bool same = true;
        for (uint32_t a = 0; a < keys::kCount; a++) same = same && rig.map.vk[a] == want.vk[a];
        Check(Cue(r) == MenuCue::Bound && same && m.CurrentDialog() == Dialog::None && m.Note(t) == "The keys are back to the defaults.", p + "yes puts every key back and says so");
        Check(m.KeyFocusRow() == 21, p + "the focus stays on the reset row");
        // back out of the screen
        r = m.Press(Button::Back, Source::Key, t);
        Check(Cue(r) == MenuCue::Off && !m.KeysScreen() && m.PageId() == 1 && m.Focus() == LinkIndex(m) && m.IsOpen() && m.Note(t) == "", p + "back leaves the key screen for the Controls page, on the door row");
        // pages from the key screen
        ToKeysScreen(m, t);
        m.Press(Button::PageNext, Source::Key, t);
        Check(!m.KeysScreen() && m.PageId() == 2, p + "a page button from the key screen goes to the next page");
        // the click guard
        ToPage(m, 1, t);
        FocusOn(m, LinkIndex(m), t);
        m.Press(Button::Accept, Source::Key, t);
        listen(t);
        m.KeyDown(Vk("G"), false, 50);
        Check(m.PickSlot(5, 0, 50.1).sound.cue == MenuCue::None && !m.Capturing(), p + "a click 0.1 s after a key was bound is ignored (it is the click that bound it)");
        r = m.PickSlot(5, 0, 50.5);
        Check(Cue(r) == MenuCue::Listen && m.Capturing() && m.KeyFocusRow() == 5, p + "a click on a key a little later waits for a key");
        Check(m.PickSlot(6, 0, 51).sound.cue == MenuCue::None, p + "a click while waiting does nothing");
        m.Press(Button::Back, Source::Pad, 51);
        Check(m.PickSlot(9, 99, 60).sound.cue == MenuCue::None && m.PickSlot(30, 0, 60).sound.cue == MenuCue::None, p + "a click on a slot there is none of does nothing");
    }

    // ---- the wheel, the MORE marks, and the × of a key ----
    {
        Rig rig;
        Menu m(rig.MakeEnv());
        Check(m.Scroll(1, 0).sound.cue == MenuCue::None && m.RemoveSlot(0, 0, 0).sound.cue == MenuCue::None, "the wheel and the × do nothing while the menu is shut");
        m.Open(0, Source::Key);
        const int n = m.ItemCount();
        auto in_sight = [&](int focus, int scroll) { return focus >= scroll && focus < scroll + kVisibleRows; };
        Result r = m.Scroll(1, 1);
        Check(Cue(r) == MenuCue::Move && m.Scroll() == 1 && m.Focus() == 1 && m.LastSource() == Source::Mouse, "wheel down: the window moves a row, and the focus, left above it, goes to the first row showing");
        m.Press(Button::Down, Source::Key, 1);
        r = m.Scroll(-1, 1);
        Check(Cue(r) == MenuCue::Move && m.Scroll() == 0 && m.Focus() == 2, "wheel up: the window moves back, the focus stays where it was while it is in sight");
        r = m.Scroll(-1, 1);
        Check(r.sound.cue == MenuCue::None && m.Scroll() == 0, "wheel up at the top: nothing, and no sound");
        r = m.Scroll(kVisibleRows - 1, 1);
        Check(Cue(r) == MenuCue::Move && m.Scroll() == kVisibleRows - 1 && in_sight(m.Focus(), m.Scroll()) && m.MoreAbove(), "the MORE mark below: a page less a row at once, the focus in sight");
        r = m.Scroll(1000, 1);
        Check(m.Scroll() == n - kVisibleRows && m.Focus() == n - kVisibleRows && !m.MoreBelow() && m.MoreAbove(), "scrolled as far as it goes: the last window, the focus on its first row");
        r = m.Scroll(1, 1);
        Check(r.sound.cue == MenuCue::None && m.Scroll() == n - kVisibleRows, "wheel down at the end: nothing");
        r = m.Scroll(-(kVisibleRows - 1), 1);
        Check(Cue(r) == MenuCue::Move && m.Scroll() == n - kVisibleRows - (kVisibleRows - 1) && in_sight(m.Focus(), m.Scroll()), "the MORE mark above: a page less a row back, the focus in sight");
        Check(Cue(m.Press(Button::Down, Source::Key, 1)) == MenuCue::Move && in_sight(m.Focus(), m.Scroll()), "the arrows go on from where the wheel left the focus");
        // not while a question is up
        m.Press(Button::Quit, Source::Key, 1);
        const int was = m.Scroll();
        Check(m.Scroll(1, 1).sound.cue == MenuCue::None && m.Scroll() == was, "the wheel does nothing with a question up");
        m.Press(Button::Back, Source::Key, 1);
        // the key list
        ToKeysScreen(m, 2);
        Check(m.KeyScroll() == 0 && m.KeyRowCount() > kVisibleRows, "the key list has more rows than fit");
        r = m.Scroll(3, 2);
        Check(Cue(r) == MenuCue::Move && m.KeyScroll() == 3 && m.KeyFocusRow() == 3, "the wheel on the key list moves its window, the focus to the first row showing");
        m.Scroll(1000, 2);
        Check(m.KeyScroll() == m.KeyRowCount() - kVisibleRows && m.KeyFocusRow() >= m.KeyScroll() && !m.MoreBelow(), "the key list scrolls to its end");
        m.Scroll(-1000, 2);
        Check(m.KeyScroll() == 0 && m.KeyFocusRow() == 8 && m.KeyFocusSlot() >= 0, "and back to the top, the focus on the last row showing");
        // the ×
        r = m.RemoveSlot(0, 0, 3);
        Check(Cue(r) == MenuCue::Off && rig.map.vk[0].empty() && m.KeyFocusRow() == 0, "the × of a key takes that key away, with the remove sound");
        Check(m.Note(3).find("no longer presses") != std::string::npos, "and says so");
        Check(m.RemoveSlot(0, 0, 3).sound.cue == MenuCue::None && m.RemoveSlot(0, 1, 3).sound.cue == MenuCue::None, "a + has no ×");
        Check(m.RemoveSlot(int(keys::kCount), 0, 3).sound.cue == MenuCue::None && m.RemoveSlot(-1, 0, 3).sound.cue == MenuCue::None && m.RemoveSlot(99, 0, 3).sound.cue == MenuCue::None,
              "no × for the reset row or for a row there is none of");
        // the × of the second of two keys, not the first
        const size_t before = rig.map.vk[5].size();
        const uint32_t second = before > 1 ? rig.map.vk[5][1] : 0;
        if (before > 1) {
            r = m.RemoveSlot(5, 1, 3);
            Check(Cue(r) == MenuCue::Off && rig.map.vk[5].size() == before - 1 && rig.map.vk[5][0] != second, "the × of a key takes that one, not the focused one");
        }
        // while waiting for a key, and right after a bind
        m.PickSlot(2, 0, 4);
        Check(m.Capturing() && m.RemoveSlot(3, 0, 4).sound.cue == MenuCue::None && m.Scroll(1, 4).sound.cue == MenuCue::None, "while waiting for a key the × and the wheel do nothing");
        m.KeyDown(Vk("G"), false, 50);
        Check(m.RemoveSlot(4, 0, 50.1).sound.cue == MenuCue::None, "a × 0.1 s after a bind is ignored, as a click on a key is");
    }

    // ---- the questions ----
    {
        Rig rig;
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        Result r = m.Press(Button::Quit, Source::Key, 0);
        Check(Cue(r) == MenuCue::Dialog && m.CurrentDialog() == Dialog::Quit && m.DialogSelection() == 1, "Y asks whether to quit, with No selected");
        Check(m.Press(Button::Down, Source::Key, 0).sound.cue == MenuCue::None && m.CurrentDialog() == Dialog::Quit, "the question takes only its own buttons");
        Check(Cue(m.Press(Button::Left, Source::Key, 0)) == MenuCue::Move && m.DialogSelection() == 0, "left moves to Quit");
        Check(Cue(m.Press(Button::Right, Source::Key, 0)) == MenuCue::Move && m.DialogSelection() == 1, "right moves back to No");
        r = m.Press(Button::Accept, Source::Key, 0);
        Check(Cue(r) == MenuCue::Off && !r.quit_game && m.CurrentDialog() == Dialog::None && m.IsOpen(), "accept on No puts the question away");
        m.Press(Button::Quit, Source::Key, 0);
        r = m.Press(Button::Back, Source::Key, 0);
        Check(Cue(r) == MenuCue::Off && !r.quit_game && m.CurrentDialog() == Dialog::None, "back answers No");
        // with a change made, quitting asks for the save
        app::Settings& s = app::Get();
        s.show_fps = false;
        FocusOn(m, IndexOf(m, "display.show_fps"), 0);
        m.Press(Button::Right, Source::Key, 0);
        m.Press(Button::Quit, Source::Key, 0);
        m.Press(Button::Left, Source::Key, 0);
        r = m.Press(Button::Accept, Source::Key, 0);
        Check(r.quit_game && r.save && Cue(r) == MenuCue::Close && m.IsOpen() && !r.closed, "yes quits the game, asking for the save; the menu stays up (nothing resumes)");
        Check(!m.Dirty(), "the save was asked for once");
        s.show_fps = false;
        // F10 / Start closes it with the question up
        m.Open(1, Source::Key);
        m.Press(Button::Quit, Source::Key, 1);
        r = m.Press(Button::Menu, Source::Key, 1);
        Check(r.closed && !m.IsOpen() && m.CurrentDialog() == Dialog::None, "F10 with a question up closes the menu and drops the question");
        m.Open(2, Source::Key);
        Check(m.CurrentDialog() == Dialog::None, "reopened: no question");
        m.Press(Button::Quit, Source::Key, 2);
        Check(m.PickDialog(false, 2).sound.cue == MenuCue::Off && m.CurrentDialog() == Dialog::None, "a click on No");
        m.Press(Button::Quit, Source::Key, 2);
        Check(m.PickDialog(true, 2).quit_game, "a click on Quit");
        // the page and the rows do not take clicks under a question
        m.Press(Button::Back, Source::Key, 2);
        m.Press(Button::Quit, Source::Key, 2);
        Check(m.PickPage(1, 2).sound.cue == MenuCue::None && m.PickRow(3, 2).sound.cue == MenuCue::None && m.PageId() == 0, "tabs and rows do not take clicks under a question");
    }

    // ---- the sounds are off when the setting is ----
    {
        Rig rig;
        rig.sounds = false;
        Menu m(rig.MakeEnv());
        Result r = m.Open(0, Source::Key);
        bool silent = Cue(r) == MenuCue::None && r.opened;
        silent = silent && Cue(m.Press(Button::Down, Source::Key, 0)) == MenuCue::None && Cue(m.Press(Button::Up, Source::Key, 0)) == MenuCue::None;
        silent = silent && Cue(m.Press(Button::Up, Source::Key, 0)) == MenuCue::None;
        Check(silent, "menu sounds off: events still happen and return no sound");
        rig.sounds = true;
        Check(Cue(m.Press(Button::Down, Source::Key, 0)) == MenuCue::Move, "menu sounds back on: the next event has its sound");
        Check(m.Press(Button::Back, Source::Key, 0).closed, "(closed)");
    }

    // ---- the transition ----
    {
        Rig rig;
        Menu m(rig.MakeEnv());
        Check(m.Transition(5) == 0 && !m.Visible(5), "never opened: progress 0, not visible");
        Check(!m.Close(5).closed && m.Transition(5) == 0, "closing a menu that is not open does nothing");
        m.Open(10, Source::Key);
        Check(SameFloat(m.Transition(10), 0) && SameFloat(m.Transition(10.075), 0.5f) && SameFloat(m.Transition(10.15), 1) && SameFloat(m.Transition(12), 1) && m.Visible(10),
              "opening takes 150 ms, linear: 0, 0.5 at 75 ms, 1");
        m.Close(10.075);  // F10 half way
        Check(SameFloat(m.Transition(10.075), 0.5f) && SameFloat(m.Transition(10.1125), 0.25f) && SameFloat(m.Transition(10.15), 0) && m.Visible(10.14) && !m.Visible(10.2),
              "F10 half way through opening turns round at once: 0.5 falls to 0 in 75 ms, visible until then");
        m.Open(10.1125, Source::Key);
        Check(m.IsOpen() && SameFloat(m.Transition(10.1125), 0.25f) && SameFloat(m.Transition(10.15), 0.5f) && SameFloat(m.Transition(10.225), 1) && SameFloat(m.Transition(11), 1),
              "opening again a quarter of the way up carries on from there");
        Check(m.Close(20).closed && SameFloat(m.Transition(20.15), 0) && SameFloat(m.Transition(20.0), 1), "closing from fully open takes 150 ms");
        Check(m.IsOpen() == false && m.Press(Button::Down, Source::Key, 20.05).sound.cue == MenuCue::None, "a closing menu takes no buttons");
    }

    // ---- progress on the Achievements page: "82 / 100" on a row with a counter that is not yet earned, never past the target ----
    {
        Rig rig;
        rig.progress = true;
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        ToPage(m, 3, 0);
        Check(m.ItemCount() == 4 && m.ItemRow(0).progress.empty() && m.ItemRow(1).progress == "82 / 100" && m.ItemRow(2).progress == "100 / 100" && m.ItemRow(3).progress == "0 / 5",
              "progress: none on an earned row, 82 / 100, a count past the target shown as the target, 0 / 5");
        Check(m.Info().foot.find("\xC2\xB7  100 / 100") == std::string::npos && m.Info().foot == "EARNED  \xC2\xB7  10 POINTS  \xC2\xB7  2026-12-01", "progress: an earned row's panel has no count");
        m.Press(Button::Down, Source::Key, 0);
        Check(m.Info().foot == "NOT EARNED YET  \xC2\xB7  25 POINTS  \xC2\xB7  82 / 100", "progress: the panel adds it after the points: " + m.Info().foot);
        m.Press(Button::Down, Source::Key, 0);
        Check(m.Info().foot == "NOT EARNED YET  \xC2\xB7  100 / 100", "progress: an achievement worth nothing still says its count: " + m.Info().foot);
        Check(m.Info().kicker == "1 OF 4 EARNED", "progress: the earned count is the achievements, not the counters");
        // with no counters anywhere the rows are as they were
        Rig plain;
        Menu p(plain.MakeEnv());
        p.Open(0, Source::Key);
        ToPage(p, 3, 0);
        bool none = true;
        for (int i = 0; i < p.ItemCount(); i++) none = none && p.ItemRow(i).progress.empty();
        Check(none && p.ItemCount() == 3, "progress: a game with no counters shows none");
    }

    // ---- a button row: it runs its callback, changes no setting, and is in no list of settings ----
    for (bool windows : {false, true}) {
        const std::string p = windows ? "windows: " : "mac: ";
        Rig rig;
        rig.windows = windows;
        int runs = 0;
        bool refuse = false;
        rig.actions.push_back({"achievements.notify", "Show a test note", "Shows a note.", [&] {
                                   runs++;
                                   return ActionResult{refuse ? "Notes are off." : "A note is showing.", refuse};
                               }});
        rig.actions.push_back({"nonesuch.key", "Never listed", "", [&] {
                                   runs += 100;
                                   return ActionResult{};
                               }});  // its setting is not on the menu: no row
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        std::vector<std::string> want = Expected(windows, 2, true);
        want.insert(std::find(want.begin(), want.end(), "achievements.notify") + 1, "<Show a test note>");
        ToPage(m, 2, 0);
        Check(Shown(m) == want, p + "the Game page has the button right under Achievement notes, and none for a setting that is not there");
        for (int page : {0, 1}) {
            ToPage(m, page, 0);
            Check(Shown(m) == Expected(windows, page, true), p + "page " + std::to_string(page) + " has no button");
        }
        ToPage(m, 2, 0);
        const int at = IndexOf(m, "achievements.notify") + 1;
        FocusOn(m, at, 0);
        const Row row = m.ItemRow(at);
        Check(row.kind == RowKind::Action && row.label == "Show a test note" && row.help == "Shows a note." && row.desc == nullptr, p + "the row is an action with its own label and help");
        Check(m.Info().foot.find("DOES IT NOW") != std::string::npos && m.Info().kicker == "GAME  \xC2\xB7  " + std::to_string(at + 1) + " OF " + std::to_string(m.ItemCount()), p + "the panel says what it does");
        Result r = m.Press(Button::Right, Source::Key, 1);
        Check(Cue(r) == MenuCue::Edge && runs == 0, p + "an arrow does not run it");
        r = m.Press(Button::Accept, Source::Key, 1);
        Check(Cue(r) == MenuCue::Select && runs == 1 && !r.save && m.Note(1) == "A note is showing." && !m.NoteBad() && !m.Dirty() && rig.changed.empty(),
              p + "accept runs it once with the select sound, shows its line, and changes and saves nothing");
        refuse = true;
        r = m.Press(Button::Accept, Source::Key, 2);
        Check(Cue(r) == MenuCue::Edge && runs == 2 && m.Note(2) == "Notes are off." && m.NoteBad() && !m.Dirty(), p + "a refusal has the edge sound and a bad note");
        m.PickRow(at - 1, 3);
        Check(runs == 2, p + "a click on another row only moves the focus");
        m.PickRow(at, 3);
        Check(runs == 2 && m.Focus() == at, p + "the first click on the row focuses it");
        m.PickRow(at, 3);
        Check(runs == 3, p + "a click on the focused row runs it");
        m.Close(4);
        Check(runs == 3 && rig.changed.empty(), p + "closing runs nothing and nothing was changed");
    }
    {
        // a row's callback left null: nothing happens, with the select sound
        Rig rig;
        rig.actions.push_back({"achievements.notify", "Quiet", "", nullptr});
        Menu m(rig.MakeEnv());
        m.Open(0, Source::Key);
        ToPage(m, 2, 0);
        FocusOn(m, IndexOf(m, "achievements.notify") + 1, 0);
        const Result r = m.Press(Button::Accept, Source::Key, 1);
        Check(Cue(r) == MenuCue::Select && m.Note(1).empty(), "an action with no callback does nothing");
    }

    // ---- who shows an achievement's note (app/achievement_notes.h) ----
    {
        using namespace ach;
        const char* names[] = {"here", "Wayfarer", "RecompLauncher", "here, full screen"};
        int ok = 0;
        for (int bits = 0; bits < 8; bits++) {
            const NoteFacts f{bool(bits & 1), bool(bits & 2), bool(bits & 4)};
            // Wayfarer's lock wins; else asked to hide: RecompLauncher's, or the game's own when full screen; else the game's
            const NoteBy want = f.wayfarer_lock ? NoteBy::Wayfarer : f.quiet ? (f.full_screen ? NoteBy::HereFullScreen : NoteBy::RecompLauncher) : NoteBy::Here;
            const NoteBy got = WhoShowsNote(f);
            const bool shows = !f.wayfarer_lock && (!f.quiet || f.full_screen);
            ok += got == want && ShownByGame(got) == shows;
            if (got != want) std::printf("     lock %d quiet %d full screen %d: %s, wanted %s\n", f.wayfarer_lock, f.quiet, f.full_screen, names[int(got)], names[int(want)]);
        }
        Check(ok == 8, "a note: Wayfarer's lock wins; RecompLauncher asking to hide it hides it, unless the game is full screen; else the game shows it");
        Check(NoteReason(NoteBy::Here) == nullptr && std::string(NoteReason(NoteBy::Wayfarer)) == "Wayfarer shows it (lock held)" &&
                  std::string(NoteReason(NoteBy::RecompLauncher)) == "RecompLauncher asked to show it" &&
                  std::string(NoteReason(NoteBy::HereFullScreen)) == "shown here: full screen, RecompLauncher's note can't show over it",
              "the log's three reasons for a note that is not the plain one");
    }

    // ---- the held direction ----
    {
        HoldRepeat h;
        Check(!h.Update(false, 0) && h.Update(true, 1.0) && !h.Update(true, 1.1) && !h.Update(true, 1.27), "held: one press at once, none during the delay");
        Check(h.Update(true, 1.28) && !h.Update(true, 1.30) && h.Update(true, 1.33) && h.Update(true, 1.38), "held: after 0.275 s one press each 0.05 s");
        Check(h.Update(true, 5.0) && !h.Update(true, 5.0), "a long frame gives one press, not a burst");
        Check(!h.Update(false, 5.1) && h.Update(true, 5.2), "let go and pressed again: a press at once");
    }

    // every sound was called for by something
    {
        const char* names[] = {"none", "move", "edge", "adjust", "on", "off", "page", "select", "open", "close", "dialog", "listen", "bound"};
        std::string missing;
        for (int c = 1; c < int(MenuCue::kCount); c++)
            if (!g_seen.count(MenuCue(c))) missing += std::string(" ") + names[c];
        Check(missing.empty(), "every one of the twelve sounds was called for by some event" + (missing.empty() ? std::string() : " (not:" + missing + ")"));
    }

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
