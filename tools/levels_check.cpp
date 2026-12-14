// The rules of the level table that need no game (src/game/levels.h), run on this machine with no window, game or disc: the secret count read from a
// line's parameters (the real lines of the disc's mission list, and made up ones for the edges), the totals of a table, the lookup of a level by the
// name a list holds, and the text of a list's row (the name and the count after it, the name shortened and never the count). Prints PASS or FAIL for
// each check. tools/check_levels.sh builds and runs it.
#include <cstdio>
#include <cstring>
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

// a stand in for the font: 8 units a character, 4 for the narrow ones
int Width(const std::string& s) {
    int w = 0;
    for (char c : s) w += std::strchr("il.,' ", c) ? 4 : 8;
    return w;
}

std::string Fit(const std::string& name, int found, int total, int max) { return Label(name, found, total, max, Width); }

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

    std::vector<Entry> table = {{"M00_SpanishMission_1", false, 1, ""}, {"M00_SpanishMission_2", false, 0, ""}, {"HUB04", false, 0, ""},
                                {"M01_Highschool_3", false, 2, ""},   {"Arena01", true, 0, ""}};
    size_t with = 99;
    Check(TotalSecrets(table, &with) == 3 && with == 2, "TotalSecrets adds the levels' secrets and counts the levels that have any");
    Check(TotalSecrets({}) == 0, "TotalSecrets of an empty table is 0");

    // the count text
    Check(SecretsText(1, 1) == "1/1", "SecretsText(1, 1) is 1/1");
    Check(SecretsText(0, 3) == "0/3", "SecretsText(0, 3) is 0/3: nothing found yet shows");
    Check(SecretsText(2, 1) == "2/1", "SecretsText(2, 1) is 2/1: found over the total is shown as it is");
    Check(SecretsText(1, 0).empty() && SecretsText(0, 0).empty() && SecretsText(5, -1).empty(), "a total of 0 or less shows no count");
    Check(SecretsText(-4, 2) == "0/2", "a negative found shows as 0");

    // the lookup by the name a list holds
    std::vector<Entry> named = {{"M05_Sunken_4", false, 0, "Sunken Church, Altar"},
                                {"M02_Bronze_0", false, 0, "Sunken Church, Altar "},
                                {"M00_SpanishMission_1", false, 1, "Spanish Mission, Canyon"},
                                {"M12_BRONZE-ENDING", false, 0, "The Bronze, Epilogue"}};
    Check(FindByName(named, "Spanish Mission, Canyon") == 2, "FindByName finds a name");
    Check(FindByName(named, "SPANISH mission, canyon") == 2, "FindByName ignores case, as the game's lookups do");
    Check(FindByName(named, "Sunken Church, Altar") == 0 && FindByName(named, "Sunken Church, Altar ") == 1,
          "FindByName tells the two altars apart: the name with a trailing space is its own");
    Check(FindByName(named, "Nowhere") == named.size() && FindByName({}, "x") == 0, "FindByName: not found is the table's size");

    // a row's text, in a row 260 units wide
    Check(Fit("Spanish Mission, Canyon", 1, 1, 260) == "Spanish Mission, Canyon  1/1", "a name that fits gets the count after it, two spaces apart");
    Check(Fit("Spanish Mission, Canyon", 0, 1, 260) == "Spanish Mission, Canyon  0/1", "nothing found shows 0/1");
    Check(Fit("High School, Gymnasium", 2, 1, 400) == "High School, Gymnasium  2/1", "found over the total is shown as it is");
    Check(Fit("Library, Gang Meeting 4", 0, 0, 260) == "Library, Gang Meeting 4", "a level with no secrets keeps its name, nothing added");
    Check(Fit("Library, Gang Meeting 4", 0, 0, 20) == "Library, Gang Meeting 4", "a level with no count is left to the row's own fitting, however narrow");
    Check(Fit("Sunken Church, Altar ", 1, 3, 400) == "Sunken Church, Altar  1/3", "a name's trailing space doesn't widen the gap");
    {
        const std::string name = "Dreamers' Realm, Islands and then some more";
        const std::string got = Fit(name, 2, 3, 260);
        const size_t dots = got.find("...");
        Check(dots != std::string::npos && got.substr(dots) == "...  2/3", "a name too wide is cut with dots and the count stays after them: " + got);
        Check(Width(got) <= 260, "the cut label fits the row: " + std::to_string(Width(got)));
        // one more letter of the name would not fit: it isn't cut more than it has to be
        Check(dots != std::string::npos && Width(name.substr(0, dots + 1) + "...  2/3") > 260, "no more is cut than has to be");
        Check(got.compare(0, dots, name, 0, dots) == 0, "what is left of the name is its start");
    }
    {
        const std::string got = Fit("Spanish Mission, Canyon", 12, 12, 148);
        Check(got.size() > 7 && got.substr(got.size() - 7) == "  12/12" && Width(got) <= 148, "a two digit count keeps both numbers: " + got);
    }
    Check(Fit("Spanish Mission, Canyon", 1, 1, 10) == "...  1/1", "a row too narrow even for the count keeps the dots and the count");
    Check(Fit("", 1, 2, 260) == "  1/2", "an empty name still gets its count");
    {
        // every name on the disc with a count, as the fake font draws it in a row 260 wide: the count is always the last thing in the label
        const char* names[] = {"Spanish Mission, Canyon", "High School, Gymnasium", "Dreamers' Realm, Maze", "Library, Gang Meeting 5",
                               "Foundry, Conveyor System", "Sunken Church, Tunnels", "The Bronze, Back Alleys"};
        bool ok = true;
        for (const char* n : names) {
            const std::string got = Fit(n, 1, 2, 260);
            ok = ok && got.size() >= 5 && got.compare(got.size() - 5, 5, "  1/2") == 0 && Width(got) <= 260;
        }
        Check(ok, "real names: each label ends with its count and fits");
    }

    std::printf("%d passed, %d failed\n", g_pass, g_fail);
    return g_fail ? 1 : 0;
}
