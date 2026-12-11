#!/bin/bash
# The in-game menu's model (sdk/runtime/app/menu_model.h), without a window, a game or a settings file: tools/menu_model_check.cpp built here
# (clang++, with the model, settings_list.cpp, settings_file.cpp and Hellmouth's own src/common/game_info.cpp) and run over scripted buttons, keys
# and times. Prints PASS or FAIL for each check; exits 1 on a FAIL.
# Needs toml++ (a CMake build of the repo fetches it: out/build/*/_deps or build/*/_deps), or TOML_INCLUDE.
#   tools/check_menu_model.sh
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/menu-model"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
TOML_INCLUDE=${TOML_INCLUDE:-$(ls -d "$REPO"/out/build/*/_deps/tomlplusplus-src/include "$REPO"/build/*/_deps/tomlplusplus-src/include 2>/dev/null | head -1)}
[ -d "$TOML_INCLUDE/toml++" ] || { echo "FAIL  no toml++ (set TOML_INCLUDE, or build the repository once so that CMake fetches it)"; exit 1; }
RT="$REPO/sdk/runtime"
clang++ -std=c++20 -O1 -g -Wall -Wextra -Wno-missing-field-initializers -I"$RT" -I"$REPO/src" -isystem "$TOML_INCLUDE" \
    "$REPO/tools/menu_model_check.cpp" "$RT/app/menu_model.cpp" "$RT/app/settings_list.cpp" "$RT/core/settings_file.cpp" "$REPO/src/common/game_info.cpp" \
    -o "$O/menu_model_check" || { echo "FAIL  menu_model_check does not compile"; exit 1; }
"$O/menu_model_check"
