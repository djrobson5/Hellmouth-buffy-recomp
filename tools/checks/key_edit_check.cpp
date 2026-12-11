// The rules for changing a key from the in-game menu (runtime/core/key_edit.h), run on this machine with no window, game or
// settings file: the text a settings file holds and back, a key moved from the action that had it, one more key, a key taken away,
// no key twice on an action, the port's own hotkeys and keys the game has no code for refused (nothing changes), every other key of
// keys::kKeys accepted, and the keys put back to the defaults (with a game's own default). Prints PASS or FAIL for each check.
// tools/checks/check_key_edit.sh builds and runs it.
#include <cstdio>
#include <string>
#include <vector>

#include "core/key_edit.h"

using namespace keys;

namespace {

int g_fail = 0, g_pass = 0;
void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    (ok ? g_pass : g_fail)++;
}
void Check(bool ok, const std::string& what) { Check(ok, what.c_str()); }

uint8_t Vk(const char* name) {
    for (const Key& k : kKeys)
        if (SameName(k.name, name)) return k.vk;
    std::printf("FAIL  no key named %s\n", name);
    g_fail++;
    return 0;
}

// the defaults as the settings hold them, with `black` as a game may set it
Map Defaults(std::string texts[kCount], const char* black = nullptr) {
    for (uint32_t a = 0; a < kCount; a++) texts[a] = kDefaults[a];
    if (black) texts[kBlack] = black;
    return ParseMap(texts);
}

std::string Text(const Map& m, Action a) { return ListText(m.vk[a]); }

}  // namespace

int main() {
    std::string texts[kCount];
    const Map base = Defaults(texts);

    // the text
    Check(ListText(ParseList("Mouse1, Enter")) == "Mouse1, Enter", "text: \"Mouse1, Enter\" round-trips");
    Check(ListText(ParseList(" mouse1 ,ENTER,, ")) == "Mouse1, Enter", "text: case, spaces and empty entries are read, and written the same way every time");
    {
        std::vector<std::string> unknown;
        std::vector<uint8_t> l = ParseList("Q, Banana, Space", &unknown);
        Check(l.size() == 2 && unknown.size() == 1 && unknown[0] == "Banana", "text: a name the game has no key for is reported and left out");
    }
    Check(ListText({}) == "" && ParseList("").empty(), "text: no keys is the empty text, and back");
    {
        bool same = true;
        for (uint32_t a = 0; a < kCount; a++) same = same && ListText(ParseList(kDefaults[a])) == kDefaults[a];
        Check(same, "text: every default key list round-trips as written");
    }
    {
        std::vector<std::string> unknown;
        ParseMap(texts, &unknown);
        Check(unknown.empty(), "text: every name in the defaults is a key of kKeys");
    }
    {
        bool unique = true;
        for (uint32_t i = 0; i < kKeyCount; i++)
            for (uint32_t j = i + 1; j < kKeyCount; j++) unique = unique && kKeys[i].vk != kKeys[j].vk && !SameName(kKeys[i].name, kKeys[j].name);
        Check(unique, "kKeys: no name or code twice");
    }

    // replacing a key
    {
        Map m = base;
        Outcome o = Bind(m, kX, 0, Vk("Z"), kLabels, true);  // X is "Q" by default
        Check(o.ok && Text(m, kX) == "Z" && o.touched == (1u << kX) && o.message.empty(), "replace: Z takes Q's place on X, nothing else touched, nothing to say");
    }
    {
        Map m = base;
        Outcome o = Bind(m, kA, 1, Vk("Space"), kLabels, true);  // A is "Mouse1, Enter"; Space was Right trigger's
        Check(o.ok && Text(m, kA) == "Mouse1, Space" && Text(m, kRightTrigger) == "Mouse3", "replace: the second of two keys changes, the first stays");
    }
    {
        Map m = base;
        Outcome o = Bind(m, kA, 0, Vk("Mouse1"), kLabels, true);
        Check(o.ok && o.touched == 0 && m.vk[kA] == base.vk[kA], "replace: the same key again changes nothing");
    }
    {
        Map m = base;
        Outcome o = Bind(m, kA, 0, Vk("Enter"), kLabels, true);  // Enter is already A's second key: Mouse1 goes, no key twice
        Check(o.ok && Text(m, kA) == "Enter" && o.touched == (1u << kA), "replace: a key the action has on another slot is not doubled; the replaced one goes");
    }

    // adding a key
    {
        Map m = base;
        Outcome o = Bind(m, kMoveUp, -1, Vk("Numpad8"), kLabels, true);
        Check(o.ok && Text(m, kMoveUp) == "W, Numpad8" && o.touched == (1u << kMoveUp), "add: one more key after the others");
    }
    {
        Map m = base;
        Outcome o = Bind(m, kRightStick, -1, Vk("F"), kLabels, true);  // right stick click has no key by default
        Check(o.ok && Text(m, kRightStick) == "F", "add: an action with no keys takes its first");
    }
    {
        Map m = base;
        Outcome o = Bind(m, kA, -1, Vk("Enter"), kLabels, true);
        Check(o.ok && o.touched == 0 && Text(m, kA) == "Mouse1, Enter", "add: a key the action has already is not added twice");
    }
    {
        Map m = base;
        Outcome o = Bind(m, kMoveUp, 7, Vk("Numpad8"), kLabels, true);
        Check(o.ok && Text(m, kMoveUp) == "W, Numpad8", "add: a slot past the end adds");
    }

    // a key another action has moves
    {
        Map m = base;
        Outcome o = Bind(m, kX, 0, Vk("E"), kLabels, true);  // E is Black's
        Check(o.ok && Text(m, kX) == "E" && Text(m, kBlack).empty() && o.touched == ((1u << kX) | (1u << kBlack)), "move: E leaves Black and goes to X");
        Check(o.message == "E was Xbox Black, now Xbox X", std::string("move: the line says so (\"") + o.message + "\")");
    }
    {
        Map m = base;
        m.vk[kY].push_back(Vk("Q"));  // a settings file may have one key on two actions: both lose it
        Outcome o = Bind(m, kMoveUp, -1, Vk("Q"), kLabels, true);
        Check(o.ok && Text(m, kX).empty() && Text(m, kY) == "Mouse2" && Text(m, kMoveUp) == "W, Q", "move: a key two other actions had leaves both");
        Check(o.message == "Q was Xbox X, Xbox Y, now Move forward", std::string("move: the line names both (\"") + o.message + "\")");
    }
    {
        Map m = base;
        Outcome o = Bind(m, kStart, 0, Vk("Esc"), kLabels, true);
        Check(o.ok && o.touched == 0, "Esc: Start's own default key can be picked again");
        o = Bind(m, kA, -1, Vk("Esc"), kLabels, true);
        Check(o.ok && Text(m, kA) == "Mouse1, Enter, Esc" && Text(m, kStart).empty(), "Esc: can be given to another action (Start loses it)");
    }
    {
        Map m = base;
        Outcome o = Bind(m, kA, 0, Vk("Mouse2"), kLabels, true);  // Mouse2 is Y's
        Check(o.ok && Text(m, kA) == "Mouse2, Enter" && Text(m, kY).empty(), "move: a mouse button moves like a key");
    }

    // refused
    {
        struct H {
            const char* name;
            uint8_t vk;
        } hot[] = {{"F6", 0x75}, {"F7", 0x76}, {"F8", 0x77}, {"F10", 0x79}, {"[", 0xDB}, {"]", 0xDD}, {"\\", 0xDC}, {"'", 0xDE}};
        for (bool mac : {false, true})
            for (const H& h : hot) {
                Map m = base;
                Outcome o = Bind(m, kA, -1, h.vk, kLabels, mac);
                std::string want = std::string(h.name) + " can't be used: it ";
                bool same = true;
                for (uint32_t a = 0; a < kCount; a++) same = same && m.vk[a] == base.vk[a];
                Check(!o.ok && o.touched == 0 && same && o.message.rfind(want, 0) == 0,
                      std::string("refused: ") + h.name + (mac ? " on a Mac" : " on Windows") + " (\"" + o.message + "\"), nothing changes");
            }
        Map m = base;
        Check(Bind(m, kA, -1, 0x76, kLabels, true).message == "F7 can't be used: it shows the frame rate.", "refused: F7 on a Mac is the frame rate");
        Check(Bind(m, kA, -1, 0x76, kLabels, false).message ==
                  "F7 can't be used: it takes a pair of screenshots, with and without texture packs.", "refused: F7 on Windows is the pair of screenshots");
    }
    {
        Map m = base;
        for (uint32_t vk : {0x5Bu, 0x2Cu, 0x03u, 0u, 256u, 0xE5u}) {
            Outcome o = Bind(m, kA, -1, vk, kLabels, true);
            Check(!o.ok && o.touched == 0 && o.message == "The game can't use that key.", "refused: a code the game has no key for says so");
        }
    }
    {
        // every key of kKeys but the hotkeys can be bound; the hotkeys that are in kKeys are all refused
        bool all_ok = true, all_refused = true;
        int hotkeys_in_kkeys = 0;
        for (const Key& k : kKeys) {
            bool hot = false;
            for (const Hotkey& h : kHotkeys) hot = hot || h.vk == k.vk;
            Map m = base;
            Outcome o = Bind(m, kRightStick, -1, k.vk, kLabels, false);
            if (hot) {
                hotkeys_in_kkeys++;
                all_refused = all_refused && !o.ok;
            } else {
                all_ok = all_ok && o.ok && Has(m.vk[kRightStick], k.vk);
            }
        }
        Check(all_ok, "every key of kKeys that is not a hotkey can be bound");
        Check(all_refused && hotkeys_in_kkeys == 4, "the hotkeys in kKeys (F6, F7, F8 and the apostrophe) are all refused");
    }

    // taking a key away
    {
        Map m = base;
        Outcome o = Remove(m, kA, 0);
        Check(o.ok && Text(m, kA) == "Enter" && o.touched == (1u << kA), "remove: the key goes, the other stays");
        o = Remove(m, kA, 0);
        Check(o.ok && m.vk[kA].empty() && ListText(m.vk[kA]).empty(), "remove: the last key leaves the action with none");
        o = Remove(m, kA, 0);
        Check(!o.ok && o.touched == 0, "remove: nothing to take away does nothing");
        o = Remove(m, kB, 5);
        Check(!o.ok && o.touched == 0 && Text(m, kB) == "LCtrl, Backspace", "remove: a slot that is not there does nothing");
    }

    // the defaults
    {
        Map m = base;
        Bind(m, kX, 0, Vk("E"), kLabels, true);
        Remove(m, kA, 0);
        m.vk[kDpadUp].push_back(Vk("Numpad8"));
        Outcome o = Reset(m, texts);
        bool same = true;
        for (uint32_t a = 0; a < kCount; a++) same = same && m.vk[a] == base.vk[a] && ListText(m.vk[a]) == kDefaults[a];
        Check(o.ok && same, "reset: every action has its default keys again");
        Check(o.touched == ((1u << kX) | (1u << kBlack) | (1u << kA) | (1u << kDpadUp)), "reset: only the actions that differed are touched");
        Check(!o.message.empty(), "reset: says so");
        o = Reset(m, texts);
        Check(o.ok && o.touched == 0, "reset: again changes nothing");
    }
    {
        // a game's own default (GameInfo::key_defaults) is what reset goes back to
        std::string game[kCount];
        const Map gm = Defaults(game, "Tab, Numpad0");
        Map m = base;
        Outcome o = Reset(m, game);
        Check(o.ok && Text(m, kBlack) == "Tab, Numpad0" && o.touched == (1u << kBlack) && m.vk[kBlack] == gm.vk[kBlack], "reset: goes to the game's own default where it has one");
    }

    // the edited text, as the settings file holds it, read again
    {
        Map m = base;
        Bind(m, kX, 0, Vk("E"), kLabels, true);
        Bind(m, kMoveUp, -1, Vk("Numpad8"), kLabels, true);
        std::string out[kCount];
        for (uint32_t a = 0; a < kCount; a++) out[a] = ListText(m.vk[a]);
        Map again = ParseMap(out);
        bool same = true;
        for (uint32_t a = 0; a < kCount; a++) same = same && again.vk[a] == m.vk[a];
        Check(same, "text: an edited map written out and read again is the same map");
    }

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
