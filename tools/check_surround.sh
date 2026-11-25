#!/bin/bash
# The 5.1 pan gains and the choice of the speaker mode (sdk/runtime/audio/surround.h): tools/surround_check.cpp built here (clang++, no
# libraries) and run over directions, settings and device channel counts.
# No game, no window, no sound device. Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/check_surround.sh
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/surround"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$REPO/sdk/runtime" "$REPO/tools/surround_check.cpp" -o "$O/surround_check" || { echo "FAIL  surround_check does not compile"; exit 1; }
"$O/surround_check"
