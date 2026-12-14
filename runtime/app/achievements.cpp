// Achievements: the game says what each one is (GameInfo::achievements) and when one is earned (ach::Unlock); this
// keeps them in achievements.txt beside the log (the launcher shows the list from it), shows a note in the corner
// when one is earned ([achievements] notify), and lists them on the in-game menu's Achievements page.
//
// A launcher watching the game (LauncherShowsNotes) shows the note instead. So does RecompLauncher when it has asked for it (Recomp
// Achievements, below), except in a full screen game on the Mac, where its pop-up cannot show: then the game's own note stays (app/achievement_notes.h).
//
// Recomp Achievements: when RecompLauncher starts the game it sets RL_SESSION, and each game process connects (Connect) and sends it
// every achievement the game earns as an event named by its id, once for each id in a process, even one earned before (so what was earned
// before the launcher knew the game reaches it the next time it is earned in play). Every level is a new process, which connects anew.
// Casual says unlocks can no longer count as Ranked (a cheat code, a testing switch); it is carried to the next process in the
// environment, as the notes are, and sent again when that one connects.
//
// achievements.txt, rewritten whenever something changes:
//   [unlocked]  id = 2026-10-16 01:23    (local time it was earned)
//   [counters]  name = 123               (running totals a game keeps, such as enemies defeated)
//   [list]      id = title | description (every achievement, for the launcher, in the game's order)
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cerrno>
#include <cstdio>
#include <ctime>
#include <deque>
#include <fstream>
#include <map>
#include <mutex>
#include <cstdlib>
#include <set>
#include <string>
#include <thread>
#include <vector>

#ifndef _WIN32
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

#include <imgui.h>

#include "app/achievement_notes.h"
#include "app/app.h"
#include "core/log.h"

#ifdef XBE_RL_ACHIEVEMENTS
#include "rl_achievements.h"
#endif

namespace ach {

namespace {

std::mutex g_lock;
bool g_loaded = false;
std::map<std::string, std::string> g_unlocked;  // id -> when
std::map<std::string, uint64_t> g_counters;
struct Toast {
    std::string id, title, desc;
    double shown = -1;  // ImGui time it went up, -1 not yet
    bool test = false;  // the menu's test note: shown whoever else shows notes, never carried to the next process
};
std::deque<Toast> g_toasts;

// Recomp Achievements
std::atomic<bool> g_connected{false};   // connected to RecompLauncher in this process
std::set<std::string> g_sent;           // the ids whose event has gone in this process (once each: Unlock is called on every kill)
std::vector<std::string> g_casual;      // the reasons unlocks are Casual, in the order they came
size_t g_casual_sent = 0;               // how many of them the launcher has

// Notes still up when the game restarts itself for a level go to the next process in the environment, or one earned by
// finishing a level would never be seen.
constexpr const char* kCarriedNotes = "XBE_ACHIEVEMENT_NOTES";

// The same for the reasons unlocks are Casual in (Recomp Achievements), comma separated: set only by a call to Casual in a game that
// RecompLauncher started
constexpr const char* kCarriedCasual = "XBE_ACHIEVEMENT_CASUAL";

void SetEnv(const char* name, const char* value) {
#ifdef _WIN32
    SetEnvironmentVariableA(name, value);
#else
    if (value) setenv(name, value, 1);
    else unsetenv(name);
#endif
}

void SetCarriedNotes(const char* ids) { SetEnv(kCarriedNotes, ids); }

// started by RecompLauncher (it names the channel in RL_SESSION): the only start in which any of the Recomp Achievements code runs
bool Launched() {
    static const bool launched = [] {
        const char* session = std::getenv("RL_SESSION");
        return session && *session;
    }();
    return launched;
}

// RecompLauncher asked the game to hide its own note, because the launcher shows one (known a frame or so after the connection)
bool QuietNotes() {
#ifdef XBE_RL_ACHIEVEMENTS
    return g_connected && rl_ach_quiet_toasts() != 0;
#else
    return false;
#endif
}

// the window is full screen (Mac): RecompLauncher's note can't be seen over it
bool FullScreenHere() {
#ifdef _WIN32
    return false;
#else
    return app::g_full_screen_size.load() != 0;
#endif
}

// RecompLauncher shows the notes and the game's stay hidden: asked, and the game is not full screen. (The Wayfarer lock is not looked at here:
// it is read once, when an achievement is earned, as a file lock costs more than a frame can spend.)
bool QuietHidesNotes() { return QuietNotes() && !FullScreenHere(); }

// lock held: the reasons the launcher doesn't have yet
void SendCasual() {
#ifdef XBE_RL_ACHIEVEMENTS
    if (!g_connected) return;
    for (; g_casual_sent < g_casual.size(); g_casual_sent++) {
        rl_ach_casual(g_casual[g_casual_sent].c_str());
        LOGR("achievements: RecompLauncher told unlocks are Casual (%s)", g_casual[g_casual_sent].c_str());
    }
#endif
}

// beside the log Athelas gives (the game's folder there), or in the data folder (beside the exe by default) when started on its own
std::filesystem::path File() {
    return (app::Args().log.empty() ? app::DataDir() : app::LogFolder()) / "achievements.txt";
}

// On the Mac a launcher can hold a lock on this file beside achievements.txt while it watches the game, and show the unlock
// itself. A launcher that doesn't know the game, or has quit, or crashed, holds nothing, so the note comes back.
bool LauncherShowsNotes() {
#ifdef _WIN32
    return false;
#else
    const std::string path = (File().parent_path() / "wayfarer.lock").string();
    int fd = ::open(path.c_str(), O_RDWR | O_CLOEXEC);  // never made here: no file means no launcher has looked
    if (fd < 0) return false;
    bool taken = ::flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK;
    ::close(fd);  // the lock goes with it, if it was got
    return taken;
#endif
}

std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t\r\n"), b = s.find_last_not_of(" \t\r\n");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

const Def* Find(const std::string& id) {
    for (const Def& d : app::kGame.achievements)
        if (id == d.id) return &d;
    return nullptr;
}

// lock held
void Save() {
    std::error_code ec;
    std::filesystem::create_directories(File().parent_path(), ec);
    std::filesystem::path tmp = File();
    tmp += ".new";
    {
        std::ofstream o(tmp, std::ios::binary);
        if (!o) return;
        o << "; Achievements earned in this game (kept by the game; Athelas shows them).\r\n[unlocked]\r\n";
        for (const Def& d : app::kGame.achievements) {
            auto it = g_unlocked.find(d.id);
            if (it != g_unlocked.end()) o << d.id << " = " << it->second << "\r\n";
        }
        o << "\r\n[counters]\r\n";
        for (auto& [k, v] : g_counters) o << k << " = " << v << "\r\n";
        o << "\r\n[list]\r\n";
        for (const Def& d : app::kGame.achievements) o << d.id << " = " << d.title << " | " << d.desc << "\r\n";
    }
    std::filesystem::rename(tmp, File(), ec);
    if (ec) {
        // a plain copy, not std::filesystem::copy_file: that calls CopyFile2, which Wine 9 (and so CrossOver on a
        // Mac) doesn't have, and the game closed at the second start when the rename had failed once
        std::ifstream i(tmp, std::ios::binary);
        std::ofstream o(File(), std::ios::binary | std::ios::trunc);
        if (i && o) o << i.rdbuf();
        i.close();
        if (o) {
            o.close();
            std::filesystem::remove(tmp, ec);
        }
    }
}

// lock held
void Load() {
    if (g_loaded) return;
    g_loaded = true;
    std::ifstream in(File());
    std::string line, section;
    while (std::getline(in, line)) {
        line = Trim(line);
        if (line.empty() || line[0] == ';') continue;
        if (line.front() == '[') {
            section = line;
            continue;
        }
        size_t eq = line.find('=');
        if (eq == std::string::npos) continue;
        std::string k = Trim(line.substr(0, eq)), v = Trim(line.substr(eq + 1));
        if (section == "[unlocked]" && Find(k)) g_unlocked[k] = v;
        else if (section == "[counters]") g_counters[k] = std::strtoull(v.c_str(), nullptr, 10);
    }
    LOGR("achievements: %zu of %zu earned (%s)", g_unlocked.size(), app::kGame.achievements.size(),
         File().string().c_str());
    if (!app::kGame.achievements.empty()) Save();  // the list for the launcher, from the first run
    if (const char* carried = std::getenv(kCarriedNotes)) {
        std::string ids = carried;
        SetCarriedNotes(nullptr);  // or they'd be shown again after every level
        for (size_t at = 0; at < ids.size();) {
            size_t end = std::min(ids.find(',', at), ids.size());
            if (const Def* d = Find(ids.substr(at, end - at))) g_toasts.push_back({d->id, d->title, d->desc});
            at = end + 1;
        }
    }
    // testing: XBE_TEST_ACHIEVEMENT=<id> earns that one 20 s in (to see the note)
    if (const char* t = std::getenv("XBE_TEST_ACHIEVEMENT")) {
        std::string id = t;
        std::thread([id] {
            std::this_thread::sleep_for(std::chrono::seconds(20));
            Casual("debug");  // a test unlock is not play
            Unlock(id.c_str());
        }).detach();
    }
}

}  // namespace

std::filesystem::path SavedFile() { return File(); }

void Start() {
    std::lock_guard lock(g_lock);
    Load();
}

void Unlock(const char* id) {
    bool event = false;
    {
        std::lock_guard lock(g_lock);
        Load();
        const Def* d = Find(id);
        if (!d) return;
        // RecompLauncher hears of an id the first time it comes here in a process, whether or not it was earned before
        event = g_connected && g_sent.insert(d->id).second;
        if (!g_unlocked.count(id)) {
            std::time_t t = std::time(nullptr);
            char when[32];
            std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", std::localtime(&t));
            g_unlocked[id] = when;
            Save();
            const NoteBy by = WhoShowsNote({LauncherShowsNotes(), QuietNotes(), FullScreenHere()});
            const bool notify = app::Get().achievement_notes;
            const char* why = NoteReason(by);
            LOGR("achievements: earned \"%s\" (%s)%s%s%s", d->title, id, why ? ", " : "", why ? why : "",
                 !notify && ShownByGame(by) ? ", no note: [achievements] notify is off" : "");
            if (notify && ShownByGame(by)) g_toasts.push_back({d->id, d->title, d->desc});
        }
    }
#ifdef XBE_RL_ACHIEVEMENTS
    if (event) {
        rl_ach_event(id);  // written to the channel before it returns: a level restart straight after loses nothing
        LOGI("achievements: %s sent to RecompLauncher", id);
    }
#else
    (void)event;
#endif
}

void Connect() {
#ifdef XBE_RL_ACHIEVEMENTS
    std::lock_guard lock(g_lock);
    if (g_connected || !Launched() || !app::kGame.recomp_achievements_id) return;
    // "buffy-port 0.4.0" is the version after the last space
    const std::string full = app::kGame.version;
    const std::string version = full.substr(full.find_last_of(' ') == std::string::npos ? 0 : full.find_last_of(' ') + 1);
    rl_ach_set_info(app::kGame.recomp_achievements_id, version.c_str());
    g_connected = rl_ach_init("xbox", nullptr, nullptr) != 0;
    LOGR("achievements: %s RecompLauncher as %s %s", g_connected ? "connected to" : "could not connect to", app::kGame.recomp_achievements_id,
         version.c_str());
    if (!g_connected) return;
    // Casual from an earlier process of this game, and from this one before it was connected
    if (const char* carried = std::getenv(kCarriedCasual)) {
        const std::string reasons = carried;
        for (size_t at = 0; at < reasons.size();) {
            const size_t end = std::min(reasons.find(',', at), reasons.size());
            const std::string reason = reasons.substr(at, end - at);
            if (!reason.empty() && std::find(g_casual.begin(), g_casual.end(), reason) == g_casual.end()) g_casual.push_back(reason);
            at = end + 1;
        }
    }
    SendCasual();
#endif
}

void Frame() {
#ifdef XBE_RL_ACHIEVEMENTS
    if (g_connected) rl_ach_frame();
#endif
}

void Casual(const char* reason) {
    if (!reason || !*reason || !Launched()) return;
    std::lock_guard lock(g_lock);
    if (std::find(g_casual.begin(), g_casual.end(), reason) == g_casual.end()) g_casual.push_back(reason);
    SendCasual();  // not yet connected: Connect sends it
}

void SaveLoaded() {
#ifdef XBE_RL_ACHIEVEMENTS
    if (!g_connected) return;
    rl_ach_save_loaded();
    LOGR("achievements: RecompLauncher told a saved game was loaded");
#endif
}

bool Has(const char* id) {
    std::lock_guard lock(g_lock);
    Load();
    return g_unlocked.count(id) != 0;
}

namespace {
void Virtues(uint32_t& dealt, uint32_t& taken) {
    static uint32_t d = 100, t = 100;
    static bool read = [] {
        if (const char* v = std::getenv("ATHELAS_VIRTUES")) {
            unsigned a = 100, b = 100;
            if (std::sscanf(v, "%u,%u", &a, &b) == 2) {
                d = std::clamp(a, 25u, 300u);    // virtues (a bonus) and Fate (tougher enemies) together
                t = std::clamp(b, 25u, 300u);
                LOGI("virtues: damage dealt %u%%, damage taken %u%%", d, t);
            }
        }
        return true;
    }();
    (void)read;
    dealt = d;
    taken = t;
}
}  // namespace
uint32_t VirtueDealt() { uint32_t d, t; Virtues(d, t); return d; }
uint32_t VirtueTaken() { uint32_t d, t; Virtues(d, t); return t; }

uint64_t Count(const char* name) {
    std::lock_guard lock(g_lock);
    Load();
    auto it = g_counters.find(name);
    return it == g_counters.end() ? 0 : it->second;
}

uint64_t Add(const char* name, uint64_t n) {
    std::lock_guard lock(g_lock);
    Load();
    uint64_t v = g_counters[name] += n;
    // saved every so often, not on every count; Unlock and the next Add after a pause save it too
    static auto last = std::chrono::steady_clock::now();
    auto now = std::chrono::steady_clock::now();
    if (now - last > std::chrono::seconds(10)) {
        last = now;
        Save();
    }
    return v;
}

void Flush() {
    std::lock_guard lock(g_lock);
    // a game with nothing to keep gets no file
    if (g_loaded && (!app::kGame.achievements.empty() || !g_counters.empty())) Save();
    std::string ids;
    // a launcher that shows the notes (and asked for ours to be hidden) has shown these, if only as ours were not up
    if (!QuietHidesNotes())
        for (const Toast& t : g_toasts)
            if (!t.test) ids += (ids.empty() ? "" : ",") + t.id;
    SetCarriedNotes(ids.empty() ? nullptr : ids.c_str());
    std::string reasons;
    for (const std::string& r : g_casual) reasons += (reasons.empty() ? "" : ",") + r;
    if (!reasons.empty()) SetEnv(kCarriedCasual, reasons.c_str());
}

// <id>.png: in the data folder (where the Windows first start makes them from the player's disc), beside the executable, or in the app's
// resources (sdk/host/bundle.sh). Null if there's none or no way to draw it.
void* Icon(const std::string& id) {
    if (!app::g_ui_picture) return nullptr;
    static const std::filesystem::path folder = [] {
        std::error_code error;
        for (const std::filesystem::path& place : {app::DataDir() / "achievements", app::ExeDir() / "achievements"})
            if (std::filesystem::is_directory(place, error)) return place;
        return app::ExeDir().parent_path() / "Resources" / "achievements";
    }();
    return app::g_ui_picture(folder / (id + ".png"));
}

// the in-game menu's "Show a test note": the same note as an earned achievement's, through the same drawing, with nothing earned, saved or sent.
// It shows whoever else shows notes (it tests this drawing, and a hidden note is what it is there to find out about), and with [achievements] notify
// off too, but then it returns false: real notes do not show with that off, and the menu says so. One at a time: pressing it again starts it over.
// The picture is the first achievement's.
bool TestNote() {
    std::lock_guard lock(g_lock);
    Load();
    g_toasts.erase(std::remove_if(g_toasts.begin(), g_toasts.end(), [](const Toast& t) { return t.test; }), g_toasts.end());
    Toast t;
    t.id = app::kGame.achievements.empty() ? std::string() : app::kGame.achievements.front().id;
    t.title = "Test note";
    t.desc = "This is how an achievement note looks.";
    t.test = true;
    g_toasts.push_back(std::move(t));
    const bool on = app::Get().achievement_notes;
    LOGR("achievements: test note shown from the menu (notes are %s)", on ? "on" : "off");
    return on;
}

// the renderer's ImGui frame (UiLock held): the newest note in the bottom right corner for six seconds
void DrawNotes(float scale) {
    std::lock_guard lock(g_lock);
    if (g_toasts.empty()) return;
    if (QuietHidesNotes()) {  // RecompLauncher shows the note (not over a full screen game: then the game's stays); the menu's test note stays
        const size_t before = g_toasts.size();
        g_toasts.erase(std::remove_if(g_toasts.begin(), g_toasts.end(), [](const Toast& t) { return !t.test; }), g_toasts.end());
        if (g_toasts.size() != before)
            LOGR("achievements: %zu note(s) not shown here: %s", before - g_toasts.size(), NoteReason(NoteBy::RecompLauncher));
        if (g_toasts.empty()) return;
    }
    double now = ImGui::GetTime();
    Toast& t = g_toasts.front();
    if (t.shown < 0) t.shown = now;
    double age = now - t.shown;
    if (age > 6.0) {
        g_toasts.pop_front();
        return;
    }
    float alpha = float(std::min({1.0, age / 0.3, (6.0 - age) / 0.6}));
    const ImGuiViewport* vp = ImGui::GetMainViewport();
    float pad = std::max(12.0f, vp->Size.y / 50.0f);
    ImGui::SetNextWindowPos(ImVec2(vp->Pos.x + vp->Size.x - pad, vp->Pos.y + vp->Size.y - pad), ImGuiCond_Always, ImVec2(1, 1));
    ImGui::SetNextWindowBgAlpha(0.85f * alpha);
    ImGui::PushStyleVar(ImGuiStyleVar_Alpha, alpha);
    ImGui::Begin("##achievement", nullptr,
                 ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoInputs | ImGuiWindowFlags_AlwaysAutoResize |
                     ImGuiWindowFlags_NoSavedSettings | ImGuiWindowFlags_NoFocusOnAppearing | ImGuiWindowFlags_NoNav);
    ImGui::SetWindowFontScale(scale);
    if (void* icon = t.id.empty() ? nullptr : Icon(t.id)) {
        const float side = ImGui::GetFontSize() * 3.6f;
        const ImVec2 at = ImGui::GetCursorScreenPos();
        ImGui::Dummy(ImVec2(side, side));
        ImGui::GetWindowDrawList()->AddImageRounded(ImTextureID(icon), at, ImVec2(at.x + side, at.y + side), ImVec2(0, 0), ImVec2(1, 1),
                                                    ImGui::GetColorU32(IM_COL32_WHITE), side / 2);
        ImGui::SameLine();
    }
    ImGui::BeginGroup();
    ImGui::TextColored(ImVec4(0.95f, 0.80f, 0.45f, 1.0f), "Achievement earned");
    ImGui::SetWindowFontScale(scale * 1.2f);
    ImGui::TextUnformatted(t.title.c_str());
    ImGui::SetWindowFontScale(scale * 0.85f);
    ImGui::TextDisabled("%s", t.desc.c_str());
    ImGui::EndGroup();
    ImGui::End();
    ImGui::PopStyleVar();
}

// the in-game menu's Achievements page
std::vector<Entry> Entries() {
    std::lock_guard lock(g_lock);
    Load();
    std::vector<Entry> out;
    for (const Def& d : app::kGame.achievements) {
        const auto it = g_unlocked.find(d.id);
        const bool earned = it != g_unlocked.end();
        Entry e{d.id, d.title, d.desc, earned ? it->second : std::string(), d.points, earned};
        if (!earned && d.counter && *d.counter && d.target) {  // g_counters directly: Count takes g_lock, which is held
            const auto c = g_counters.find(d.counter);
            e.count = c == g_counters.end() ? 0 : c->second;
            e.target = d.target;
        }
        out.push_back(std::move(e));
    }
    return out;
}

void* MenuIcon(const std::string& id) { return Icon(id); }

// ---- deeds every game shares, Fate, the records of level runs
bool Fate() {
    static const bool on = [] {
        const char* e = std::getenv("ATHELAS_FATE");
        bool f = e && *e == '1';
        if (f) LOGI("fate: on (enemies count twice towards the kill deeds)");
        return f;
    }();
    return on;
}
bool FellowshipOn() {
    static const bool on = [] {
        const char* e = std::getenv("ATHELAS_FELLOWSHIP");
        return e && *e == '1';
    }();
    return on;
}

namespace {
struct KillDeed { uint64_t n; const char *id, *title, *desc; };
const KillDeed kKills[] = {
    {100, "kills_100", "A Hundred Foes", "Defeat 100 enemies."},
    {250, "kills_250", "Foe-hewer", "Defeat 250 enemies."},
    {500, "kills_500", "Sword of the West", "Defeat 500 enemies."},
    {1000, "kills_1000", "A Thousand Foes", "Defeat 1,000 enemies."},
    {5000, "kills_5000", "Bane of the Enemy", "Defeat 5,000 enemies."},
};
std::mutex g_run_lock;
std::string g_run;  // the level being played (its deed id), empty between levels
std::chrono::steady_clock::time_point g_run_at;
uint64_t g_run_kills = 0;
}  // namespace

void SharedDeeds(std::vector<Def>& v) {
    for (const KillDeed& k : kKills) v.push_back({k.id, k.title, k.desc});
    v.push_back({"fate_one", "Fated", "Complete a level on Fate."});
    v.push_back({"fate_all", "Doom-sworn", "Complete every level on Fate."});
}

void Defeated() {
    uint64_t by = Fate() ? 2 : 1;
    uint64_t n = Add("enemies_defeated", by);
    std::string run;
    {
        std::lock_guard lock(g_run_lock);
        run = g_run;
        g_run_kills += 1;
    }
    if (!run.empty()) Add(("kills@" + run).c_str(), 1);
    for (const KillDeed& k : kKills)
        if (n >= k.n) Unlock(k.id);
}

void LevelStarted(const char* id) {
    std::lock_guard lock(g_run_lock);
    if (g_run == id) return;  // (the same level's files again)
    g_run = id;
    g_run_at = std::chrono::steady_clock::now();
    g_run_kills = 0;
}

bool FateDone(const char* id) { return Count((std::string("fate@") + id).c_str()) > 0; }

void LevelDone(const char* id) {
    long long secs = -1;
    uint64_t kills = 0;
    {
        // only the level being played, once: a save loading (every level it holds "new") or a results screen
        // opened again records nothing
        std::lock_guard lock(g_run_lock);
        if (g_run != id) return;
        secs = std::chrono::duration_cast<std::chrono::seconds>(std::chrono::steady_clock::now() - g_run_at).count();
        kills = g_run_kills;
        g_run.clear();
    }
    Add((std::string("completed@") + id).c_str(), 1);
    Add("levels_completed", 1);
    if (Fate()) {
        Add((std::string("fate@") + id).c_str(), 1);
        Unlock("fate_one");
    }
    char when[32] = "";
    std::time_t t = std::time(nullptr);
    if (std::tm* lt = std::localtime(&t)) std::strftime(when, sizeof when, "%Y-%m-%d %H:%M", lt);
    std::error_code ec;
    std::filesystem::path f = File().parent_path() / "records.txt";
    std::filesystem::create_directories(f.parent_path(), ec);
    bool fresh = !std::filesystem::exists(f, ec);
    std::ofstream o(f, std::ios::binary | std::ios::app);
    if (!o) return;
    if (fresh) o << "; Each level completed: when | level | seconds (-1: not timed) | enemies defeated | fate\r\n";
    o << when << " | " << id << " | " << secs << " | " << kills << " | " << (Fate() ? 1 : 0) << "\r\n";
    LOGR("record: %s in %llds, %llu enemies%s", id, secs, (unsigned long long)kills, Fate() ? " (Fate)" : "");
}

}  // namespace ach
