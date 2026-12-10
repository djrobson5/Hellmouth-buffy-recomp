#!/bin/bash
# The game-aware settings list (sdk/runtime/app/settings_list.cpp), without a window, a game or a settings file of the player's:
# tools/settings_filter_check.cpp built here (clang++, with settings_list.cpp and settings_file.cpp) once for each of five games and run: a bare game
# (no features, nothing checked: no feature settings, the checked-type ones off, a stale file value for a hidden one ends up off), a game that
# lists everything, one with only a Recomp Achievements id, one whose presets and live_settings name settings the filter removes (the check must
# find them), and Hellmouth's own declaration (src/common/game_info.cpp: the list is every host setting but network.join_ip and
# keyboard.mouse_menus, the same defaults, and the in-game menu loses only mouse_menus, on Windows). Prints PASS or FAIL for each check; exits 1 on a FAIL.
# Needs toml++ (a CMake build of the repo fetches it: out/build/*/_deps or build/*/_deps), or TOML_INCLUDE.
#   tools/check_settings_filter.sh [--menu]   (--menu prints Hellmouth's in-game menu lists for both platforms instead)
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/settings-filter"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
TOML_INCLUDE=${TOML_INCLUDE:-$(ls -d "$REPO"/out/build/*/_deps/tomlplusplus-src/include "$REPO"/build/*/_deps/tomlplusplus-src/include 2>/dev/null | head -1)}
[ -d "$TOML_INCLUDE/toml++" ] || { echo "FAIL  no toml++ (set TOML_INCLUDE, or build the repository once so that CMake fetches it)"; exit 1; }
SDK_SRC="$REPO/sdk/runtime/app/settings_list.cpp $REPO/sdk/runtime/core/settings_file.cpp"
build() {  # build <variant> [extra sources]
    local v=$1
    shift
    clang++ -std=c++20 -O1 -g -Wall -Wextra -Wno-missing-field-initializers -I"$REPO/sdk/runtime" -I"$REPO/src" -isystem "$TOML_INCLUDE" -DVARIANT_"$v" \
        "$REPO/tools/settings_filter_check.cpp" $SDK_SRC "$@" -o "$O/check_$v" || { echo "FAIL  the check does not compile for $v"; exit 1; }
}
if [ "${1:-}" = --menu ]; then
    build HELLMOUTH "$REPO/src/common/game_info.cpp"
    "$O/check_HELLMOUTH" --menu
    exit 0
fi
rc=0
for v in BARE FULL RECOMP BAD; do
    build "$v"
    "$O/check_$v" "$O/data-$v" || rc=1
done
build HELLMOUTH "$REPO/src/common/game_info.cpp"
"$O/check_HELLMOUTH" "$O/data-HELLMOUTH" || rc=1
exit $rc
