#!/bin/bash
# The rules of the level table (src/game/levels.h), without a window, a game or a disc: tools/levels_check.cpp built here (clang++, no libraries) and run over
# made up and real parameter strings of the mission list, and over a table. Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/check_levels.sh
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/levels"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$REPO/src" "$REPO/tools/levels_check.cpp" -o "$O/levels_check" || { echo "FAIL  levels_check does not compile"; exit 1; }
"$O/levels_check"
