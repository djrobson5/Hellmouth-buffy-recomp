#!/bin/bash
# The in-game menu's look (runtime/app/menu_paint.h), without a window, a game or a graphics card: tools/checks/menu_paint_check.cpp built here (clang++,
# with the painter, the model, the fonts, Dear ImGui's own sources, settings_list.cpp, settings_file.cpp and the made up game of
# tools/checks/fixture/game_info.cpp) and run: each screen of the menu is painted into ImGui's draw lists, rasterized in software and checked (see
# the top of the tool), and the pointer is tried on the hits the painter gave. Prints PASS or FAIL for each check; exits 1 on a FAIL.
# Needs toml++ and Dear ImGui: TOML_INCLUDE and IMGUI, or the ones a CMake build of the game or of Greenlight fetched (out/build/*/_deps, build/*/_deps
# or build/_deps), or they are fetched (git clone of the tags cmake/XbeRecomp.cmake names) into GREENLIGHT_DEPS.
#   tools/checks/check_menu_paint.sh [<folder for the pictures>]   (the screens as PNG files there; none: not written)
source "$(dirname "$0")/common.sh"
check_begin menu-paint
need_toml
need_imgui
P=
if [ -n "${1:-}" ]; then mkdir -p "$1" || exit 1; P=$(cd "$1" && pwd -P); fi
# ImGui's own sources are built once, apart, with their own warnings left alone
for f in imgui imgui_draw imgui_tables imgui_widgets; do
    clang++ -std=c++20 -O1 -w -I"$IMGUI" -c "$IMGUI/$f.cpp" -o "$O/$f.o" || { echo "FAIL  $f.cpp does not compile"; exit 1; } &
done
wait
clang++ -std=c++20 -O1 -g -Wall -Wextra -Wno-missing-field-initializers -Wno-nontrivial-memcall -I"$RT" -I"$IMGUI" -isystem "$TOML_INCLUDE" -DGUIDE_FIXTURE="\"$HERE/fixture/guide.md\"" \
    "$HERE/menu_paint_check.cpp" "$RT/app/menu_paint.cpp" "$RT/app/menu_fonts.cpp" "$RT/app/menu_model.cpp" "$RT/app/settings_list.cpp" "$RT/core/settings_file.cpp" "$RT/core/guide.cpp" \
    "$HERE/fixture/game_info.cpp" "$O"/imgui*.o -o "$O/menu_paint_check" || { echo "FAIL  menu_paint_check does not compile"; exit 1; }
"$O/menu_paint_check" $P
