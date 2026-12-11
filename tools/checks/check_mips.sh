#!/bin/bash
# The generated mip chains (runtime/gpu/mips.cpp and WantsGeneratedMips in texture.cpp), without a window, a GPU or the game:
# tools/checks/mip_check.cpp built here (clang++, -O2) with the two sources and stand-ins for the two guest memory symbols texture.cpp reads.
# Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/checks/check_mips.sh
# Compiles gpu/state.h with no game: GREENLIGHT_STATE_XDK=<build> (default 4432) picks the XDK whose render state numbers it takes.
source "$(dirname "$0")/common.sh"
check_begin mips
clang++ -std=c++20 -O2 -g -Wall -Wextra $XDKFLAG -I"$RT" "$HERE/mip_check.cpp" "$RT/gpu/mips.cpp" \
    "$RT/gpu/texture.cpp" -o "$O/mip_check" || { echo "FAIL  mip_check does not compile"; exit 1; }
"$O/mip_check"
