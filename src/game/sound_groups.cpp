// The player's sound sliders (issue #15, sound_groups.h). Every sound the game plays gets a DirectSound buffer from
// CSoundBufferDS::CreateSoundBuffer (0x667D0, thiscall, also the body of the 3D buffer's): the hook below reads the sound's name there, sorts it
// into a group (sound_group_rules.h) and tells the mixer which group that buffer is in (xdk::SetVoiceGroup, every time, group 0 too: the guest's
// DirectSound objects are pooled and a buffer must not keep the group of the sound before). The gain sits in the SDK's mixer (xdk/dsound.cpp) and
// not in the game's own volume maths because the game does not leave one place to put it: a 3D sound's level goes through ComputeDBVolume (0x66BB0)
// that remaps and multiplies the game's own sliders again, TSoundManager::SetVolume (0x69780) and the scripts' fades rewrite the buffer's volume
// later, and the maths is not linear, so a share applied there would depend on the level.
//
// The name is read afresh each time (a few dozen string compares, a few dozen plays a second at most), not kept by CSample's address: a sample's
// memory is reused for another one, and a rewind (rewind.cpp) puts the guest's memory back.
#include <atomic>
#include <chrono>
#include <cstdio>
#include <string>

#include "app/app.h"
#include "core/log.h"
#include "game/extras.h"
#include "game/sound_group_rules.h"
#include "game/sound_groups.h"
#include "kernel/kernel.h"
#include "xdk/hle.h"
#include "xdk/sound_groups.h"

namespace {

using soundgroups::Group;

struct Slider {
    const char* key;
    const char* label;
    const char* help;
    Group group;
};

// the order is the menu's. The help says what the sliders do not touch as well: weapons and hits, the interface, the story's spoken lines and
// the music are left to the game's own sliders.
const Slider kSliders[] = {
    {"enemies_volume", "Enemies",
     "How loud the enemies are: the growls, shrieks and cries of vampires, zombies and the rest, and the grunts and shouts of the other people in a "
     "fight. 0% silences them. 100% is as the game plays it. The game's own volumes still apply.",
     soundgroups::kEnemies},
    {"grunts_volume", "Buffy's grunts",
     "How loud Buffy's own grunts, cries and efforts are in a fight. The story's spoken lines are not changed. 100% is as the game plays it. The "
     "game's own Voice volume still applies on top of this.",
     soundgroups::kGrunts},
    {"footsteps_volume", "Footsteps & cloth",
     "How loud footsteps and the rustle of clothes are, Buffy's and everyone else's. 100% is as the game plays it.", soundgroups::kFootsteps},
    {"water_volume", "Water", "How loud water is: drips, splashes, waves lapping, pipes and rain. 100% is as the game plays it.", soundgroups::kWater},
    {"animals_volume", "Animals", "How loud animals are: owls, crows, wolves, rats, dogs and crickets. 100% is as the game plays it.", soundgroups::kAnimals},
    {"ambience_volume", "Ambience",
     "How loud the places themselves are: room tones, wind and weather, fires and torches, crowds, doors and other things in the scene. 100% is as the "
     "game plays it.",
     soundgroups::kAmbience},
};
constexpr size_t kCount = sizeof kSliders / sizeof kSliders[0];

uint32_t g_percent[kCount] = {100, 100, 100, 100, 100, 100};

// what has been played since the process began (a level is a process: the game starts the next one afresh), for the log
std::atomic<uint32_t> g_played[soundgroups::kCount];
std::atomic<uint32_t> g_logged_total{0};
std::atomic<int64_t> g_next_log_ms{0};

int64_t NowMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::steady_clock::now().time_since_epoch()).count();
}

// one line when a few seconds have passed and something was played since the last one: the map, and how many sounds each group had
void LogCounts() {
    const int64_t now = NowMs();
    int64_t next = g_next_log_ms.load(std::memory_order_relaxed);
    if (now < next || !g_next_log_ms.compare_exchange_strong(next, now + 5000)) return;
    uint32_t n[soundgroups::kCount], total = 0;
    for (int g = 0; g < soundgroups::kCount; g++) total += n[g] = g_played[g].load(std::memory_order_relaxed);
    if (total == g_logged_total.exchange(total)) return;
    const std::string map = extras::CurrentMap();
    LOGI("sound groups: %s: %u sounds started: enemies %u, buffy's grunts %u, footsteps & cloth %u, water %u, animals %u, ambience %u, other %u",
         map.empty() ? "(no level)" : map.c_str(), total, n[soundgroups::kEnemies], n[soundgroups::kGrunts], n[soundgroups::kFootsteps], n[soundgroups::kWater],
         n[soundgroups::kAnimals], n[soundgroups::kAmbience], n[soundgroups::kNone]);
}

void Push() {
    for (size_t i = 0; i < kCount; i++) xdk::SetSoundGroupGain(kSliders[i].group, float(g_percent[i]) / 100.0f);
}

}  // namespace

namespace sound_groups {

std::vector<app::Option> Options() {
    std::vector<app::Option> o;
    for (size_t i = 0; i < kCount; i++) {
        cfg::Desc d{"audio", kSliders[i].key, cfg::Type::Int, kSliders[i].label, kSliders[i].help, nullptr, &g_percent[i], nullptr, 0, 100};
        d.unit = "%";
        d.step = 10;
        d.after = "audio.volume";
        d.menu_only = true;
        o.push_back(d);
    }
    return o;
}

std::vector<const char*> LiveSettings() {
    static const std::vector<std::string> keys = [] {
        std::vector<std::string> k;
        for (const Slider& s : kSliders) k.push_back(std::string("audio.") + s.key);
        return k;
    }();
    std::vector<const char*> k;
    for (const std::string& s : keys) k.push_back(s.c_str());
    return k;
}

void Init() {
    for (uint32_t& p : g_percent) p = p > 100 ? 100 : p;
    Push();
    bool changed = false;
    for (uint32_t p : g_percent) changed = changed || p != 100;
    if (changed)
        LOGI("sound groups: enemies %u%%, buffy's grunts %u%%, footsteps & cloth %u%%, water %u%%, animals %u%%, ambience %u%%", g_percent[0], g_percent[1],
             g_percent[2], g_percent[3], g_percent[4], g_percent[5]);
}

void Changed(const cfg::Desc& d) {
    for (size_t i = 0; i < kCount; i++)
        if (d.value == &g_percent[i]) {
            Push();  // the menu's own line (menu: audio.<key> = N) says which
            return;
        }
}

}  // namespace sound_groups

// CSoundBufferDS::CreateSoundBuffer (thiscall, no arguments, returns the bool in al): the DirectSound buffer is made, at [this + 0x3C], for
// the sample at [this + 4], whose name is the string at [sample + 0x10]; nothing plays yet
X86_EXTERN_FUNC(__imp__sub_000667D0);
X86_FUNC(sub_000667D0) {
    const uint32_t buffer = ctx.ecx;
    __imp__sub_000667D0(ctx, base);
    if (!(ctx.eax & 0xFF)) return;
    const uint32_t ds = kernel::R32(buffer + 0x3C), sample = kernel::R32(buffer + 4);
    const uint32_t chars = sample ? kernel::R32(sample + 0x10) : 0;
    const Group group = chars ? soundgroups::Classify(kernel::ReadCString(chars, 300)) : soundgroups::kNone;
    xdk::SetVoiceGroup(ds, group);
    g_played[group].fetch_add(1, std::memory_order_relaxed);
    if (logx::kVerbose) LogCounts();
}
