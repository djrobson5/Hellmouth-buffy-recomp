#!/bin/bash
# Acceptance tests for the on-screen touch controls (T142). Not part of tools/gates.sh: run them on their own.
#   bash tests/acceptance/touch_controls/run.sh
# Builds touch_acceptance.cpp with sdk/runtime/core/touch.cpp (the controls' rules) and touch_settings_acceptance.cpp with the SDK's
# settings list and the checks' made up game, then runs both. Prints PASS or FAIL for each check; exits 1 if any failed or did not build.
set -u
T=$(cd "$(dirname "$0")" && pwd -P)
source "$T/../../../sdk/tools/checks/common.sh"
check_begin touch-acceptance
need_toml
rc=0
clang++ -std=c++20 -O1 -g -Wall -Wextra -Wno-missing-field-initializers -fsanitize=address,undefined -I"$RT" \
    "$T/touch_acceptance.cpp" "$RT/core/touch.cpp" -o "$O/touch_acceptance" &&
    "$O/touch_acceptance" || { echo "FAIL  touch_acceptance did not build or did not pass"; rc=1; }
clang++ -std=c++20 -O1 -g -Wall -Wextra -Wno-missing-field-initializers -I"$RT" -isystem "$TOML_INCLUDE" -DGUIDE_FIXTURE="\"$HERE/fixture/guide.md\"" \
    "$T/touch_settings_acceptance.cpp" "$RT/app/settings_list.cpp" "$RT/core/settings_file.cpp" "$RT/core/guide.cpp" "$HERE/fixture/game_info.cpp" \
    -o "$O/touch_settings_acceptance" &&
    "$O/touch_settings_acceptance" || { echo "FAIL  touch_settings_acceptance did not build or did not pass"; rc=1; }
exit $rc
