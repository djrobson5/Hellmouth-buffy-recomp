#!/bin/bash
# The XBE's dashboard icon (runtime/xbe/dashboard_icon.h), without a window, a game or any game data: tools/checks/xbe_icon_check.cpp built here
# (clang++, address and undefined behaviour sanitizers) with the decoder, the texture pack code it uses for DXT and PNG, and stb's PNG; it decodes
# small XPR0 resources and XBEs made by the tool itself and checks the pixels and every refusal. Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/checks/check_xbe_icon.sh
source "$(dirname "$0")/common.sh"
check_begin xbe-icon
clang++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -pthread -I"$RT" \
    "$HERE/xbe_icon_check.cpp" "$RT/xbe/dashboard_icon.cpp" "$RT/gpu/texture_pack.cpp" "$RT/gpu/png.cpp" -o "$O/xbe_icon_check" ||
    { echo "FAIL  xbe_icon_check does not compile"; exit 1; }
"$O/xbe_icon_check"
