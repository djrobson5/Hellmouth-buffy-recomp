#!/bin/bash
# The checks to run after a change, in one go: each prints one line, its log goes in the log folder, and the first that fails stops
# the run (later checks use what earlier ones built). Run from anywhere; it works in the repository this script is in.
#
#   tools/gates.sh [--logs <folder>] [--windows] [--mac]
#
#   --logs <folder>  where the logs go (default out/gates)
#   --windows        only the Windows checks       --mac   only the Mac checks       (default: both)
#
# Needs: LLVM_MINGW (llvm-mingw for this Mac) and RECOMPLAUNCHER_GUIDE (RecompLauncher's developer guide, for the check of
# recomplauncher.json; the Mac packaging needs it too). With MAC_DEPS (tools/mac/build_libs.sh's output) the Mac checks also build and check the game-code-dylib app
# against the source-built libraries; without it that part is skipped and says so.
#
# Both: tools/check_recomp_achievements.py (the list RecompLauncher hosts for Recomp Achievements against src/common/game_info.cpp, nothing built),
# tools/check_surround.sh (the 5.1 pan gains, no build of the game needed), tools/check_vk_reuse.sh (the Vulkan renderer's reuse
# of the draw before: its decisions over made up draws and events, and that every function of vk.cpp that records a command says so)
# tools/check_mips.sh (the generated mip chains: sizes, alpha coverage, which textures qualify, the cost) and tools/check_ao.sh (the ambient
# occlusion shaders compiled to SPIR-V as the Vulkan renderer compiles them, and validated; needs glslang and spirv-tools from Homebrew)
# and tools/check_shadow.sh (the same for the soft shadow edge shaders, and the blur's taps for a range of picture heights)
# and tools/check_key_edit.sh (the rules for changing a key from the in-game menu: moving, adding, removing, the refused hotkeys, the reset)
# and tools/check_menu_model.sh (the in-game menu's model with no drawing in it: pages and rows from the settings list on both platforms, focus and the window of nine
# rows, value steps and their ends, the page change round the pages there are, the keyboard keys screen with its five second wait, binding, moving, refusing, removing and
# resetting, the two questions, the hints that follow the last input, the 150 ms transition, the sound each event calls for, and the held direction's repeat; needs toml++
# from an earlier CMake build, as the settings filter check does)
# and tools/check_menu_paint.sh (the in-game menu's look: each screen painted into ImGui's draw lists and rasterized in software, the fonts and their glyphs, that the backdrop fills the window,
# where the mock has the design's parts, that no vertex is off, and that a press on the menu says what the model should be told; needs toml++ and Dear ImGui from an earlier build)
# and tools/check_hud_place.sh (the rule that puts a piece of the HUD at the left or right edge of a wide frame or leaves it centred, and the HUD item's viewport)
# and tools/check_settings_filter.sh (the game-aware settings list: which host settings a game's GameInfo declaration leaves in the menu, --describe-settings and
# the settings file, that the ones it leaves out are off whatever a settings file says, the checked-type ones start off, presets and live_settings name nothing that is
# left out, and Hellmouth's own list and in-game menu; needs toml++ from an earlier CMake build, as the harness does)
# and tools/check_split.sh (the split of a vertex program into a per vertex and a per pixel part, over made up programs and random microcode, and that VertexProgramHlsl's
# output is byte for byte what it was before the microcode decoding was shared; with SPLIT_FIXTURES=<folder> also the game's own programs against the survey's split.py).
# and tools/check_xbe_icon.sh (the XBE's dashboard icon, $$XTIMAGE, as a game's menu picture and window icon: small XPR0 resources and XBEs made by the tool, the DXT1 and DXT3 pixels in a
# picture that is not square, the PNG written, and every refusal; no game data)
# Windows: the exe and the game code DLL, the tools, check_game_code_dll.sh, check_config_tool.sh, package_windows.sh (with the
# recomplauncher.json check and both audits), sim_first_start.sh.
# Mac: tools/mac/keeper_check.sh (the keeper that a start by RecompLauncher runs under, without the game), the static build (build/app),
# the game-code-dylib build with llvm-mingw (build/app-dylib), check_game_code_dylib.sh and
# tools/mac/sim_first_start_mac.sh (the Mac first start, without a window, from the disc) and keeper_check.sh over the built program, and with MAC_DEPS the same build against the
# source-built libraries (build/app-dylib-deps), check_game_code_dylib.sh, the first start again, Buffy --check-game-code (loads the game
# code without a window), tools/mac/check_mac_deps.sh, tools/package_mac.sh (Buffy.app and the zip, with the recomplauncher.json check and the
# audit of the folder and of the zip's contents) and tools/mac/sim_package_mac.sh (the zip extracted and played, also with a quarantine attribute).
set -uo pipefail

LOGS= WIN=1 MAC=1
while [ $# -gt 0 ]; do
    case $1 in
        --logs) [ $# -ge 2 ] || { echo "--logs needs a folder" >&2; exit 2; }; LOGS=$2; shift 2 ;;
        --windows) MAC=0; shift ;;
        --mac) WIN=0; shift ;;
        -h | --help) sed -n 2,20p "$0" | cut -c3-; exit 0 ;;
        *) echo "unknown argument: $1 (see --help)" >&2; exit 2 ;;
    esac
done
[ "$WIN$MAC" != 00 ] || { echo "--windows and --mac together leave nothing to run; give one or neither" >&2; exit 2; }

cd "$(dirname "$0")/.." || exit 1
LOGS=${LOGS:-out/gates}
mkdir -p "$LOGS" || exit 1
LOGS=$(cd "$LOGS" && pwd -P)

die() { echo "gates: $*" >&2; exit 1; }
[ -n "${LLVM_MINGW:-}" ] && [ -d "$LLVM_MINGW" ] || die "LLVM_MINGW is not set to a folder: llvm-mingw for this Mac"
if [ "$WIN" = 1 ] || { [ "$MAC" = 1 ] && [ -n "${MAC_DEPS:-}" ]; }; then
    [ -n "${RECOMPLAUNCHER_GUIDE:-}" ] && [ -f "$RECOMPLAUNCHER_GUIDE" ] || die "RECOMPLAUNCHER_GUIDE is not set to a file: RecompLauncher's developer guide"
fi
export LLVM_MINGW RECOMPLAUNCHER_GUIDE

# fail <name> <log> [why]: says which check failed, shows the end of its log, and stops
fail() {
    echo "FAIL $1${3:+: $3}" >&2
    [ -f "$2" ] && tail -15 "$2" | sed 's/^/    /' >&2
    echo "     the whole log: $2" >&2
    exit 1
}
# run <name> <log> <command>: the command's output goes to the log; bash -e so that a failing step inside it stops it
run() {
    local name=$1 log=$2
    shift 2
    bash -ec "$1" > "$log" 2>&1 || fail "$name" "$log" "exit status $?"
}
# counted <label> <log> <command>: a check script that prints PASS and FAIL lines and exits non-zero on a FAIL
counted() {
    local label=$1 log=$2 rc=0 pass bad
    bash -ec "$3" > "$log" 2>&1 || rc=$?
    pass=$(grep -c PASS "$log" || true)
    bad=$(grep -c FAIL "$log" || true)
    echo "$label: $pass PASS, $bad FAIL"
    [ "$rc" = 0 ] && [ "$bad" = 0 ] && [ "$pass" -gt 0 ] || fail "$label" "$log" "exit status $rc"
}

counted "recomp achievements" "$LOGS/check-recomp-achievements.log" 'python3 -I tools/check_recomp_achievements.py'
counted surround "$LOGS/check-surround.log" 'bash tools/check_surround.sh'
counted "vk reuse" "$LOGS/check-vk-reuse.log" 'bash tools/check_vk_reuse.sh'
counted mips "$LOGS/check-mips.log" 'bash tools/check_mips.sh'
counted "ao shaders" "$LOGS/check-ao.log" 'bash tools/check_ao.sh'
counted "shadow shaders" "$LOGS/check-shadow.log" 'bash tools/check_shadow.sh'
counted "key edit" "$LOGS/check-key-edit.log" 'bash tools/check_key_edit.sh'
counted "menu model" "$LOGS/check-menu-model.log" 'bash tools/check_menu_model.sh'
counted "menu paint" "$LOGS/check-menu-paint.log" 'bash tools/check_menu_paint.sh'
counted "hud place" "$LOGS/check-hud-place.log" 'bash tools/check_hud_place.sh'
counted "settings filter" "$LOGS/check-settings-filter.log" 'bash tools/check_settings_filter.sh'
counted split "$LOGS/check-split.log" 'bash tools/check_split.sh'
counted "xbe icon" "$LOGS/check-xbe-icon.log" 'bash tools/check_xbe_icon.sh'

if [ "$WIN" = 1 ]; then
    run "win build" "$LOGS/win-build.log" \
        'cmake --preset win-x64-mingw && cmake --build out/build/win-x64-mingw && cmake --build out/build/win-x64-mingw --target game_code_dll'
    echo "OK win build"
    run "tools build" "$LOGS/tools-build.log" '( cd tools && cmake --preset win-x64-mingw && cmake --build ../out/build/win-x64-mingw-tools )'
    echo "OK tools build"
    counted dll "$LOGS/check-dll.log" 'bash tools/check_game_code_dll.sh'
    counted cfg "$LOGS/check-config.log" 'bash tools/check_config_tool.sh'
    rc=0
    bash tools/package_windows.sh > "$LOGS/package.log" 2>&1 || rc=$?
    rl=$(grep -c 'RECOMPLAUNCHER.JSON PASSED' "$LOGS/package.log" || true)
    au=$(grep -c 'AUDIT PASSED' "$LOGS/package.log" || true)
    echo "package: $rl RECOMPLAUNCHER.JSON PASSED, $au AUDIT PASSED"
    [ "$rc" = 0 ] && [ "$rl" -ge 1 ] && [ "$au" = 2 ] && ! grep -qi 'not checked' "$LOGS/package.log" && ! grep -q 'AUDIT FAILED' "$LOGS/package.log" ||
        fail package "$LOGS/package.log" "exit status $rc; needs RECOMPLAUNCHER.JSON PASSED, 2 AUDIT PASSED and no \"not checked\""
    # sim_first_start.sh plays the last of `ls out/Hellmouth-*-windows-x64.zip`, which sorts 0.2.10 before 0.2.9: it must be this version's
    version=$(sed -n 's/.*\.version = "buffy-port \([0-9][0-9.]*\)".*/\1/p' src/common/game_info.cpp | head -1)
    [ -n "$version" ] || die "no version in src/common/game_info.cpp"
    played=$(ls out/Hellmouth-*-windows-x64.zip | tail -1)
    [ "$played" = "out/Hellmouth-$version-windows-x64.zip" ] ||
        die "tools/sim_first_start.sh would play $played, not out/Hellmouth-$version-windows-x64.zip: move the other zips out of out/"
    counted sim "$LOGS/sim.log" 'bash tools/sim_first_start.sh'
fi

if [ "$MAC" = 1 ]; then
    counted "mac keeper" "$LOGS/keeper.log" 'bash tools/mac/keeper_check.sh'
    run "mac build" "$LOGS/mac-build.log" 'env -u MAC_DEPS sdk/host/build.sh -r . -g generated/game -o build/app -n Buffy'
    [ -x build/app/Buffy ] || fail "mac build" "$LOGS/mac-build.log" "build/app/Buffy was not made"
    echo "OK mac build"
    run "mac dylib build" "$LOGS/mac-dylib-build.log" 'env -u MAC_DEPS sdk/host/build.sh -r . -g generated/game -o build/app-dylib -n Buffy --game-code-dylib'
    echo "OK mac dylib build"
    counted "dylib" "$LOGS/check-dylib.log" 'bash tools/check_game_code_dylib.sh build/app-dylib'
    counted "mac first start" "$LOGS/sim-mac.log" 'bash tools/mac/sim_first_start_mac.sh build/app-dylib'
    counted "mac keeper (program)" "$LOGS/keeper-exe.log" 'bash tools/mac/keeper_check.sh build/app-dylib'
    if [ -n "${MAC_DEPS:-}" ]; then
        export MAC_DEPS
        run "mac deps build" "$LOGS/mac-deps-build.log" 'sdk/host/build.sh -r . -g generated/game -o build/app-dylib-deps -n Buffy --game-code-dylib'
        echo "OK mac deps build"
        counted "dylib (deps)" "$LOGS/check-dylib-deps.log" 'bash tools/check_game_code_dylib.sh build/app-dylib-deps'
        counted "mac first start (deps)" "$LOGS/sim-mac-deps.log" 'bash tools/mac/sim_first_start_mac.sh build/app-dylib-deps'
        counted "mac keeper (program, deps)" "$LOGS/keeper-exe-deps.log" 'bash tools/mac/keeper_check.sh build/app-dylib-deps'
        run "check-game-code" "$LOGS/check-game-code.log" 'build/app-dylib-deps/Buffy --check-game-code'
        echo "OK $(grep -m1 '^overrides:' "$LOGS/check-game-code.log" || echo 'check-game-code')"
        rc=0
        bash tools/mac/check_mac_deps.sh build/app-dylib-deps > "$LOGS/check-mac-deps.log" 2>&1 || rc=$?
        [ "$rc" = 0 ] && grep -q '^ALL PASSED' "$LOGS/check-mac-deps.log" || fail "mac deps" "$LOGS/check-mac-deps.log" "exit status $rc"
        echo "mac deps: $(grep -c '^PASS' "$LOGS/check-mac-deps.log") PASS, ALL PASSED"
        rc=0
        bash tools/package_mac.sh > "$LOGS/package-mac.log" 2>&1 || rc=$?
        rl=$(grep -c 'RECOMPLAUNCHER.JSON PASSED' "$LOGS/package-mac.log" || true)
        au=$(grep -c 'AUDIT PASSED' "$LOGS/package-mac.log" || true)
        echo "mac package: $rl RECOMPLAUNCHER.JSON PASSED, $au AUDIT PASSED"
        [ "$rc" = 0 ] && [ "$rl" = 1 ] && [ "$au" = 2 ] && ! grep -qi 'not checked' "$LOGS/package-mac.log" && ! grep -q 'AUDIT FAILED' "$LOGS/package-mac.log" ||
            fail "mac package" "$LOGS/package-mac.log" "exit status $rc; needs RECOMPLAUNCHER.JSON PASSED, 2 AUDIT PASSED (the folder and the zip's contents) and no \"not checked\""
        counted "mac package (zip)" "$LOGS/sim-package-mac.log" 'bash tools/mac/sim_package_mac.sh'
    else
        echo "skipped: the build against the source-built libraries (set MAC_DEPS to the output of tools/mac/build_libs.sh)"
    fi
fi
echo "all gates passed (logs in $LOGS)"
