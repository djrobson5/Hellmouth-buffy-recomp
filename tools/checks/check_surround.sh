#!/bin/bash
# The 5.1 pan gains and the choice of the speaker mode (runtime/audio/surround.h), the master volume (runtime/audio/volume.h) and the sound groups' gains (runtime/audio/sound_groups.h): tools/checks/surround_check.cpp built here (clang++, no
# libraries) and run over directions, settings and device channel counts. On a Mac also "Spatial headphones" (host/spatial_mac.cpp):
# tools/checks/spatial_check.cpp drives the AUSpatialMixer through its interface with noise (where each channel lands, the level against plain
# stereo, the ceiling, making and destroying the unit again); elsewhere that part says it is skipped.
# No game, no window, no sound device. Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/checks/check_surround.sh
source "$(dirname "$0")/common.sh"
check_begin surround
clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$RT" "$HERE/surround_check.cpp" -o "$O/surround_check" || { echo "FAIL  surround_check does not compile"; exit 1; }
"$O/surround_check" "$O"
rc=$?
if [ "$(uname)" = Darwin ]; then
    clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$SDK/host" "$HERE/spatial_check.cpp" "$SDK/host/spatial_mac.cpp" -mmacosx-version-min=13.0 \
        -framework AudioToolbox -framework CoreAudio -framework CoreFoundation -o "$O/spatial_check" || { echo "FAIL  spatial_check does not compile"; exit 1; }
    "$O/spatial_check" || rc=1
else
    echo "skipped: tools/checks/spatial_check.cpp (Spatial headphones is a Mac feature)"
fi
exit $rc
