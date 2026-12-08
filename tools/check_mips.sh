#!/bin/bash
# The generated mip chains (sdk/runtime/gpu/mips.cpp and WantsGeneratedMips in texture.cpp), without a window, a GPU or the game:
# tools/mip_check.cpp built here (clang++, -O2) with the two sources and stand-ins for the two guest memory symbols texture.cpp reads.
# Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/check_mips.sh
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/mips"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
clang++ -std=c++20 -O2 -g -Wall -Wextra -I"$REPO/sdk/runtime" "$REPO/tools/mip_check.cpp" "$REPO/sdk/runtime/gpu/mips.cpp" \
    "$REPO/sdk/runtime/gpu/texture.cpp" -o "$O/mip_check" || { echo "FAIL  mip_check does not compile"; exit 1; }
"$O/mip_check"
