// The in-game menu's state and rules (menu_model.h). No window, no ImGui, no clock: the check (tools/checks/menu_model_check.cpp) drives it with
// scripted events and times. The behaviour is that of the approved mock's script (~/Projects/Buffy-steps/menu-look/spec/mock.dc.html);
// where the game's own code differs from the mock (key rules, the settings' types and ranges), the game's wins.
#include "app/menu_model.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <cstring>

namespace app::menu {

namespace {

const char* const kPageNames[4] = {"PICTURE", "CONTROLS", "GAME", "ACHIEVEMENTS"};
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
}

int Menu::Slots(int row) const {
    if (row < 0 || row >= int(keys::kCount)) return 1;  // the reset row
    const keys::Map m = env_.keys_now ? env_.keys_now() : keys::Map{};
    return int(m.vk[row].size()) + 1;                   // the keys, then +
}

void Menu::Refresh() {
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
    ClearNote();
    Refresh();
    Result r = R(audio::MenuCue::Open);
    r.opened = true;
    return r;
}

Result Menu::FinishClose(double now) {
    from_ = Transition(now);
    from_at_ = now;
    open_ = false;
    StopCapture();
    dialog_ = Dialog::None;
    keys_screen_ = false;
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
        case Button::Remove: break;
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
    return keys_screen_ ? KeysPress(b, now) : ListPress(b, now);
}

Result Menu::PickRow(int item, double now) {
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
    (void)now;
    if (!open_ || cap_.on || dialog_ != Dialog::None || rows == 0) return {};
    source_ = Source::Mouse;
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
    const Row r = ItemRow(focus_);
    p.label = r.label;
    p.help = r.help;
    if (page_ == 3) {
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
