#!/bin/bash
# The rules that sort the game's sounds into the player's sound sliders (src/game/sound_group_rules.h), without a window, a game or a settings file:
# tools/sound_groups_check.cpp built here (clang++, no libraries) and run over made up names (one for each rule and its edges). With a list of the
# disc's sound names, every name of it is also checked against the group the survey gave it (~/Projects/Buffy-steps/issue15-audio-survey/sound-names.tsv: the
# name in the first column and the survey's group in the second; the list is the game's data and is not in the repository). Prints PASS or FAIL for
# each check; exits 1 on a FAIL.
#   tools/check_sound_groups.sh [sound-names.tsv]       (or SOUND_NAMES_TSV in the environment)
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/sound-groups"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$REPO/src" "$REPO/tools/sound_groups_check.cpp" -o "$O/sound_groups_check" || { echo "FAIL  sound_groups_check does not compile"; exit 1; }
"$O/sound_groups_check" ${1:-${SOUND_NAMES_TSV:-}}
