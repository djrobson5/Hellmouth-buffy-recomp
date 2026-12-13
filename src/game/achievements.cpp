// What earns Buffy's achievements (listed in common/game_info.cpp, kept by the SDK's app/achievements.cpp). The original game
// has none of its own. docs/xdk-4432.md, "Hook points", says which of these have been seen firing in play.
#include <algorithm>
#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#include "app/app.h"
#include "core/log.h"
#include "game/extras.h"
#include "game/rewind.h"
#include "kernel/kernel.h"
#include "xdk/hle.h"

namespace {

constexpr uint32_t kGame = 0x7D0090;       // TGame::gGame
constexpr uint32_t kSlayerVtable = 0x67A0CC;  // ISlayer: IDarkSlayer has the same functions and isn't the player
constexpr uint32_t kHard = 3;              // TGameOptions +0x1C: 1 easy, 2 normal, 3 hard

// lower case: the same map comes as M03_Cemetery_1 and m03_cemetery_1
using extras::CurrentMap;

bool IsPlayer(uint32_t character) { return kernel::R32(character) == kSlayerVtable; }

// ---- chapters run between the Library's gang meetings. Dying is counted for good, so a chapter is clean when the count
// hasn't moved since the chapter began. chapter_start@<n> holds the count plus one, 0 being "not seen beginning", so a save
// loaded halfway through a chapter doesn't earn it.
uint64_t Deaths() { return ach::Count("deaths"); }

void BeginChapter(int chapter) {
    const std::string name = "chapter_start@" + std::to_string(chapter);
    const uint64_t now = ach::Count(name.c_str()), want = Deaths() + 1;
    if (want > now) ach::Add(name.c_str(), want - now);
}

// A session made by Level Select at a later level (or a save of one, loaded later) hasn't seen the chapters before it, so it
// can't earn the chapter's deed: chapter_start@<n> may be left from an earlier game, with no death since.
void EndChapter(X86Context& ctx, int chapter) {
    const std::string name = "chapter_start@" + std::to_string(chapter);
    if (ach::Count(name.c_str()) == Deaths() + 1 && extras::SessionPlayedChapter(ctx, chapter)) ach::Unlock("chapter_deathless");
    BeginChapter(chapter + 1);
}

// ---- leaving a level. Bosses are by the level: some never die in a way a death hook would see. Only IMapCompleted and
// IMapIndexer leave a level from play: quitting, the menus and a reload after dying don't come through here. IMapCompleted goes
// on along the game's level table. IMapIndexer can go to any numbered level of the mission, backwards too, so it only counts
// when it goes to the level that comes next. Its index 0 names no map, and the game then goes on along the table as
// IMapCompleted does: the Spanish Mission's exits are all index 0, and in play _2 went to _3 and _3 to m01_highschool_1.
struct LevelEnd {
    const char* map;
    const char* next;   // in the disc's level table
    const char* earns;  // may be null
    int ends_chapter;   // 0: none
};
constexpr LevelEnd kLevelEnds[] = {
    {"m00_spanishmission_3", "m01_highschool_1", "ch_training", 0},
    {"m01_highschool_4", "hub01", "boss_malik", 1},
    {"m02_bronze_4", "m03_cemetery_1", "boss_spike", 0},
    {"m03_cemetery_4", "hub02", "boss_scylla", 2},
    {"m05_sunken_4", "hub03", "boss_matereani", 3},
    {"m06_mansion_2", "hub04", "boss_scylla_snake", 4},
    {"m07_docks_5", "m07_docks_6", "boss_urd", 0},
    {"m07_docks_6", "hub05", nullptr, 5},
    {"m08_highschool_4", "hub06", "boss_malik_tiger", 6},
    {"m09_foundry_5", "hub07", "boss_angel", 7},
    {"m11_dreamrealm_3", "m11_dreamrealm_1", "boss_dark_buffy", 0},
    {"m11_dreamrealm_4", "m12_apse", "boss_dreamers", 0},
    {"m12_apse", "m12_bronze-ending", "boss_master", 8},
    {"g00_buffyhistory", "the menu", "history", 0},  // the end of it asks for index 0, which goes back to the menu
};

// target: where IMapIndexer is going, null for IMapCompleted
void LeftLevel(X86Context& ctx, const std::string* target) {
    const std::string map = CurrentMap();
    LOGI("achievements: left level %s for %s", map.c_str(), target ? target->c_str() : "the next level");
    for (const LevelEnd& end : kLevelEnds) {
        if (map != end.map || (target && *target != end.next)) continue;
        if (end.earns) ach::Unlock(end.earns);
        if (end.ends_chapter) EndChapter(ctx, end.ends_chapter);
    }
}

// as IMapIndexer::DoMapChange works it out: the map's name with its last digits replaced by the index, as wide as they were
std::string IndexerTarget(uint32_t trigger) {
    std::string map = CurrentMap();
    size_t digits = 0;
    while (!map.empty() && std::isdigit(static_cast<unsigned char>(map.back()))) {
        map.pop_back();
        digits++;
    }
    std::string index = std::to_string(int32_t(kernel::R32(trigger + 0x290)));
    if (index.size() < digits) index.insert(0, digits - index.size(), '0');
    return map + index;
}

// ---- secrets. Each level keeps the most ever found there, so reloading can't count one twice.
constexpr uint64_t kAllSecrets = 77;  // the sum of secretcount in the disc's level table

void SecretFound(X86Context& ctx) {
    // ISecretCounter::GetCount(long& found, long& total)
    const uint32_t sp = ctx.esp;
    ctx.esp -= 16;
    const uint32_t found_at = ctx.esp, total_at = ctx.esp + 4;
    kernel::W32(found_at, 0);
    kernel::W32(total_at, 0);
    kernel::CallGuest(ctx, 0x23C640, {found_at, total_at});
    const uint32_t found = kernel::R32(found_at), total = kernel::R32(total_at);
    ctx.esp = sp;

    const std::string name = "secrets@" + CurrentMap();
    const uint64_t best = ach::Count(name.c_str());
    LOGI("achievements: secret, %u of %u here (best %llu)", found, total, (unsigned long long)best);
    ach::Unlock("secret_1");
    if (total >= 3 && found >= total) ach::Unlock("secret_level");
    if (found <= best) return;
    ach::Add(name.c_str(), found - best);
    const uint64_t all = ach::Add("secrets", found - best);
    if (all >= 30) ach::Unlock("secret_30");
    if (all >= kAllSecrets) ach::Unlock("secret_all");
}

// ---- the weapon Buffy holds when a kill is credited to her. ICharacter::Inventory (vtable +0x31C, not overridden) is
// [this+0xDF4]; TCharacterInventory::HeldItem (0x129170, thiscall) gives the item, 0 for none. A weapon's class is its
// vtable. IShovel is every two-handed pole: shovel, rake, bat, axe, sledge hammer, oar, brooms, mop.
constexpr uint32_t kHeldItem = 0x129170;
struct WeaponClass {
    uint32_t vtable;
    const char* name;
};
constexpr uint32_t kSoakerVtable = 0x672E74;  // ISuperSoaker
constexpr WeaponClass kWeapons[] = {
    {0x670EAC, "pole"},  {0x6671FC, "crossbow"}, {kSoakerVtable, "soaker"}, {0x671B0C, "stake"},
    {0x673C74, "torch"}, {0x66FC2C, "reaper"},   {0x672124, "femur"},       {0x6714E4, "spear"},
};

// Items that are not weapons but ride in the hand: a holy water or hellfire vial is held and thrown on its own
// (TScriptFunction_Item::Inventory_Throw 0x160A70 launches the held item and takes the next vial of its kind out), and an
// ammo stack (IAmmo) is never held. The soaker keeps its own ammo as two floats (+0xD94 hellfire, +0xD98 holy water) and
// the loaded kind as a script def at +0xC04 (ISuperSoaker::ActiveAmmoCount 0x200920 reads them so); combining deletes the vial
// (IInventory::DoCombine 0x228680). So a vial in the hand is a vial, never a loaded soaker. These names are only for the log.
constexpr WeaponClass kHandItems[] = {
    {0x66AE1C, "holy water vial"},   {0x669C24, "hellfire vial"},   {0x666634, "arrows"},
    {0x66A814, "hellfire arrows"},   {0x66BA0C, "holy water arrows"}, {0x665F3C, "arrow"},
    {0x66A1DC, "hellfire arrow"},    {0x66B3D4, "holy water arrow"},
};
constexpr uint32_t kHolyWaterDef = 0x7E8B30, kHellFireDef = 0x7E86C8;  // IHolyWater::sm_aIHolyWaterScriptDef, IHellFire::sm_aIHellFireScriptDef

float F32(uint32_t va) {
    const uint32_t bits = kernel::R32(va);
    float f;
    std::memcpy(&f, &bits, sizeof f);
    return f;
}

const char* LoadedAmmo(uint32_t soaker) {
    const uint32_t def = kernel::R32(soaker + 0xC04);
    return def == kHolyWaterDef ? "holy water" : def == kHellFireDef ? "hellfire" : "nothing";
}

// a guest pointer worth reading: not null, below the physical memory windows (0x80000000 and up)
bool Pointer(uint32_t va) { return va >= 0x10000 && va < 0x80000000; }

// PROBE, not a rule: what the weapon-kill question hinges on. The soaker's ammo is not an item, so the held item should be the
// soaker itself whenever she sprays; a kill logged as a vial or as none while a soaker is in the pack tells which. Reads the pack
// straight from memory (TCharacterInventory: +0x14 count, +0x18 item pointers, +0x1C held handle, +0x2C last equipped handle, +0x7C special
// held handle; all of them read off the game's own HeldItem, Find, Equip and SetSpecialHeldItem). One line for each call, and at most
// kProbes of them in a process, so that a long game does not fill the log; a Report line, since a release build keeps no others.
// Never changes what unlocks. only_with_soaker: the stake counts as "nothing in hand", so stay quiet unless a soaker is in the pack.
void LogSoakerProbe(uint32_t inventory, const char* why, bool only_with_soaker) {
    constexpr int kProbes = 20, kMaxItems = 64;
    static int probes = 0;
    if (probes >= kProbes) return;
    const int32_t count = std::clamp(int32_t(kernel::R32(inventory + 0x14)), 0, kMaxItems);  // the game's own count is signed
    const uint32_t items = kernel::R32(inventory + 0x18);
    if (count == 0 || !Pointer(items)) return;
    uint32_t soakers[kMaxItems], vtables[kMaxItems];
    int n_soakers = 0, n = 0;
    for (int i = 0; i < count; ++i) {
        const uint32_t item = kernel::R32(items + uint32_t(i) * 4);
        if (!Pointer(item)) continue;
        vtables[n++] = kernel::R32(item);
        if (vtables[n - 1] == kSoakerVtable) soakers[n_soakers++] = item;
    }
    if (only_with_soaker && !n_soakers) return;
    probes++;
    std::string line;
    char b[160];
    for (int i = 0; i < n; ++i) {
        std::snprintf(b, sizeof b, "%s%08X", i ? " " : "", vtables[i]);
        line += b;
    }
    LOGR("achievements: probe %d (%s): held handle %08X, last equipped %08X, special %08X, %d items in the pack, vtables %s", probes, why,
         kernel::R32(inventory + 0x1C), kernel::R32(inventory + 0x2C), kernel::R32(inventory + 0x7C), count, line.c_str());
    // the soaker: the kind loaded and both ammo counts; the byte at +0xD8C is 0 from its constructor and is only logged (what it means is not known)
    for (int i = 0; i < n_soakers; ++i)
        LOGR("achievements: probe %d: soaker %08X loaded %s, hellfire %.1f, holy water %.1f, flag D8C %u", probes, soakers[i], LoadedAmmo(soakers[i]),
             F32(soakers[i] + 0xD94), F32(soakers[i] + 0xD98), kernel::R32(soakers[i] + 0xD8C) & 0xFF);
}

const char* HeldWeapon(X86Context& ctx, uint32_t slayer) {
    const uint32_t inventory = kernel::R32(slayer + 0xDF4);
    if (!inventory) return "none";
    ctx.ecx = inventory;
    const uint32_t item = kernel::CallGuest(ctx, kHeldItem, {});
    if (!item) {
        LogSoakerProbe(inventory, "nothing in hand", true);
        return "none";
    }
    const uint32_t vtable = kernel::R32(item);
    for (const WeaponClass& w : kWeapons) {
        if (w.vtable != vtable) continue;
        if (vtable == kSoakerVtable) LOGI("achievements: kill with soaker held (%s loaded)", LoadedAmmo(item));
        return w.name;
    }
    const char* what = "unknown";
    for (const WeaponClass& h : kHandItems)
        if (h.vtable == vtable) what = h.name;
    LOGI("achievements: kill with an item of vtable %08X (%s)", vtable, what);
    LogSoakerProbe(inventory, what, false);
    return "other";
}

void WeaponKill(X86Context& ctx, uint32_t slayer) {
    const std::string weapon = HeldWeapon(ctx, slayer);
    LOGI("achievements: kill with %s", weapon.c_str());
    if ((weapon == "pole" || weapon == "spear") && ach::Add("kills_pole", 1) >= 20) ach::Unlock("kills_pole_20");
    if (weapon == "soaker") ach::Unlock("kill_soaker");
    if (weapon == "crossbow" && ach::Add("kills_crossbow", 1) >= 5) ach::Unlock("kills_crossbow_5");
}

}  // namespace

// ISlayer::Event_KilledEnemy(ICharacter*): only kills credited to Buffy. The weapon is read after the original, which only
// sets two fields, so the guest call doesn't disturb its registers.
X86_EXTERN_FUNC(__imp__sub_0020E1F0);
X86_FUNC(sub_0020E1F0) {
    const uint32_t slayer = ctx.ecx;
    const bool player = IsPlayer(slayer);
    if (player) {
        const uint64_t kills = ach::Add("kills", 1);
        ach::Unlock("kills_1");
        if (kills >= 100) ach::Unlock("kills_100");
        if (kills >= 250) ach::Unlock("kills_250");
        if (kills >= 500) ach::Unlock("kills_500");
    }
    __imp__sub_0020E1F0(ctx, base);
    if (player) WeaponKill(ctx, slayer);
}

// ICharacterBtvS::DieAsPlayer
X86_EXTERN_FUNC(__imp__sub_00206010);
X86_FUNC(sub_00206010) {
    if (IsPlayer(ctx.ecx)) {
        ach::Add("deaths", 1);
        ach::Unlock("die_once");
        snapback::PlayerDied();  // a death always counts: this is before any rewind
    }
    __imp__sub_00206010(ctx, base);
}

// IMapCompleted::DoMapChange
X86_EXTERN_FUNC(__imp__sub_000EEB50);
X86_FUNC(sub_000EEB50) {
    LeftLevel(ctx, nullptr);
    __imp__sub_000EEB50(ctx, base);
}

// IMapIndexer::DoMapChange
X86_EXTERN_FUNC(__imp__sub_000EECD0);
X86_FUNC(sub_000EECD0) {
    if (kernel::R32(ctx.ecx + 0x290) == 0) {
        LeftLevel(ctx, nullptr);
    } else {
        const std::string target = IndexerTarget(ctx.ecx);
        LeftLevel(ctx, &target);
    }
    __imp__sub_000EECD0(ctx, base);
}

// GUI::TManager::LaunchMap(char*): the menus starting a level. A new game begins the first chapter here.
X86_EXTERN_FUNC(__imp__sub_001EC330);
X86_FUNC(sub_001EC330) {
    kernel::W32(ctx.esp + 4, extras::LaunchMap(ctx, kernel::R32(ctx.esp + 4)));  // Level Select's pick, in place of the first level
    const std::string map = kernel::ReadCString(kernel::R32(ctx.esp + 4), 80);
    LOGI("achievements: launching %s", map.c_str());
    if (map.size() >= 20 && (map[0] == 'M' || map[0] == 'm') && map.substr(1, 2) == "00" && map.back() == '1') BeginChapter(1);
    __imp__sub_001EC330(ctx, base);
}

// TGBuffyInterface::ActivateEndCredits: the end of the game. Credits from the Extras menu don't come here.
X86_EXTERN_FUNC(__imp__sub_0023EF50);
X86_FUNC(sub_0023EF50) {
    // only a game played from its start finishes it: one begun at a later level with Level Select doesn't
    if (extras::SessionPlayedFromStart(ctx)) {
        ach::Unlock("game_finished");
        const uint32_t game = kernel::R32(kGame);
        if (game && kernel::R32(kernel::R32(game + 0x20) + 0x1C) == kHard) ach::Unlock("game_hard");
    } else {
        LOGI("achievements: the credits roll, but this game wasn't played from its start");
    }
    __imp__sub_0023EF50(ctx, base);
}

// ISecretCounter::Trigger: it adds one unless this activator has already been counted
X86_EXTERN_FUNC(__imp__sub_0023C7A0);
X86_FUNC(sub_0023C7A0) {
    const uint32_t counter = ctx.ecx, before = kernel::R32(counter + 0x274);
    __imp__sub_0023C7A0(ctx, base);
    if (kernel::R32(counter + 0x274) != before) SecretFound(ctx);
}
