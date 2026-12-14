#!/bin/bash
# The in-game menu's model (runtime/app/menu_model.h), without a window, a game or a settings file: tools/checks/menu_model_check.cpp built here
# (clang++, with the model, settings_list.cpp, settings_file.cpp and the made up game of tools/checks/fixture/game_info.cpp) and run over scripted
# buttons, keys and times; and the menu's sounds (runtime/audio/menu_sound.h): tools/checks/menu_sound_check.cpp built with the address and
# undefined behaviour sanitizers and run over the synthesized buffers (the same every time, as long as the recipes say, not silent, in range, the
# pitch where the recipe puts it) and the mix into stereo and 5.1 pieces, from several threads. Prints PASS or FAIL for each check; exits 1 on a FAIL.
# Needs toml++: TOML_INCLUDE, or one a CMake build of the game or of Greenlight fetched (out/build/*/_deps or build/*/_deps), or it is fetched
# (git clone of the tag cmake/XbeRecomp.cmake names) into GREENLIGHT_DEPS.
#   tools/checks/check_menu_model.sh
source "$(dirname "$0")/common.sh"
check_begin menu-model
need_toml
clang++ -std=c++20 -O1 -g -Wall -Wextra -Wno-missing-field-initializers -I"$RT" -isystem "$TOML_INCLUDE" -DGUIDE_FIXTURE="\"$HERE/fixture/guide.md\"" \
    "$HERE/menu_model_check.cpp" "$RT/app/menu_model.cpp" "$RT/app/settings_list.cpp" "$RT/core/settings_file.cpp" "$RT/core/guide.cpp" "$HERE/fixture/game_info.cpp" \
    -o "$O/menu_model_check" || { echo "FAIL  menu_model_check does not compile"; exit 1; }
rc=0
"$O/menu_model_check" || rc=1
clang++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -fno-sanitize-recover=undefined -pthread -I"$RT" \
    "$HERE/menu_sound_check.cpp" "$RT/audio/menu_sound.cpp" -o "$O/menu_sound_check" || { echo "FAIL  menu_sound_check does not compile"; exit 1; }
"$O/menu_sound_check" || rc=1
exit $rc
