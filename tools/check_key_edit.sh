#!/bin/bash
# The rules for changing a key from the in-game menu (sdk/runtime/core/key_edit.h), without a window, a game or a settings file:
# tools/key_edit_check.cpp built here (clang++, no libraries) and run over the text of the settings, replacing, adding, moving, removing,
# the refused hotkeys and the reset. Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/check_key_edit.sh
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/key-edit"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$REPO/sdk/runtime" "$REPO/tools/key_edit_check.cpp" -o "$O/key_edit_check" || { echo "FAIL  key_edit_check does not compile"; exit 1; }
"$O/key_edit_check"
