// The in-game menu's state and rules (menu_model.h). No window, no ImGui, no clock: the check (tools/checks/menu_model_check.cpp) drives it with
// scripted events and times. The behaviour is that of the approved mock's script (~/Projects/Buffy-steps/menu-look/spec/mock.dc.html);
// where the game's own code differs from the mock (key rules, the settings' types and ranges), the game's wins.
#include "app/menu_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

#include "core/guide.h"

namespace app::menu {

namespace {

const char* const kPageNames[5] = {"PICTURE", "CONTROLS", "GAME", "ACHIEVEMENTS", "GUIDE"};
constexpr uint32_t kF10 = 0x79;

bool NumberChoices(const cfg::Desc& d) {
    for (const char* c : d.choices) {
        char* end = nullptr;
        std::strtol(c, &end, 10);
        if (!*c || *end) return false;
    }
    return !d.choices.empty();
}

std::string ChoiceName(const cfg::Desc& d, int i) {
    if (i < 0 || size_t(i) >= d.choices.size()) return {};
    return size_t(i) < d.labels.size() ? d.labels[size_t(i)] : d.choices[size_t(i)];
}

std::string Join(const std::vector<std::string>& v) {
    std::string s;
    for (const std::string& x : v) s += (s.empty() ? "" : ", ") + x;
    return s;
}

// a slider's value in its own units: whole numbers, or hundredths for a Float
int64_t SliderValue(const cfg::Desc& d) {
    if (d.type == cfg::Type::Float) return d.real ? int64_t(std::lround(double(*d.real) * 100.0)) : d.min;
    return d.value ? int64_t(*d.value) : d.min;
}

}  // namespace

int64_t SliderStep(int64_t min, int64_t max) {
    const int64_t range = max - min;
    return range <= 50 ? 1 : range <= 100 ? 5 : range <= 200 ? 10 : 25;
}

int64_t SliderStep(const cfg::Desc& d) { return d.step > 0 ? d.step : SliderStep(d.min, d.max); }

void ActionLabels(const char* out[keys::kCount]) {
    for (uint32_t i = 0; i < keys::kCount; i++) {
        out[i] = keys::kLabels[i];
        if (i >= keys::kA && i <= keys::kRightTrigger && size_t(i - keys::kA) < kGame.button_actions.size() && kGame.button_actions[i - keys::kA])
            out[i] = kGame.button_actions[i - keys::kA];
    }
}

bool HoldRepeat::Update(bool held, double now) {
    if (!held) {
        held_ = false;
        return false;
    }
    if (!held_) {
        held_ = true;
        next_ = now + kRepeatDelay;
        return true;
    }
    if (now < next_) return false;
    next_ += kRepeatRate;
    if (next_ <= now) next_ = now + kRepeatRate;  // a long frame: one press, not a burst
    return true;
}

// ---- the pieces ----

Sound Menu::S(audio::MenuCue cue, float value) const {
    if (env_.sounds_on && !env_.sounds_on()) return {};
    return {cue, std::clamp(value, 0.0f, 1.0f)};
}

void Menu::SetNote(const std::string& text, bool bad, double now) {
    note_ = text;
    note_bad_ = bad;
    note_until_ = now + kNoteSeconds;
}

void Menu::ClearNote() {
    note_.clear();
    note_bad_ = false;
}

std::string Menu::Note(double now) const { return now < note_until_ ? note_ : std::string(); }

void Menu::ScrollTo(int& scroll, int index) const {
    if (index < scroll) scroll = index;
    if (index >= scroll + kVisibleRows) scroll = index - kVisibleRows + 1;
}

void Menu::ClampFocus() {
    const int n = ItemCount();
    focus_ = std::clamp(focus_, 0, std::max(0, n - 1));
    scroll_ = std::clamp(scroll_, 0, std::max(0, n - kVisibleRows));
    ScrollTo(scroll_, focus_);
    krow_ = std::clamp(krow_, 0, KeyRowCount() - 1);
    kscroll_ = std::clamp(kscroll_, 0, std::max(0, KeyRowCount() - kVisibleRows));
    ScrollTo(kscroll_, krow_);
    kslot_ = std::clamp(kslot_, 0, Slots(krow_) - 1);
    if (guide_) {
        gpart_ = std::clamp(gpart_, 0, int(guide_->parts.size()) - 1);
        const int rows = int(guide_->toc.size());
        gfocus_ = std::clamp(gfocus_, 0, std::max(0, rows - 1));
        gcscroll_ = std::clamp(gcscroll_, 0, std::max(0, rows - kGuideRows));
        if (gfocus_ < gcscroll_) gcscroll_ = gfocus_;
        if (gfocus_ >= gcscroll_ + kGuideRows) gcscroll_ = gfocus_ - kGuideRows + 1;
    }
}

int Menu::Slots(int row) const {
    if (row < 0 || row >= int(keys::kCount)) return 1;  // the reset row
    const keys::Map m = env_.keys_now ? env_.keys_now() : keys::Map{};
    return int(m.vk[row].size()) + 1;                   // the keys, then +
}

void Menu::Refresh() {
    SyncGuide();
    list_ = env_.settings ? env_.settings() : std::vector<cfg::Desc>();
    ach_ = env_.achievements ? env_.achievements() : std::vector<AchRow>();
    for (auto& v : items_) v.clear();
    const bool kb = env_.keyboard_on && env_.keyboard_on();
    bool linked = false;
    for (size_t i = 0; i < list_.size(); i++) {
        const cfg::Desc& d = list_[i];
        if (!IsLiveOn(env_.windows, d) || d.type == cfg::Type::String) continue;
        const int p = std::clamp(PageOf(d), 0, 2);
        const RowKind kind = d.type == cfg::Type::Bool ? RowKind::Bool : d.type == cfg::Type::Choice ? RowKind::Choice : RowKind::Slider;
        items_[p].push_back({kind, i, 0, 0});
        // a button row sits right under the setting it names
        for (size_t a = 0; a < env_.actions.size(); a++)
            if (env_.actions[a].after == std::string(d.section) + "." + d.key) items_[p].push_back({RowKind::Action, 0, 0, a});
        // the key list's door sits under the keyboard's own switches
        if (p == 1 && kb && !linked && std::strcmp(d.section, "keyboard") == 0 && std::strcmp(d.key, "player") == 0) {
            items_[1].push_back({RowKind::Link, 0, 0, 0});
            linked = true;
        }
    }
    if (kb && !linked) items_[1].push_back({RowKind::Link, 0, 0, 0});
    for (size_t i = 0; i < ach_.size(); i++) items_[3].push_back({RowKind::Achievement, 0, i, 0});
    pages_.clear();
    for (int p = 0; p < 4; p++)
        if (!items_[p].empty()) pages_.push_back({p, kPageNames[p]});
    if (guide_) pages_.push_back({kGuidePage, kPageNames[kGuidePage]});
    if (std::none_of(pages_.begin(), pages_.end(), [&](const PageView& v) { return v.id == page_; })) {
        page_ = pages_.empty() ? 0 : pages_[0].id;
        focus_ = scroll_ = 0;
    }
    if (!kb && keys_screen_) {  // the keyboard went off with the key list up
        keys_screen_ = false;
        StopCapture();
    }
    ClampFocus();
}

int Menu::ItemCount() const { return int(items_[page_].size()); }

int Menu::ChoiceIndex(const cfg::Desc& d) const {
    if (d.flag) return *d.flag ? 1 : 0;
    const bool numbers = NumberChoices(d);
    for (size_t i = 0; i < d.choices.size(); i++) {
        if (d.value) {
            const uint32_t want = numbers ? uint32_t(std::atoi(d.choices[i])) : uint32_t(i);
            if (*d.value == want) return int(i);
        } else if (d.text && *d.text == d.choices[i]) {
            return int(i);
        }
    }
    return -1;
}

void Menu::SetChoice(const cfg::Desc& d, int i) {
    if (i < 0 || size_t(i) >= d.choices.size()) return;
    if (d.flag) *d.flag = i != 0;
    else if (d.value) *d.value = NumberChoices(d) ? uint32_t(std::atoi(d.choices[size_t(i)])) : uint32_t(i);
    else if (d.text) *d.text = d.choices[size_t(i)];
}

void Menu::NotifyChanged(const cfg::Desc& d) {
    dirty_ = true;
    // another text size makes the part another height: the block at the top now is the one to have at the top once the painter has said how it lays out
    if (std::strcmp(d.section, "menu") == 0 && std::strcmp(d.key, "guide_text_size") == 0) {
        gpend_ = GuideTopBlock();
        glay_ok_ = false;
    }
    if (env_.setting_changed) env_.setting_changed(d);
}

Row Menu::ItemRow(int item) const {
    Row r;
    if (item < 0 || item >= ItemCount()) return r;
    const Item& it = items_[page_][size_t(item)];
    r.kind = it.kind;
    switch (it.kind) {
        case RowKind::Link:
            r.label = "Keyboard keys";
            r.help = "Change which keys press each button. Opens the key list.";
            return r;
        case RowKind::Action:
            r.label = env_.actions[it.act].label;
            r.help = env_.actions[it.act].help;
            return r;
        case RowKind::Achievement: {
            const AchRow& a = ach_[it.ach];
            r.label = a.title;
            r.help = a.desc;
            r.id = a.id;
            r.points = a.points;
            r.earned = a.earned;
            r.value = a.earned ? a.when : std::string();
            if (!a.earned && a.target) r.progress = std::to_string(std::min<uint64_t>(a.count, a.target)) + " / " + std::to_string(a.target);
            return r;
        }
        default: break;
    }
    const cfg::Desc& d = list_[it.desc];
    r.desc = &d;
    r.label = d.label ? d.label : "";
    r.help = d.help ? d.help : "";
    switch (it.kind) {
        case RowKind::Bool:
            r.on = d.flag && *d.flag;
            r.value = r.on ? "ON" : "OFF";
            break;
        case RowKind::Slider: {
            const int64_t v = SliderValue(d);
            r.fraction = d.max > d.min ? float(std::clamp(double(v - d.min) / double(d.max - d.min), 0.0, 1.0)) : 0.0f;
            if (d.type == cfg::Type::Float) {
                char b[32];
                std::snprintf(b, sizeof b, "%.2f", double(v) / 100.0);
                r.value = b;
            } else {
                r.value = std::to_string(v) + (d.unit ? d.unit : "");
            }
            break;
        }
        case RowKind::Choice: {
            const int cur = ChoiceIndex(d), offered = int(cfg::Offered(d));
            r.choice = cur;
            r.choices = offered;
            r.fraction = offered > 1 && cur >= 0 ? float(std::min(cur, offered - 1)) / float(offered - 1) : 0.0f;
            // a value this build does not offer (a settings file from another system) shows as it is, with a note
            r.value = cur >= offered ? ChoiceName(d, cur) + " (not available here)" : ChoiceName(d, cur);
            r.can_prev = cur > 0;
            r.can_next = cur < offered - 1;
            break;
        }
        default: break;
    }
    return r;
}

KeyRowView Menu::KeyRowAt(int row) const {
    KeyRowView v;
    if (row == int(keys::kCount)) {
        v.label = "Reset keys to defaults";
        v.reset = true;
        return v;
    }
    if (row < 0 || row > int(keys::kCount)) return v;
    const char* labels[keys::kCount];
    ActionLabels(labels);
    v.label = labels[row];
    const keys::Map m = env_.keys_now ? env_.keys_now() : keys::Map{};
    for (uint8_t vk : m.vk[row])
        if (const char* n = keys::NameOf(vk)) v.keys.push_back(n);
    return v;
}

CaptureView Menu::Capture(double now) const {
    CaptureView c;
    c.on = cap_.on;
    c.row = int(cap_.action);
    c.slot = cap_.slot;
    if (cap_.on) c.seconds_left = std::max(1, int(std::ceil(kCaptureSeconds - (now - cap_.since))));
    return c;
}

// ---- lifecycle and the transition ----

float Menu::Transition(double now) const {
    const float target = open_ ? 1.0f : 0.0f;
    const float moved = float(std::max(0.0, now - from_at_) / kTransitionSeconds);
    return target > from_ ? std::min(target, from_ + moved) : std::max(target, from_ - moved);
}

Result Menu::Open(double now, Source how) {
    if (open_) return {};
    from_ = Transition(now);
    from_at_ = now;
    open_ = true;
    source_ = how;
    StopCapture();
    dialog_ = Dialog::None;
    keys_screen_ = false;
    gcontents_ = false;
    ClearNote();
    Refresh();
    Result r = R(audio::MenuCue::Open);
    r.opened = true;
    return r;
}

Result Menu::FinishClose(double now) {
    SavePlace();
    from_ = Transition(now);
    from_at_ = now;
    open_ = false;
    StopCapture();
    dialog_ = Dialog::None;
    keys_screen_ = false;
    gcontents_ = false;
    ClearNote();
    Result r = R(audio::MenuCue::Close);
    r.closed = true;
    r.save = TakeDirty();
    return r;
}

Result Menu::Close(double now) { return open_ ? FinishClose(now) : Result{}; }

// ---- the settings pages ----

Result Menu::MoveFocus(int to) {
    if (to < 0 || to >= ItemCount()) return R(audio::MenuCue::Edge);
    ScrollTo(scroll_, to);
    focus_ = to;
    return R(audio::MenuCue::Move);
}

Result Menu::Change(int dir) {
    if (focus_ < 0 || focus_ >= ItemCount()) return R(audio::MenuCue::Edge);
    const Item it = items_[page_][size_t(focus_)];
    if (it.kind == RowKind::Link || it.kind == RowKind::Achievement || it.kind == RowKind::Action) return R(audio::MenuCue::Edge);
    const cfg::Desc d = list_[it.desc];  // a copy: Refresh replaces the list
    float level = 0;
    bool on = false;
    if (it.kind == RowKind::Bool) {
        if (!d.flag) return R(audio::MenuCue::Edge);
        *d.flag = !*d.flag;
        on = *d.flag;
    } else if (it.kind == RowKind::Choice) {
        const int cur = ChoiceIndex(d), offered = int(cfg::Offered(d));
        const int nv = cur < 0 ? (dir > 0 ? 0 : -1) : cur >= offered ? (dir < 0 ? offered - 1 : offered) : cur + dir;
        if (nv < 0 || nv >= offered) return R(audio::MenuCue::Edge);
        SetChoice(d, nv);
        level = float(nv) / float(std::max(1, offered - 1));
    } else {
        const int64_t cur = SliderValue(d), nv = std::clamp(cur + dir * SliderStep(d), d.min, d.max);
        if (nv == cur) return R(audio::MenuCue::Edge);
        if (d.type == cfg::Type::Float && d.real) *d.real = float(nv) / 100.0f;
        else if (d.value) *d.value = uint32_t(nv);
        else return R(audio::MenuCue::Edge);
        level = float(nv - d.min) / float(std::max<int64_t>(1, d.max - d.min));
    }
    NotifyChanged(d);
    Refresh();
    return it.kind == RowKind::Bool ? R(on ? audio::MenuCue::On : audio::MenuCue::Off) : R(audio::MenuCue::Adjust, level);
}

Result Menu::SetFraction(int item, float f) {
    if (item < 0 || item >= ItemCount() || items_[page_][size_t(item)].kind != RowKind::Slider) return {};
    const cfg::Desc d = list_[items_[page_][size_t(item)].desc];
    // a slider with a step of its own (Desc::step) takes only the values on it, a drag too
    const double reach = double(std::clamp(f, 0.0f, 1.0f)) * double(d.max - d.min);
    const int64_t cur = SliderValue(d),
                  nv = std::clamp<int64_t>(d.min + (d.step > 0 ? std::llround(reach / double(d.step)) * d.step : std::llround(reach)), d.min, d.max);
    focus_ = item;
    ScrollTo(scroll_, item);
    if (nv == cur) return {};
    if (d.type == cfg::Type::Float && d.real) *d.real = float(nv) / 100.0f;
    else if (d.value) *d.value = uint32_t(nv);
    else return {};
    NotifyChanged(d);
    Refresh();
    return R(audio::MenuCue::Adjust, float(nv - d.min) / float(std::max<int64_t>(1, d.max - d.min)));
}

Result Menu::Activate(double now) {
    if (focus_ < 0 || focus_ >= ItemCount()) return {};
    const Item it = items_[page_][size_t(focus_)];
    switch (it.kind) {
        case RowKind::Link:
            keys_screen_ = true;
            krow_ = kslot_ = kscroll_ = 0;
            ClearNote();
            return R(audio::MenuCue::Select);
        case RowKind::Achievement: return R(audio::MenuCue::Select);
        case RowKind::Action: {  // a button: it changes no setting, so nothing to save
            const ActionRow& a = env_.actions[it.act];
            const ActionResult res = a.run ? a.run() : ActionResult{};
            if (!res.note.empty()) SetNote(res.note, res.bad, now);
            return R(res.bad ? audio::MenuCue::Edge : audio::MenuCue::Select);
        }
        case RowKind::Choice: {  // a choice goes round: the last is followed by the first
            const cfg::Desc d = list_[it.desc];
            const int cur = ChoiceIndex(d), offered = int(cfg::Offered(d));
            if (offered < 1) return R(audio::MenuCue::Edge);
            const int nv = cur < 0 || cur + 1 >= offered ? 0 : cur + 1;
            SetChoice(d, nv);
            NotifyChanged(d);
            Refresh();
            return R(audio::MenuCue::Adjust, float(nv) / float(std::max(1, offered - 1)));
        }
        default: return Change(1);
    }
}

Result Menu::GoPageId(int id) {
    if (page_ == kGuidePage && id != page_) SavePlace();
    gcontents_ = false;
    page_ = id;
    focus_ = scroll_ = 0;
    keys_screen_ = false;
    StopCapture();
    ClearNote();
    return R(audio::MenuCue::Page);
}

Result Menu::GoPage(int delta) {
    const int n = int(pages_.size());
    if (n < 2) return R(audio::MenuCue::Edge);
    int at = 0;
    for (int i = 0; i < n; i++)
        if (pages_[size_t(i)].id == page_) at = i;
    return GoPageId(pages_[size_t((at + delta % n + n) % n)].id);
}

Result Menu::ListPress(Button b, double now) {
    switch (b) {
        case Button::Up: return MoveFocus(focus_ - 1);
        case Button::Down: return MoveFocus(focus_ + 1);
        case Button::Left: return Change(-1);
        case Button::Right: return Change(1);
        case Button::Accept: return Activate(now);
        case Button::PagePrev: return GoPage(-1);
        case Button::PageNext: return GoPage(1);
        case Button::Back:
        case Button::Menu: return FinishClose(now);
        case Button::Quit:
            dialog_ = Dialog::Quit;
            dialog_sel_ = 1;
            return R(audio::MenuCue::Dialog);
        case Button::Remove:
        case Button::ScreenPrev:
        case Button::ScreenNext: break;
    }
    return {};
}

// ---- the keyboard keys screen ----

Result Menu::KeyRow(int to) {
    if (to < 0 || to >= KeyRowCount()) return R(audio::MenuCue::Edge);
    ScrollTo(kscroll_, to);
    krow_ = to;
    kslot_ = std::min(kslot_, Slots(to) - 1);
    return R(audio::MenuCue::Move);
}

Result Menu::KeySlot(int to) {
    if (to < 0 || to >= Slots(krow_)) return R(audio::MenuCue::Edge);
    kslot_ = to;
    return R(audio::MenuCue::Move);
}

Result Menu::StartCapture(int row, int slot, double now) {
    cap_ = {true, uint32_t(row), slot, now};
    ClearNote();
    return R(audio::MenuCue::Listen);
}

Result Menu::KeyActivate(double now) {
    if (krow_ == int(keys::kCount)) {
        dialog_ = Dialog::Reset;
        dialog_sel_ = 1;
        return R(audio::MenuCue::Dialog);
    }
    return StartCapture(krow_, kslot_, now);
}

Result Menu::KeyRemove(double now) {
    if (krow_ >= int(keys::kCount)) return R(audio::MenuCue::Edge);
    keys::Map m = env_.keys_now ? env_.keys_now() : keys::Map{};
    if (kslot_ >= int(m.vk[krow_].size())) return R(audio::MenuCue::Edge);
    const char* name = keys::NameOf(m.vk[krow_][size_t(kslot_)]);
    const std::string was = name ? name : "That key";
    const char* labels[keys::kCount];
    ActionLabels(labels);
    const keys::Outcome o = keys::Remove(m, keys::Action(krow_), kslot_);
    if (!o.ok) return R(audio::MenuCue::Edge);
    if (env_.keys_apply) env_.keys_apply(m, o);
    dirty_ = dirty_ || o.touched;
    kslot_ = std::min(kslot_, int(m.vk[krow_].size()));
    SetNote(was + " no longer presses " + labels[krow_] + ".", false, now);  // keys::Remove has no line of its own
    return R(audio::MenuCue::Off);
}

Result Menu::KeysPress(Button b, double now) {
    switch (b) {
        case Button::Up: return KeyRow(krow_ - 1);
        case Button::Down: return KeyRow(krow_ + 1);
        case Button::Left: return KeySlot(kslot_ - 1);
        case Button::Right: return KeySlot(kslot_ + 1);
        case Button::Accept: return KeyActivate(now);
        case Button::Remove: return KeyRemove(now);
        case Button::Back:
            keys_screen_ = false;
            ClearNote();
            return R(audio::MenuCue::Off);
        case Button::PagePrev: return GoPage(-1);
        case Button::PageNext: return GoPage(1);
        case Button::Menu: return FinishClose(now);
        case Button::Quit:
            dialog_ = Dialog::Quit;
            dialog_sel_ = 1;
            return R(audio::MenuCue::Dialog);
        case Button::ScreenPrev:
        case Button::ScreenNext: break;
    }
    return {};
}

Result Menu::KeyDown(uint32_t vk, bool repeat, double now) {
    Result r;
    if (!open_ || !cap_.on) return r;  // not waiting: the press is the game's and the hotkeys' as ever
    r.consumed = true;
    source_ = Source::Key;
    if (repeat) return r;  // a key held down since before the wait, or since the press
    if (vk == kF10) {      // F10 cancels, and does not also close the menu
        StopCapture();
        ClearNote();
        r.sound = S(audio::MenuCue::Off);
        return r;
    }
    const char* labels[keys::kCount];
    ActionLabels(labels);
    keys::Map m = env_.keys_now ? env_.keys_now() : keys::Map{};
    const int row = int(cap_.action), slot = cap_.slot;
    const keys::Outcome o = keys::Bind(m, keys::Action(cap_.action), slot, vk, labels, !env_.windows);
    StopCapture();
    if (!o.ok) {
        SetNote(o.message, true, now);
        r.sound = S(audio::MenuCue::Edge);
        return r;
    }
    if (o.touched) {
        if (env_.keys_apply) env_.keys_apply(m, o);
        dirty_ = true;
    }
    SetNote(o.message, false, now);
    kslot_ = std::min(slot, int(m.vk[row].size()));
    last_bind_ = now;
    r.sound = S(audio::MenuCue::Bound);
    return r;
}

Result Menu::Tick(double now) {
    if (open_ && cap_.on && now - cap_.since >= kCaptureSeconds) {
        StopCapture();
        SetNote("Nothing was pressed, so the key stays as it was.", false, now);
        return R(audio::MenuCue::Off);
    }
    return {};
}

// ---- the questions ----

Result Menu::AnswerDialog(bool yes, double now) {
    const Dialog d = dialog_;
    if (d == Dialog::None) return {};
    if (!yes) {
        dialog_ = Dialog::None;
        return R(audio::MenuCue::Off);
    }
    if (d == Dialog::Quit) {  // the menu stays up while the program ends
        SavePlace();
        Result r = R(audio::MenuCue::Close);
        r.quit_game = true;
        r.save = TakeDirty();
        return r;
    }
    dialog_ = Dialog::None;
    std::string defaults[keys::kCount];
    for (uint32_t a = 0; a < keys::kCount; a++) defaults[a] = env_.default_keys ? env_.default_keys(a) : std::string(keys::kDefaults[a]);
    keys::Map m = env_.keys_now ? env_.keys_now() : keys::Map{};
    const keys::Outcome o = keys::Reset(m, defaults);
    if (o.touched) {
        if (env_.keys_apply) env_.keys_apply(m, o);
        dirty_ = true;
    }
    StopCapture();
    SetNote(o.message, false, now);
    kslot_ = 0;
    return R(audio::MenuCue::Bound);
}

// ---- events ----

Result Menu::Press(Button b, Source s, double now) {
    if (!open_) return {};
    source_ = s;
    if (cap_.on) {  // waiting for a key: B ends it, F10 ends it (Start closes the menu, as before); the rest is not read
        if (b == Button::Back || (b == Button::Menu && s != Source::Pad)) {
            StopCapture();
            ClearNote();
            return R(audio::MenuCue::Off);
        }
        return b == Button::Menu ? FinishClose(now) : Result{};
    }
    if (dialog_ != Dialog::None) {
        switch (b) {
            case Button::Left:
            case Button::Right:
                dialog_sel_ = 1 - dialog_sel_;
                return R(audio::MenuCue::Move);
            case Button::Accept: return AnswerDialog(dialog_sel_ == 0, now);
            case Button::Back: return AnswerDialog(false, now);
            case Button::Menu: return FinishClose(now);
            default: return {};
        }
    }
    if (page_ == kGuidePage) return GuidePress(b, now);
    return keys_screen_ ? KeysPress(b, now) : ListPress(b, now);
}

Result Menu::PickRow(int item, double now) {
    if (open_ && page_ == kGuidePage && dialog_ == Dialog::None) return GuidePick(item, now);
    if (!open_ || keys_screen_ || dialog_ != Dialog::None || item < 0 || item >= ItemCount()) return {};
    source_ = Source::Mouse;
    if (item != focus_) {
        focus_ = item;
        ScrollTo(scroll_, item);
        return R(audio::MenuCue::Move);
    }
    return items_[page_][size_t(item)].kind == RowKind::Slider ? Result{} : Activate(now);
}

Result Menu::DragSlider(int item, float fraction, double now) {
    (void)now;
    if (!open_ || keys_screen_ || dialog_ != Dialog::None) return {};
    source_ = Source::Mouse;
    return SetFraction(item, fraction);
}

Result Menu::PickPage(int page_id, double now) {
    (void)now;
    if (!open_ || dialog_ != Dialog::None) return {};
    source_ = Source::Mouse;
    if (std::none_of(pages_.begin(), pages_.end(), [&](const PageView& v) { return v.id == page_id; })) return {};
    if (page_id == page_ && !keys_screen_) return {};
    return GoPageId(page_id);
}

Result Menu::PickSlot(int row, int slot, double now) {
    if (!open_ || !keys_screen_ || cap_.on || dialog_ != Dialog::None) return {};
    source_ = Source::Mouse;
    if (now - last_bind_ < kBindGuardSeconds) return {};
    if (row < 0 || row >= KeyRowCount() || slot < 0 || slot >= Slots(row)) return {};
    krow_ = row;
    kslot_ = slot;
    ScrollTo(kscroll_, row);
    return KeyActivate(now);
}

Result Menu::Scroll(int rows, double now) {
    if (!open_ || cap_.on || dialog_ != Dialog::None || rows == 0) return {};
    source_ = Source::Mouse;
    if (page_ == kGuidePage) {
        if (!guide_) return {};
        if (!gcontents_) return GuideScrollTo(gtarget_ + float(rows) * GuideLine(), now, true);
        const int n = int(guide_->toc.size()), to = std::clamp(gcscroll_ + rows, 0, std::max(0, n - kGuideRows));
        if (to == gcscroll_) return {};
        gcscroll_ = to;
        gfocus_ = std::clamp(gfocus_, gcscroll_, gcscroll_ + kGuideRows - 1);
        return R(audio::MenuCue::Move);
    }
    int& scroll = keys_screen_ ? kscroll_ : scroll_;
    const int count = keys_screen_ ? KeyRowCount() : ItemCount();
    const int to = std::clamp(scroll + rows, 0, std::max(0, count - kVisibleRows));
    if (to == scroll) return {};
    scroll = to;
    if (keys_screen_) {
        krow_ = std::clamp(krow_, scroll, scroll + kVisibleRows - 1);
        kslot_ = std::min(kslot_, Slots(krow_) - 1);
    } else {
        focus_ = std::clamp(focus_, scroll, scroll + kVisibleRows - 1);
    }
    return R(audio::MenuCue::Move);
}

Result Menu::RemoveSlot(int row, int slot, double now) {
    if (!open_ || !keys_screen_ || cap_.on || dialog_ != Dialog::None) return {};
    source_ = Source::Mouse;
    if (now - last_bind_ < kBindGuardSeconds) return {};
    if (row < 0 || row >= int(keys::kCount) || slot < 0 || slot >= Slots(row) - 1) return {};  // the last slot is the +
    krow_ = row;
    kslot_ = slot;
    ScrollTo(kscroll_, row);
    return KeyRemove(now);
}

Result Menu::PickDialog(bool yes, double now) {
    if (!open_ || dialog_ == Dialog::None) return {};
    source_ = Source::Mouse;
    dialog_sel_ = yes ? 0 : 1;
    return AnswerDialog(yes, now);
}

// ---- the sounds button ----

namespace {
const cfg::Desc* SoundsDesc(const std::vector<cfg::Desc>& list) {
    for (const cfg::Desc& d : list)
        if (d.flag && d.type == cfg::Type::Bool && std::strcmp(d.section, "audio") == 0 && std::strcmp(d.key, "menu_sounds") == 0) return &d;
    return nullptr;
}
}  // namespace

bool Menu::HasSoundsSwitch() const { return SoundsDesc(list_) != nullptr; }

bool Menu::SoundsOn() const {
    const cfg::Desc* d = SoundsDesc(list_);
    return d && *d->flag;
}

Result Menu::ToggleSounds(double now) {
    (void)now;
    if (!open_ || dialog_ != Dialog::None) return {};
    const cfg::Desc* found = SoundsDesc(list_);
    if (!found) return {};
    source_ = Source::Mouse;
    const cfg::Desc d = *found;  // a copy: Refresh replaces the list
    *d.flag = !*d.flag;
    NotifyChanged(d);
    Refresh();
    return R(*d.flag ? audio::MenuCue::On : audio::MenuCue::Off);  // R asks the setting as it is now: turned off, it is silent
}

// ---- the Guide page ----

namespace {
constexpr float kDefaultLine = 27;  // a line of text when the painter has not said (design units)
const char kArrow[] = "\xE2\x86\x92";
}  // namespace

// the guide the game has now: the first time one is seen (and when it changes) your place is read, so that the page opens where the last read stopped
void Menu::SyncGuide() {
    std::shared_ptr<const guide::Doc> g = env_.guide ? env_.guide() : nullptr;
    if (g && g->parts.empty()) g = nullptr;
    if (g == guide_) return;
    guide_ = g;
    gpart_ = 0;
    gcontents_ = false;
    gfocus_ = gcscroll_ = 0;
    gtarget_ = gfrom_ = 0;
    gfrom_at_ = 0;
    glay_ok_ = false;
    gpend_ = -1;
    gtop_ = 0;
    gsaved_.clear();
    if (!guide_) return;
    guide::Place place;
    int block = 0;
    if (env_.guide_place && guide::ParsePlace(env_.guide_place(), place)) {
        const int part = guide::PartOf(*guide_, place);
        if (part >= 0) {
            gpart_ = part;
            block = place.block;
        }
    }
    gtop_ = block;
    gpend_ = block > 0 ? block : -1;
    gsaved_ = guide::FormatPlace(guide::PlaceOf(*guide_, gpart_, block));
}

void Menu::SavePlace() {
    if (!guide_ || !env_.guide_place_save) return;
    const std::string text = guide::FormatPlace(guide::PlaceOf(*guide_, gpart_, GuideTopBlock()));
    if (text == gsaved_) return;
    gsaved_ = text;
    env_.guide_place_save(text);
}

int Menu::GuideTextSize() const {
    for (const cfg::Desc& d : list_)
        if (d.value && std::strcmp(d.section, "menu") == 0 && std::strcmp(d.key, "guide_text_size") == 0) return std::clamp(int(*d.value), 0, 2);
    return 1;
}

bool Menu::GuideReading() const { return open_ && guide_ && page_ == kGuidePage && !gcontents_ && dialog_ == Dialog::None && !cap_.on; }

Button Menu::SpaceButton(bool shift) const { return GuideReading() ? (shift ? Button::ScreenPrev : Button::ScreenNext) : Button::Accept; }

float Menu::GuideScroll(double now) const {
    const float k = 1.0f - std::exp(-float(std::max(0.0, now - gfrom_at_)) / float(kGuideEaseSeconds));
    return gfrom_ + (gtarget_ - gfrom_) * k;
}

float Menu::GuideMax() const { return glay_ok_ ? std::max(0.0f, glay_.content - glay_.view) : 0.0f; }
float Menu::GuideLine() const { return glay_ok_ && glay_.line > 0 ? glay_.line : kDefaultLine; }

int Menu::GuideTopBlock() const {
    if (!glay_ok_ || glay_.blocks.empty()) return gpend_ >= 0 ? gpend_ : gtop_;
    int top = 0;
    for (size_t i = 0; i < glay_.blocks.size(); i++)
        if (glay_.blocks[i] <= gtarget_ + 1.0f) top = int(i);
    return top;
}

void Menu::SetGuideLayout(const GuideLayout& l, double now) {
    if (!guide_ || l.part != gpart_ || l.size != GuideTextSize()) return;
    glay_ = l;
    glay_ok_ = true;
    if (gpend_ >= 0) {  // a place restored, or a text size changed: the block that was at the top goes there again
        const float at = glay_.blocks.empty() ? 0.0f : glay_.blocks[size_t(std::clamp(gpend_, 0, int(glay_.blocks.size()) - 1))];
        gpend_ = -1;
        gtarget_ = gfrom_ = std::clamp(at, 0.0f, GuideMax());
        gfrom_at_ = now;
        return;
    }
    gtarget_ = std::clamp(gtarget_, 0.0f, GuideMax());
    gfrom_ = std::clamp(gfrom_, 0.0f, GuideMax());
}

void Menu::GuideMoveTo(float target, double now) {
    gfrom_ = GuideScroll(now);
    gfrom_at_ = now;
    gtarget_ = std::clamp(target, 0.0f, GuideMax());
}

Result Menu::GuideScrollTo(float target, double now, bool sound) {
    if (!glay_ok_) return {};
    const float to = std::clamp(target, 0.0f, GuideMax());
    if (std::fabs(to - gtarget_) < 0.01f) return sound ? R(audio::MenuCue::Edge) : Result{};
    GuideMoveTo(to, now);
    return sound ? R(audio::MenuCue::Move) : Result{};
}

Result Menu::GuideScrollBy(float px, Source s, double now) {
    if (!GuideReading() || px == 0) return {};
    source_ = s;
    return GuideScrollTo(gtarget_ + px, now, false);
}

Result Menu::GoPart(int to, audio::MenuCue cue) {
    if (!guide_ || to < 0 || to >= int(guide_->parts.size())) return R(audio::MenuCue::Edge);
    gcontents_ = false;
    if (to != gpart_) {
        gpart_ = to;
        gtarget_ = gfrom_ = 0;
        glay_ok_ = false;
        gpend_ = -1;
        gtop_ = 0;
        SavePlace();
    }
    return R(cue);
}

Result Menu::PickGuidePart(int part, double now) {
    (void)now;
    if (!open_ || page_ != kGuidePage || dialog_ != Dialog::None || !guide_ || part < 0 || part >= int(guide_->parts.size())) return {};
    source_ = Source::Mouse;
    if (part == gpart_ && !gcontents_) return {};
    return GoPart(part, audio::MenuCue::Page);
}

// the row of the contents that holds the part being read
int Menu::GuideEntryOfPart() const {
    const int heading = guide_->parts[size_t(gpart_)].heading;
    for (size_t i = 0; i < guide_->toc.size(); i++)
        if (guide_->toc[i].heading == heading) return int(i);
    return 0;
}

Result Menu::GuideOpenContents() {
    gcontents_ = true;
    gfocus_ = GuideEntryOfPart();
    gcscroll_ = std::clamp(gfocus_ - kGuideRows / 2, 0, std::max(0, int(guide_->toc.size()) - kGuideRows));
    ClearNote();
    return R(audio::MenuCue::Select);
}

// the focused row of the contents is read (the part being read again: just back to the reader, as it was)
Result Menu::GuideOpenEntry(double now) {
    (void)now;
    const int part = guide_->toc[size_t(gfocus_)].part;
    if (part == gpart_) {
        gcontents_ = false;
        return R(audio::MenuCue::Select);
    }
    return GoPart(part, audio::MenuCue::Select);
}

Result Menu::GuidePick(int row, double now) {
    if (!guide_ || !gcontents_ || row < 0 || row >= int(guide_->toc.size())) return {};
    source_ = Source::Mouse;
    if (row != gfocus_) {
        gfocus_ = row;
        if (gfocus_ < gcscroll_) gcscroll_ = gfocus_;
        if (gfocus_ >= gcscroll_ + kGuideRows) gcscroll_ = gfocus_ - kGuideRows + 1;
        return R(audio::MenuCue::Move);
    }
    return GuideOpenEntry(now);
}

Result Menu::GuideContentsPress(Button b, double now) {
    const int n = int(guide_->toc.size());
    switch (b) {
        case Button::Up:
        case Button::Down: {
            const int to = gfocus_ + (b == Button::Up ? -1 : 1);
            if (to < 0 || to >= n) return R(audio::MenuCue::Edge);
            gfocus_ = to;
            if (gfocus_ < gcscroll_) gcscroll_ = gfocus_;
            if (gfocus_ >= gcscroll_ + kGuideRows) gcscroll_ = gfocus_ - kGuideRows + 1;
            return R(audio::MenuCue::Move);
        }
        case Button::Accept: return GuideOpenEntry(now);
        case Button::Remove:
        case Button::Back:
            gcontents_ = false;
            return R(audio::MenuCue::Off);
        default: return {};
    }
}

Result Menu::GuidePress(Button b, double now) {
    if (!guide_) return {};
    switch (b) {
        case Button::PagePrev: return GoPage(-1);
        case Button::PageNext: return GoPage(1);
        case Button::Menu: return FinishClose(now);
        case Button::Quit:
            dialog_ = Dialog::Quit;
            dialog_sel_ = 1;
            return R(audio::MenuCue::Dialog);
        default: break;
    }
    if (gcontents_) return GuideContentsPress(b, now);
    const float line = GuideLine(), screen = std::max(line, glay_.view - line);
    switch (b) {
        case Button::Up: return GuideScrollTo(gtarget_ - float(kGuideLines) * line, now, true);
        case Button::Down: return GuideScrollTo(gtarget_ + float(kGuideLines) * line, now, true);
        case Button::ScreenPrev: return GuideScrollTo(gtarget_ - screen, now, true);
        case Button::ScreenNext: return GuideScrollTo(gtarget_ + screen, now, true);
        case Button::Left: return GoPart(gpart_ - 1, audio::MenuCue::Page);
        case Button::Right: return GoPart(gpart_ + 1, audio::MenuCue::Page);
        case Button::Remove: return GuideOpenContents();
        case Button::Back: return FinishClose(now);
        default: return {};
    }
}

bool Menu::MoreAbove() const {
    if (page_ == kGuidePage) return guide_ && (gcontents_ ? gcscroll_ > 0 : glay_ok_ && gtarget_ > 0.5f);
    return (keys_screen_ ? kscroll_ : scroll_) > 0;
}

bool Menu::MoreBelow() const {
    if (page_ == kGuidePage) return guide_ && (gcontents_ ? gcscroll_ + kGuideRows < int(guide_->toc.size()) : glay_ok_ && gtarget_ < GuideMax() - 0.5f);
    return (keys_screen_ ? kscroll_ : scroll_) + kVisibleRows < (keys_screen_ ? KeyRowCount() : ItemCount());
}

GuideReaderView Menu::GuideReader() const {
    GuideReaderView r;
    if (!guide_) return r;
    const int p = gpart_;
    r.part = &guide_->parts[size_t(p)];
    r.crumb = guide_->Crumb(p);
    const std::pair<int, int> range = guide_->Section(p);
    r.part_of = "PART " + std::to_string(p - range.first + 1) + " OF " + std::to_string(range.second - range.first + 1);
    if (glay_ok_ && !MoreBelow()) {
        if (p + 1 < int(guide_->parts.size())) {
            r.next = "NEXT  \xE2\x96\xB6  " + guide_->PartName(p + 1) + "  " + kArrow;
            r.next_part = p + 1;
        } else {
            r.next = "END OF THE GUIDE";
        }
    }
    return r;
}

GuideSideView Menu::GuideSide() const {
    GuideSideView v;
    if (!guide_) return v;
    const bool pad = source_ == Source::Pad;
    // the contents shows the section of the row with the focus; the reader, the one being read
    const int p = gcontents_ ? guide_->toc[size_t(gfocus_)].part : gpart_;
    v.title = guide_->SectionTitle(p);
    v.facts = guide_->Facts(p);
    const std::pair<int, int> range = guide_->Section(p);
    for (int i = range.first; i <= range.second; i++) v.parts.push_back({guide_->parts[size_t(i)].title, i, i == gpart_});
    if (gcontents_) {
        v.kicker = "CONTENTS  \xC2\xB7  " + std::to_string(gfocus_ + 1) + " OF " + std::to_string(guide_->toc.size());
        v.foot = std::string(pad ? "A" : "ENTER") + "  OPENS IT  \xC2\xB7  " + (pad ? "B" : "ESC") + "  BACK TO THE GUIDE";
    } else {
        v.kicker = guide_->author.empty() ? "GUIDE" : "GUIDE  \xC2\xB7  BY " + guide::Upper(guide_->author);
        v.foot = "\xE2\x86\x90 \xE2\x86\x92  PARTS  \xC2\xB7  X  CONTENTS";
        if (gpart_ + 1 < int(guide_->parts.size())) v.foot_next = "NEXT  \xE2\x96\xB6  " + guide_->PartName(gpart_ + 1);
    }
    return v;
}

std::string Menu::GuideCredit() const { return guide_ ? guide_->Credit() : std::string(); }

int Menu::GuideRowCount() const { return guide_ ? int(guide_->toc.size()) : 0; }

GuideRowView Menu::GuideRowAt(int row) const {
    GuideRowView v;
    if (!guide_ || row < 0 || row >= int(guide_->toc.size())) return v;
    const guide::Entry& e = guide_->toc[size_t(row)];
    v.label = e.title;
    v.level = e.level;
    v.here = e.heading == guide_->parts[size_t(gpart_)].heading;
    return v;
}

// ---- hints and the side panel ----

std::vector<Hint> Menu::Hints() const {
    const bool pad = source_ == Source::Pad;
    const Hint accept = {pad ? "A" : "Enter", ""}, back = {pad ? "B" : "Esc", ""}, remove = {pad ? "X" : "X", ""}, quit = {"Y", ""},
               pages = {pad ? "LB/RB" : "Q / E", "Pages"};
    auto h = [](Hint g, const char* text) {
        g.text = text;
        return g;
    };
    if (cap_.on) return {pad ? h({"B", ""}, "Cancel") : h({"F10", ""}, "Cancel")};
    if (dialog_ != Dialog::None) return {h(accept, "Choose"), h(back, "Cancel")};
    std::vector<Hint> out;
    if (page_ == kGuidePage) {
        if (gcontents_) {
            out = {h(accept, "Open"), h(back, "Back to the guide")};
        } else {
            out = {h({"\xE2\x86\x91\xE2\x86\x93", ""}, "Scroll"), h({pad ? "LT/RT" : "Space", ""}, "A screen"), h({"\xE2\x86\x90\xE2\x86\x92", ""}, "Previous / next part"),
                   h(remove, "Contents"), h(back, "Back to the game")};
        }
        if (pages_.size() > 1) out.push_back(pages);
        return out;
    }
    if (keys_screen_) {
        out = {h(accept, krow_ == int(keys::kCount) ? "Reset" : "Change"), h(remove, "Remove"), h(back, "Back to Controls")};
    } else {
        out = {h(accept, "Select"), h(back, "Back to the game"), h(quit, "Quit the game")};
    }
    if (pages_.size() > 1) out.push_back(pages);
    return out;
}

Panel Menu::Info() const {
    const bool pad = source_ == Source::Pad;
    const std::string A = pad ? "A" : "ENTER";
    Panel p;
    if (keys_screen_) {
        const char* labels[keys::kCount];
        ActionLabels(labels);
        const bool reset = krow_ == int(keys::kCount);
        const KeyRowView v = KeyRowAt(krow_);
        p.label = reset ? "Reset keys to defaults" : labels[krow_];
        const std::string a = pad ? "A" : "Enter";
        if (reset) p.help = "Puts every key back the way the game started.";
        else if (!v.keys.empty()) p.help = "Pressed by " + Join(v.keys) + ". Choose a key and press " + a + " to change it, or + to add another.";
        else p.help = "No key presses this. Choose + and press " + a + " to add one.";
        p.kicker = "CONTROLS  \xE2\x80\xBA  KEYBOARD KEYS  \xC2\xB7  " + std::to_string(krow_ + 1) + " OF " + std::to_string(KeyRowCount());
        p.foot = cap_.on ? "PRESS THE KEY OR MOUSE BUTTON TO USE  \xC2\xB7  F10 OR B CANCELS"
                         : "\xE2\x86\x90 \xE2\x86\x92  CHOOSE A KEY  \xC2\xB7  " + A + " CHANGE  \xC2\xB7  X REMOVE";
        return p;
    }
    if (page_ == kGuidePage) {
        const GuideSideView v = GuideSide();
        p.label = v.title;
        p.kicker = v.kicker;
        p.foot = v.foot;
        p.foot_next = v.foot_next;
        return p;
    }
    const Row r = ItemRow(focus_);
    p.label = r.label;
    p.help = r.help;
    if (page_ == 3) {
        if (!env_.achievements_credit.empty()) p.help += (p.help.empty() ? "" : "\n") + env_.achievements_credit;
        int earned = 0;
        for (const AchRow& a : ach_) earned += a.earned;
        p.kicker = std::to_string(earned) + " OF " + std::to_string(ach_.size()) + " EARNED";
        const std::string points = r.points ? "  \xC2\xB7  " + std::to_string(r.points) + (r.points == 1 ? " POINT" : " POINTS") : std::string();
        p.foot = r.earned ? "EARNED" + points + (r.value.empty() ? std::string() : "  \xC2\xB7  " + r.value)
                          : "NOT EARNED YET" + points + (r.progress.empty() ? std::string() : "  \xC2\xB7  " + r.progress);
        return p;
    }
    p.kicker = std::string(kPageNames[page_]) + "  \xC2\xB7  " + std::to_string(focus_ + 1) + " OF " + std::to_string(ItemCount());
    p.foot = r.kind == RowKind::Link ? A + "  OPENS THE KEY LIST"
           : r.kind == RowKind::Action ? A + "  DOES IT NOW"
           : r.kind == RowKind::Bool ? "TAKES EFFECT AT ONCE"
                                     : "\xE2\x86\x90 \xE2\x86\x92  CHANGE   \xC2\xB7   TAKES EFFECT AT ONCE";
    return p;
}

}  // namespace app::menu
