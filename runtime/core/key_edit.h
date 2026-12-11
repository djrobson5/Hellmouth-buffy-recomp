#pragma once
// Changing the keyboard and mouse keys from the in-game menu: what each action's keys are, and the rules for changing
// them (a key moves from the action that has it, a hotkey of the port is refused, no key twice on one action). Plain
// functions over keys.h's lists, with no window and no settings, so tools/checks/key_edit_check.cpp checks them anywhere;
// app/keyboard.cpp reads the keys with them and app/overlay.cpp edits with them.
#include <cstdint>
#include <string>
#include <vector>

#include "core/keys.h"

namespace keys {

// each action's keys, in the order they are shown, as the codes of kKeys
struct Map {
    std::vector<uint8_t> vk[kCount];
};

inline bool SameName(const char* a, const char* b) {
    while (*a && *b && (*a | 0x20) == (*b | 0x20)) a++, b++;
    return !*a && !*b;
}

// a key's name as the settings file writes it ("Mouse1", "LShift"), nullptr for a code kKeys does not have
inline const char* NameOf(uint32_t vk) {
    for (const Key& k : kKeys)
        if (k.vk == vk) return k.name;
    return nullptr;
}

inline bool IsMouse(uint32_t vk) { return vk >= 0x01 && vk <= 0x06 && vk != 0x03; }

inline std::string Trim(const std::string& s) {
    size_t a = s.find_first_not_of(" \t"), b = s.find_last_not_of(" \t");
    return a == std::string::npos ? std::string() : s.substr(a, b - a + 1);
}

// "Mouse1, Enter" into codes, in order; the names kKeys does not have go to `unknown` (when given) and are left out
inline std::vector<uint8_t> ParseList(const std::string& text, std::vector<std::string>* unknown = nullptr) {
    std::vector<uint8_t> out;
    size_t start = 0;
    while (start <= text.size()) {
        size_t comma = text.find(',', start);
        std::string name = Trim(text.substr(start, comma == std::string::npos ? std::string::npos : comma - start));
        start = comma == std::string::npos ? text.size() + 1 : comma + 1;
        if (name.empty()) continue;
        bool found = false;
        for (const Key& k : kKeys)
            if (SameName(k.name, name.c_str())) {
                out.push_back(k.vk);
                found = true;
            }
        if (!found && unknown) unknown->push_back(name);
    }
    return out;
}

// codes into the text the settings file holds: "Mouse1, Enter"
inline std::string ListText(const std::vector<uint8_t>& list) {
    std::string out;
    for (uint8_t vk : list) {
        const char* n = NameOf(vk);
        if (!n) continue;
        if (!out.empty()) out += ", ";
        out += n;
    }
    return out;
}

inline Map ParseMap(const std::string texts[kCount], std::vector<std::string>* unknown = nullptr) {
    Map m;
    for (uint32_t a = 0; a < kCount; a++) m.vk[a] = ParseList(texts[a], unknown);
    return m;
}

// The port's own keys, which do their job whatever the game binds: the menu does not let one be given to an action. F10 is
// the menu's own (while it waits for a key, F10 cancels). Windows and a Mac differ at F7; F6 is the Mac's 120 fps switch and
// is kept free on Windows so that a settings file means the same on both. The apostrophe is contact shading's.
struct Hotkey {
    uint8_t vk;
    const char* name;
    const char* windows;
    const char* mac;
};
constexpr Hotkey kHotkeys[] = {
    {0x75, "F6", "is kept for the 120 fps switch", "switches 120 fps on and off"},
    {0x76, "F7", "takes a pair of screenshots, with and without texture packs", "shows the frame rate"},
    {0x77, "F8", "turns the texture packs off and on", "turns the texture packs off and on"},
    {0x79, "F10", "opens this menu", "opens this menu"},
    {0xDB, "[", "turns sharpening off and on", "turns sharpening off and on"},
    {0xDD, "]", "changes the colour look", "changes the colour look"},
    {0xDC, "\\", "takes a screenshot", "takes a screenshot"},
    {0xDE, "'", "turns contact shading off and on", "turns contact shading off and on"},
};

// why the menu does not take this key, as a sentence for the player; empty when it takes it
inline std::string Refusal(uint32_t vk, bool mac) {
    for (const Hotkey& h : kHotkeys)
        if (h.vk == vk) return std::string(h.name) + " can't be used: it " + (mac ? h.mac : h.windows) + ".";
    if (!NameOf(vk)) return "The game can't use that key.";
    return {};
}

struct Outcome {
    bool ok = false;           // the key was taken (also when it was there already)
    uint32_t touched = 0;      // the actions whose keys changed, one bit each
    std::string message;       // a line for the player: what moved, or why not; empty when there is nothing to say
};

inline bool Has(const std::vector<uint8_t>& list, uint32_t vk) {
    for (uint8_t v : list)
        if (v == vk) return true;
    return false;
}

inline void Erase(std::vector<uint8_t>& list, uint32_t vk) {
    for (size_t i = 0; i < list.size();)
        if (list[i] == vk) list.erase(list.begin() + long(i));
        else i++;
}

// Give `vk` to `action`: in place of the key at `slot`, or as one more key when slot is -1 (or past the end). A key another
// action has leaves it ("E was Xbox Black, now Xbox X"); a key the action has already is not put in twice. `labels` names the
// actions for that line.
inline Outcome Bind(Map& m, Action action, int slot, uint32_t vk, const char* const labels[kCount], bool mac) {
    Outcome o;
    if (std::string why = Refusal(vk, mac); !why.empty()) {
        o.message = why;
        return o;
    }
    o.ok = true;
    std::vector<uint8_t>& mine = m.vk[action];
    const bool replace = slot >= 0 && size_t(slot) < mine.size();
    if (replace && mine[size_t(slot)] == vk) return o;                  // the same key again: nothing changes
    if (!replace && Has(mine, vk)) return o;                            // already one of its keys
    // the others that have it lose it
    std::string from;
    for (uint32_t a = 0; a < kCount; a++) {
        if (a == uint32_t(action) || !Has(m.vk[a], vk)) continue;
        Erase(m.vk[a], vk);
        o.touched |= 1u << a;
        if (!from.empty()) from += ", ";
        from += labels[a];
    }
    if (!from.empty()) o.message = std::string(NameOf(vk)) + " was " + from + ", now " + labels[action];
    if (replace) {
        if (Has(mine, vk)) mine.erase(mine.begin() + slot);  // the key was already on another slot: the replaced one just goes
        else mine[size_t(slot)] = uint8_t(vk);
    } else {
        mine.push_back(uint8_t(vk));
    }
    o.touched |= 1u << action;
    return o;
}

// take the key at `slot` away from `action`
inline Outcome Remove(Map& m, Action action, int slot) {
    Outcome o;
    std::vector<uint8_t>& mine = m.vk[action];
    if (slot < 0 || size_t(slot) >= mine.size()) return o;
    mine.erase(mine.begin() + slot);
    o.ok = true;
    o.touched = 1u << action;
    return o;
}

// every action's keys back to the defaults (`defaults`: each action's text, as the settings file has it by default)
inline Outcome Reset(Map& m, const std::string defaults[kCount]) {
    Outcome o;
    Map d = ParseMap(defaults);
    for (uint32_t a = 0; a < kCount; a++)
        if (m.vk[a] != d.vk[a]) o.touched |= 1u << a;
    m = d;
    o.ok = true;
    o.message = "The keys are back to the defaults.";
    return o;
}

}  // namespace keys

namespace keys {
// app/keyboard.cpp
Map Current();                                // the keys now, from the settings
void Apply(const Map& m, uint32_t touched);   // make `m` the keys: the settings text of the touched actions, and what the game reads
}  // namespace keys
