#!/bin/bash
# The XBE's dashboard icon (sdk/runtime/xbe/dashboard_icon.h), without a window, a game or any game data: tools/xbe_icon_check.cpp built here
# (clang++, address and undefined behaviour sanitizers) with the decoder, the texture pack code it uses for DXT and PNG, and stb's PNG; it decodes
# small XPR0 resources and XBEs made by the tool itself and checks the pixels and every refusal. Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/check_xbe_icon.sh
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/xbe-icon"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
RT="$REPO/sdk/runtime"
clang++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -pthread -I"$RT" \
    "$REPO/tools/xbe_icon_check.cpp" "$RT/xbe/dashboard_icon.cpp" "$RT/gpu/texture_pack.cpp" "$RT/gpu/png.cpp" -o "$O/xbe_icon_check" ||
    { echo "FAIL  xbe_icon_check does not compile"; exit 1; }
"$O/xbe_icon_check"
