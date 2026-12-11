#!/bin/bash
# The in-game menu's look (sdk/runtime/app/menu_paint.h), without a window, a game or a graphics card: tools/menu_paint_check.cpp built here (clang++, with
# the painter, the model, the fonts, Dear ImGui's own sources, settings_list.cpp, settings_file.cpp and Hellmouth's own src/common/game_info.cpp) and run:
# each screen of the menu is painted into ImGui's draw lists, rasterized in software and checked (see the top of the tool), and the pointer is tried on
# the hits the painter gave. Prints PASS or FAIL for each check; exits 1 on a FAIL.
# Needs toml++ and Dear ImGui (a CMake build of the repo fetches both: out/build/*/_deps or build/*/_deps, or build/_deps for ImGui), or TOML_INCLUDE and IMGUI.
#   tools/check_menu_paint.sh [<folder for the pictures>]   (the screens as PNG files there; none: not written)
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/menu-paint"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
TOML_INCLUDE=${TOML_INCLUDE:-$(ls -d "$REPO"/out/build/*/_deps/tomlplusplus-src/include "$REPO"/build/*/_deps/tomlplusplus-src/include 2>/dev/null | head -1)}
[ -d "$TOML_INCLUDE/toml++" ] || { echo "FAIL  no toml++ (set TOML_INCLUDE, or build the repository once so that CMake fetches it)"; exit 1; }
IMGUI=${IMGUI:-$(ls -d "$REPO"/build/_deps/imgui-src "$REPO"/out/build/*/_deps/imgui-src "$REPO"/build/*/_deps/imgui-src 2>/dev/null | head -1)}
[ -f "$IMGUI/imgui.h" ] || { echo "FAIL  no Dear ImGui (set IMGUI, or build the repository once so that CMake fetches it)"; exit 1; }
RT="$REPO/sdk/runtime"
P=
if [ -n "${1:-}" ]; then mkdir -p "$1" || exit 1; P=$(cd "$1" && pwd -P); fi
# ImGui's own sources are built once, apart, with their own warnings left alone
for f in imgui imgui_draw imgui_tables imgui_widgets; do
    clang++ -std=c++20 -O1 -w -I"$IMGUI" -c "$IMGUI/$f.cpp" -o "$O/$f.o" || { echo "FAIL  $f.cpp does not compile"; exit 1; } &
done
wait
clang++ -std=c++20 -O1 -g -Wall -Wextra -Wno-missing-field-initializers -Wno-nontrivial-memcall -I"$RT" -I"$REPO/src" -I"$IMGUI" -isystem "$TOML_INCLUDE" \
    "$REPO/tools/menu_paint_check.cpp" "$RT/app/menu_paint.cpp" "$RT/app/menu_fonts.cpp" "$RT/app/menu_model.cpp" "$RT/app/settings_list.cpp" "$RT/core/settings_file.cpp" \
    "$REPO/src/common/game_info.cpp" "$O"/imgui*.o -o "$O/menu_paint_check" || { echo "FAIL  menu_paint_check does not compile"; exit 1; }
"$O/menu_paint_check" $P
