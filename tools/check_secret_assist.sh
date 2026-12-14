#!/bin/bash
# The rules of the secret-finding assist (src/game/secret_assist.h) that need no game: tools/secret_assist_check.cpp built here (clang++, no libraries) and
# run over made up graphs, positions and screens. Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/check_secret_assist.sh
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/secret-assist"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$REPO/src" "$REPO/tools/secret_assist_check.cpp" -o "$O/secret_assist_check" || { echo "FAIL  secret_assist_check does not compile"; exit 1; }
"$O/secret_assist_check"
