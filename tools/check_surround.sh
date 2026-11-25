#!/bin/bash
# The 5.1 pan gains and the choice of the speaker mode (sdk/runtime/audio/surround.h): tools/surround_check.cpp built here (clang++, no
# libraries) and run over directions, settings and device channel counts. On a Mac also "Spatial headphones" (sdk/host/spatial_mac.cpp):
# tools/spatial_check.cpp drives the AUSpatialMixer through its interface with noise (where each channel lands, the level against plain
# stereo, the ceiling, making and destroying the unit again); elsewhere that part says it is skipped.
# No game, no window, no sound device. Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/check_surround.sh
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
O="$REPO/build/surround"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$REPO/sdk/runtime" "$REPO/tools/surround_check.cpp" -o "$O/surround_check" || { echo "FAIL  surround_check does not compile"; exit 1; }
"$O/surround_check"
rc=$?
if [ "$(uname)" = Darwin ]; then
    clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$REPO/sdk/host" "$REPO/tools/spatial_check.cpp" "$REPO/sdk/host/spatial_mac.cpp" -mmacosx-version-min=13.0 \
        -framework AudioToolbox -framework CoreAudio -framework CoreFoundation -o "$O/spatial_check" || { echo "FAIL  spatial_check does not compile"; exit 1; }
    "$O/spatial_check" || rc=1
else
    echo "skipped: tools/spatial_check.cpp (Spatial headphones is a Mac feature)"
fi
exit $rc
