// Acceptance test for the touch controls' settings (T142, Q452): the host settings list holds
//   [touch] controls = auto | off      (Auto: shown on a touch screen until a controller is used)
//   [touch] size     = small | medium | large
//   [touch] opacity  = a number the menu shows as a slider
// Built with the SDK's settings list and the checks' made up game (sdk/tools/checks/fixture/game_info.cpp).
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

#include "app/app.h"

namespace app {
// as the SDK's settings check (sdk/tools/checks/settings_filter_check.cpp): the SDK's values, then what the game's declaration turns off
Settings& Get() {
    static Settings s = [] {
        Settings d;
        ApplyGameSettings(d);
        return d;
    }();
    return s;
}
const std::vector<std::string>& ScreenNames() {
    static const std::vector<std::string> n{"main"};
    return n;
}
}  // namespace app

static int g_fail = 0;
static void Check(bool ok, const std::string& what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what.c_str());
    if (!ok) g_fail++;
}

const cfg::Desc* Find(const std::vector<cfg::Desc>& l, const char* section, const char* key) {
    for (const cfg::Desc& d : l)
        if (d.section && d.key && std::strcmp(d.section, section) == 0 && std::strcmp(d.key, key) == 0) return &d;
    return nullptr;
}

bool Choices(const cfg::Desc* d, std::vector<std::string> want) {
    if (!d || d->type != cfg::Type::Choice || d->choices.size() != want.size()) return false;
    for (size_t i = 0; i < want.size(); i++)
        if (want[i] != d->choices[i]) return false;
    return true;
}

int main() {
    const std::vector<cfg::Desc> l = app::SettingsList();
    Check(Choices(Find(l, "touch", "controls"), {"auto", "off"}), "[touch] controls: auto or off, auto first");
    Check(Choices(Find(l, "touch", "size"), {"small", "medium", "large"}), "[touch] size: small, medium or large");
    const cfg::Desc* o = Find(l, "touch", "opacity");
    Check(o && (o->type == cfg::Type::Int || o->type == cfg::Type::Float) && o->max > o->min, "[touch] opacity: a number with a range (a slider)");
    std::printf("%s\n", g_fail ? "touch settings acceptance: some checks did not pass" : "touch settings acceptance: all passed");
    return g_fail ? 1 : 0;
}
