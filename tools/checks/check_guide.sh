#!/bin/bash
# A game's guide (runtime/core/guide.h), without a window, a game or a guide of any real game: tools/checks/guide_check.cpp built here (clang++, no libraries,
# with the sanitizers) and run over the made up guide of tools/checks/fixture/guide.md and strings of its own: the front matter, headings, parts, boxes, bold,
# plain text for what the format lacks, the facts box rule, sections, your place, where the game looks for the guide, and broken input. Prints PASS or FAIL
# for each check; exits 1 on a FAIL.
#   tools/checks/check_guide.sh
source "$(dirname "$0")/common.sh"
check_begin guide
clang++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -I"$RT" \
    "$HERE/guide_check.cpp" "$RT/core/guide.cpp" -o "$O/guide_check" || { echo "FAIL  guide_check does not compile"; exit 1; }
"$O/guide_check" "$HERE/fixture/guide.md" "$O/work"
