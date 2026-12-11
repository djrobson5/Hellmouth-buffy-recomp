#!/bin/bash
# The rules for changing a key from the in-game menu (runtime/core/key_edit.h), without a window, a game or a settings file:
# tools/checks/key_edit_check.cpp built here (clang++, no libraries) and run over the text of the settings, replacing, adding, moving, removing,
# the refused hotkeys and the reset. Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/checks/check_key_edit.sh
source "$(dirname "$0")/common.sh"
check_begin key-edit
clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$RT" "$HERE/key_edit_check.cpp" -o "$O/key_edit_check" || { echo "FAIL  key_edit_check does not compile"; exit 1; }
"$O/key_edit_check"
