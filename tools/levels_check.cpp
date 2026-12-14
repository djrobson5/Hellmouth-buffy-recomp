// The rules of the level table that need no game (src/game/levels.h), run on this machine with no window, game or disc: the secret count read from a
// line's parameters (the real lines of the disc's mission list, and made up ones for the edges) and the totals of a table. Prints PASS or FAIL for
// each check. tools/check_levels.sh builds and runs it.
#include <cstdio>
#include <string>

#include "game/levels.h"

using namespace levels;

namespace {

int g_fail = 0, g_pass = 0;
void Check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    (ok ? g_pass : g_fail)++;
}
void Check(bool ok, const std::string& what) { Check(ok, what.c_str()); }

void Count(const char* params, int want) {
    const int got = SecretCount(params);
    Check(got == want, std::string("SecretCount(\"") + params + "\") is " + std::to_string(got) + ", want " + std::to_string(want));
}

}  // namespace

int main() {
    // the parameters of lines of the disc's mission list, as the game holds them
    Count("nocopydialog:1 AbilityLevel:1 LoadInventory:0 ResetHealth:0 secretcount:1 introtext=Spanish_Mission|Outskirts_of_Sunnydale|Sunday,_11:53PM introtexttime=7 introtextlocation=1", 1);
    Count("nocopydialog:1 AbilityLevel:1 LoadInventory:1 ResetHealth:0 secretcount:0 reduceresmesh:0", 0);
    Count("nocopydialog:1 AbilityLevel:1 LoadInventory:1 ResetHealth:0 secretcount:5", 5);
    Count("AbilityLevel:1 LoadInventory:1 ResetHealth:1 secretcount:0", 0);
    // the edges: no key (HUB04), nothing at all, the key in another case, at the start, two digits, no number, another word that ends in it
    Count("AbilityLevel:1 LoadInventory:1 ResetHealth:1", 0);
    Count("", 0);
    Count("SecretCount:3 AbilityLevel:1", 3);
    Count("secretcount:12", 12);
    Count("secretcount: 4", 0);
    Count("secretcount:x", 0);
    Count("secretcount:", 0);
    Count("notsecretcount:7 secretcount:2", 2);
    Count("notsecretcount:7", 0);

    std::vector<Entry> table = {{"M00_SpanishMission_1", false, 1}, {"M00_SpanishMission_2", false, 0}, {"HUB04", false, 0},
                                {"M01_Highschool_3", false, 2},   {"Arena01", true, 0}};
    size_t with = 99;
    Check(TotalSecrets(table, &with) == 3 && with == 2, "TotalSecrets adds the levels' secrets and counts the levels that have any");
    Check(TotalSecrets({}) == 0, "TotalSecrets of an empty table is 0");

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
