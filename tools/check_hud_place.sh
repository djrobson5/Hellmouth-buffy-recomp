#!/bin/bash
# The rule that places a piece of the HUD in a wide frame (src/game/hud_place.h), without a window, a game or a settings file:
# tools/hud_place_check.cpp built here (clang++, no libraries) and run over made up pieces: left, right, across the middle, the wide TIP box,
# a full width draw, widescreen off, the setting off, an ultrawide frame and the HUD item's viewport against its ring's quad.
# Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/check_hud_place.sh
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/hud-place"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$REPO/src" "$REPO/tools/hud_place_check.cpp" -o "$O/hud_place_check" || { echo "FAIL  hud_place_check does not compile"; exit 1; }
"$O/hud_place_check"
