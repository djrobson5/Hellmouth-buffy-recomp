#!/bin/bash
# The CPU decode of BC1 to BC3 that the Vulkan renderer uploads DXT textures through on a card that can't sample them (pack::ToRgba in
# runtime/gpu/texture_pack.cpp, with gpu::DecodeLevel for the levels under 4 texels), without a window, a GPU or the game:
# tools/checks/bc_decode_check.cpp built here (clang++, address and undefined behaviour sanitizers) with those sources and stb's PNG decoder
# that texture_pack.cpp links. Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/checks/check_bc_decode.sh
# Compiles gpu/state.h with no game: GREENLIGHT_STATE_XDK=<build> (default 4432) picks the XDK whose render state numbers it takes.
source "$(dirname "$0")/common.sh"
check_begin bc-decode
clang++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -pthread $XDKFLAG -I"$RT" \
    "$HERE/bc_decode_check.cpp" "$RT/gpu/texture_pack.cpp" "$RT/gpu/texture.cpp" "$RT/gpu/png.cpp" -o "$O/bc_decode_check" ||
    { echo "FAIL  bc_decode_check does not compile"; exit 1; }
"$O/bc_decode_check"
