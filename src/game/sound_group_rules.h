#pragma once
// Which of the player's sound sliders (issue #15) a sound belongs to, from the sound's name. No game or SDK code in it, so that
// tools/sound_groups_check.cpp can run it over a list of names.
//
// A sound's name is its CSample's string (CSample + 0x10, set by TSoundManager::CookSample 0x69900): the file's path under the disc's
// Sound folder ("sound\chars\common\footsteps\feet_cement\ft_cmnt_run4.wav"), or "dialogue\<file>.rpe:<name>" for a line from a dialogue file
// ("dialogue\gen_dialogue.rpe:bfy964"). The rules are the folder when the folder says it (87 % of the sounds), else a word or a prefix in the
// file's name, and a short list for the loose files in chars\common. They were worked out from the 3228 names of the disc and the sounds 10
// levels played (~/Projects/Buffy-steps/issue15-audio-survey/report.md). Everything not named here (weapons and hits, the interface, story
// dialogue, music, other characters' non-fighting sounds) is in no group and keeps the game's own volume.
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace soundgroups {

// the group numbers the mixer is given (xdk::SetVoiceGroup); 0 is none
enum Group : uint8_t { kNone = 0, kEnemies, kGrunts, kFootsteps, kWater, kAnimals, kAmbience, kCount };

namespace detail {

inline std::string Lower(std::string_view s) {
    std::string o(s);
    for (char& c : o) {
        if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
        if (c == '/') c = '\\';
    }
    return o;
}

inline bool Starts(std::string_view s, std::string_view p) { return s.substr(0, p.size()) == p; }
inline bool Has(std::string_view s, std::string_view w) { return s.find(w) != std::string_view::npos; }
inline bool StartsAny(std::string_view s, std::initializer_list<std::string_view> ps) {
    for (std::string_view p : ps)
        if (Starts(s, p)) return true;
    return false;
}
inline bool IsWordChar(char c) { return (c >= 'a' && c <= 'z') || (c >= '0' && c <= '9') || c == '_'; }

// the names of the folders of a path under "sound\" and the file at the end, as the survey's p[1:]
inline std::vector<std::string_view> Parts(std::string_view n) {
    std::vector<std::string_view> p;
    size_t at = 0;
    for (;;) {
        const size_t next = n.find('\\', at);
        p.push_back(n.substr(at, next == std::string_view::npos ? n.npos : next - at));
        if (next == std::string_view::npos) break;
        at = next + 1;
    }
    p.erase(p.begin());  // "sound"
    return p;
}

// a drip, a lap, a splash, a pipe: wtr, water, drip, splash, liquid, bubbl anywhere in the file name, or "rain" at its start or after an
// underscore, or "_lap"
inline bool WaterWord(std::string_view base) {
    if (Has(base, "wtr") || Has(base, "water") || Has(base, "drip") || Has(base, "splash") || Has(base, "liquid") || Has(base, "bubbl") || Has(base, "_lap"))
        return true;
    for (size_t at = base.find("rain"); at != std::string_view::npos; at = base.find("rain", at + 1))
        if (at == 0 || base[at - 1] == '_') return true;
    return false;
}

// an owl, a crow, a wolf, wings, rats, crickets, a dog, a gull, flies, a bat: owl_ crow wolf wings rats_ cricts dog_ seagull anywhere, fly_ at
// the start, "bat" at the start or after something that is not a letter, digit or underscore
inline bool AnimalWord(std::string_view base) {
    if (Has(base, "owl_") || Has(base, "crow") || Has(base, "wolf") || Has(base, "wings") || Has(base, "rats_") || Has(base, "cricts") || Has(base, "dog_") ||
        Has(base, "seagull") || Starts(base, "fly_"))
        return true;
    for (size_t at = base.find("bat"); at != std::string_view::npos; at = base.find("bat", at + 1))
        if (at == 0 || !IsWordChar(base[at - 1])) return true;
    return false;
}

inline bool EnemyFolder(std::string_view d) {
    for (std::string_view e : {"vampires", "zombies", "dreamers", "hounds", "lamia", "lamia_demon", "matriani", "master", "rhak", "screamer", "siren", "spider",
                               "turbo", "zombiedemon", "ld_dialog", "vampires_newset"})
        if (d == e) return true;
    return false;
}

}  // namespace detail

// the group of a sound by its name (any case, either slash)
inline Group Classify(std::string_view name) {
    using namespace detail;
    const std::string n = Lower(name);
    // a line from a dialogue file: from 850 up, in the general dialogue file, the sounds a person makes in a fight (Buffy's grunts, the others'
    // efforts); the lines below it are the story
    if (Starts(n, "dialogue\\") || Has(n, ".rpe:")) {
        const size_t colon = n.rfind(':');
        if (colon == std::string::npos) return kNone;
        const std::string_view rpe = std::string_view(n).substr(0, colon), nm = std::string_view(n).substr(colon + 1);
        const std::string_view speaker = nm.substr(0, 3);
        uint32_t number = 0;
        for (size_t i = 3; i < nm.size() && nm[i] >= '0' && nm[i] <= '9'; i++) number = number * 10 + uint32_t(nm[i] - '0');
        if (Has(rpe, "gen_dialogue") && number >= 850) return speaker == "bfy" ? kGrunts : kEnemies;
        return kNone;
    }
    if (!Starts(n, "sound\\")) return kNone;
    const std::vector<std::string_view> p = Parts(n);
    if (p.empty()) return kNone;
    const std::string_view base = p.back();
    if (p[0] == "chars" && p.size() >= 2) {
        const std::string_view d = p[1];
        if (d == "buffy_vocals") return kNone;  // gellar_* and kelly_*: loaded, never played in the survey
        if (EnemyFolder(d)) return kEnemies;
        if (d == "common") {
            if (p.size() > 3) {
                if (p[2] == "footsteps" || p[2] == "cloth") return kFootsteps;
                if (p[2] == "vampires_newset") return kEnemies;
                return kNone;  // weapons, impacts
            }
            // loose files in chars\common, by their prefix
            if (StartsAny(base, {"bvs_swish", "bvs_kick_swish"})) return kNone;
            if (Starts(base, "bvs_cloth")) return kFootsteps;
            if (StartsAny(base, {"bvs_", "bone_brk", "hnd_", "gunk"})) return kNone;
            if (Starts(base, "creature_big")) return kFootsteps;
            if (StartsAny(base, {"vamp_", "mat_", "zombie_", "lamia_", "spine_"})) return kEnemies;
            if (StartsAny(base, {"flames", "im_on_fire"})) return kAmbience;
            return kNone;
        }
        return kNone;
    }
    if (p[0] == "environment") {
        const std::string_view d = p.size() > 2 ? p[1] : std::string_view();
        if (d == "weapons") return kNone;
        if (WaterWord(base)) return kWater;
        if (d == "creatures" || AnimalWord(base)) return kAnimals;
        return kAmbience;  // weather, crowds, doors, movers, rocks and tombstones, fires, fx and the rest: room tones, torches, candles
    }
    return kNone;  // music, gui, anything else
}

}  // namespace soundgroups
