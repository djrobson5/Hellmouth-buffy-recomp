#!/bin/bash
# The game-aware settings list (runtime/app/settings_list.cpp), without a window, a game or a settings file of the player's:
# tools/checks/settings_filter_check.cpp built here (clang++, with settings_list.cpp and settings_file.cpp) once for each of five games and run: a bare
# game (no features, nothing checked: no feature settings, the checked-type ones off, a stale file value for a hidden one ends up off), a game that
# lists everything, one with only a Recomp Achievements id, one whose presets and live_settings name settings the filter removes (the check must
# find them), and the fixture game's declaration (tools/checks/fixture/game_info.cpp, shaped like a real game's: the list is every host setting but
# network.join_ip and keyboard.mouse_menus, the same defaults, and the in-game menu loses only mouse_menus, on Windows). A real game's own
# declaration is checked by the game, against its stored --describe-settings. Prints PASS or FAIL for each check; exits 1 on a FAIL.
# Needs toml++: TOML_INCLUDE, or one a CMake build fetched (out/build/*/_deps or build/*/_deps), or it is fetched into GREENLIGHT_DEPS.
#   tools/checks/check_settings_filter.sh [--menu]   (--menu prints the fixture game's in-game menu lists for both platforms instead)
source "$(dirname "$0")/common.sh"
check_begin settings-filter
need_toml
SDK_SRC="$RT/app/settings_list.cpp $RT/core/settings_file.cpp $RT/core/guide.cpp"
build() {  # build <variant> [extra sources]
    local v=$1
    shift
    clang++ -std=c++20 -O1 -g -Wall -Wextra -Wno-missing-field-initializers -I"$RT" -isystem "$TOML_INCLUDE" -DVARIANT_"$v" \
        "$HERE/settings_filter_check.cpp" $SDK_SRC "$@" -o "$O/check_$v" || { echo "FAIL  the check does not compile for $v"; exit 1; }
}
if [ "${1:-}" = --menu ]; then
    build FIXTURE "$HERE/fixture/game_info.cpp"
    "$O/check_FIXTURE" --menu
    exit 0
fi
rc=0
for v in BARE FULL RECOMP BAD; do
    build "$v"
    "$O/check_$v" "$O/data-$v" || rc=1
done
build FIXTURE "$HERE/fixture/game_info.cpp"
"$O/check_FIXTURE" "$O/data-FIXTURE" || rc=1
exit $rc
