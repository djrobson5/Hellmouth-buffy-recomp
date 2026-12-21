#!/bin/bash
# The checks to run after a change, in one go: each prints one line, its log goes in the log folder, and the first that fails stops
# the run (later checks use what earlier ones built). Run from anywhere; it works in the repository this script is in.
#
#   tools/gates.sh [--logs <folder>] [--windows] [--mac] [--android]
#
#   --logs <folder>  where the logs go (default out/gates)
#   --windows        the Windows checks       --mac   the Mac checks       --android   the Android check      (any of them, together; default: all)
#
# Needs: LLVM_MINGW (llvm-mingw for this Mac) and RECOMPLAUNCHER_GUIDE (RecompLauncher's developer guide, for the check of
# recomplauncher.json; the Mac packaging needs it too). With MAC_DEPS (tools/mac/build_libs.sh's output) the Mac checks also build and check the game-code-dylib app
# against the source-built libraries; without it that part is skipped and says so.
#
# Both: tools/check_recomp_achievements.py (the list RecompLauncher hosts for Recomp Achievements against src/common/game_info.cpp, nothing built),
# sdk/tools/gates_sdk.sh (Greenlight's own checks of the SDK, each printing its line: the 5.1 pan gains, the Vulkan renderer's reuse, the generated mips,
# the shaders compiled to SPIR-V and validated (needs glslang and spirv-tools from Homebrew), the menu's key rules, model and look, the settings list, the
# vertex program split and VertexProgramHlsl's stored output, the XBE's dashboard icon and the render state headers; for each XDK where that matters; see
# sdk/tools/gates_sdk.sh for what it needs, toml++ and Dear ImGui among it) and tools/check_hud_place.sh (the rule that puts a piece of the HUD at the left
# or right edge of a wide frame or leaves it centred, and the HUD item's viewport) and tools/check_sound_groups.sh (the rules that sort the game's sounds into the
# player's sound sliders, over made up names) and tools/check_levels.sh (the level table's rules: the secret count read from a mission list line's parameters, and the text of a row of Level Select and Load Game's lists: the name, then the count) and tools/check_secret_assist.sh (the secret-finding assist's rules without the game: the chain of links behind a relay, the words for where a secret is from Buffy, the nearest of several, the pause screen's lines, and the edge arrow's fade, place on the frame and shape).
# Windows: the exe and the game code DLL, the tools, check_game_code_dll.sh, check_config_tool.sh, package_windows.sh (with the
# recomplauncher.json check and both audits), sim_first_start.sh.
# Mac: tools/mac/keeper_check.sh (the keeper that a start by RecompLauncher runs under, without the game), the static build (build/app) and
# tools/check_describe_settings.sh over it (the settings the game declares, as --describe-settings lists them, against tools/describe-settings.json: what
# the SDK's menu checks, which run over a made up game, cannot say of this game's own GameInfo; the Mac host's list, so not in a --windows run), the game-code-dylib build with llvm-mingw (build/app-dylib), check_game_code_dylib.sh and
# tools/mac/sim_first_start_mac.sh (the Mac first start, without a window, from the disc) and keeper_check.sh over the built program, and with MAC_DEPS the same build against the
# source-built libraries (build/app-dylib-deps), check_game_code_dylib.sh, the first start again, Buffy --check-game-code (loads the game
# code without a window), tools/mac/check_mac_deps.sh, tools/package_mac.sh (Buffy.app and the zip, with the recomplauncher.json check and the
# audit of the folder and of the zip's contents) and tools/mac/sim_package_mac.sh (the zip extracted and played, also with a quarantine attribute).
# Android: tools/android/package_android.sh --debug-key (the runtime built for the phone, the tools, the APK, signed with the debug key, and
# tools/audit_android_package.py on it); it needs the phone's compiler (tools/android/build_toolchain.sh) and the libraries of tools/android/build_deps.sh
# (ANDROID_DEPS, default ~/Projects/toolchains/android-deps), and without them it is skipped and says so, unless --android asked for it. The release's APK is
# signed with the release key by tools/release.sh instead. Nothing is installed or run; about 15 seconds warm.
set -uo pipefail

LOGS= WIN=0 MAC=0 AND=0
while [ $# -gt 0 ]; do
    case $1 in
        --logs) [ $# -ge 2 ] || { echo "--logs needs a folder" >&2; exit 2; }; LOGS=$2; shift 2 ;;
        --windows) WIN=1; shift ;;
        --mac) MAC=1; shift ;;
        --android) AND=1; shift ;;
        -h | --help) awk 'NR == 1 { next } /^#/ { sub(/^# ?/, ""); print; next } { exit }' "$0"; exit 0 ;;
        *) echo "unknown argument: $1 (see --help)" >&2; exit 2 ;;
    esac
done
ANDROID_ASKED=$AND
[ "$WIN$MAC$AND" != 000 ] || { WIN=1 MAC=1 AND=1; }

cd "$(dirname "$0")/.." || exit 1
LOGS=${LOGS:-out/gates}
mkdir -p "$LOGS" || exit 1
LOGS=$(cd "$LOGS" && pwd -P)

die() { echo "gates: $*" >&2; exit 1; }
if [ "$WIN$MAC" != 00 ]; then
    [ -n "${LLVM_MINGW:-}" ] && [ -d "$LLVM_MINGW" ] || die "LLVM_MINGW is not set to a folder: llvm-mingw for this Mac"
fi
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
# Greenlight's own checks: all of them run, each prints its line, and a failure stops here
bash sdk/tools/gates_sdk.sh --logs "$LOGS/sdk" || { echo "FAIL SDK checks (logs in $LOGS/sdk)" >&2; exit 1; }
counted "hud place" "$LOGS/check-hud-place.log" 'bash tools/check_hud_place.sh'
counted "sound groups" "$LOGS/check-sound-groups.log" 'bash tools/check_sound_groups.sh'
counted "levels" "$LOGS/check-levels.log" 'bash tools/check_levels.sh'
counted "secret assist" "$LOGS/check-secret-assist.log" 'bash tools/check_secret_assist.sh'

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
    counted "describe settings" "$LOGS/check-describe-settings.log" 'bash tools/check_describe_settings.sh build/app/Buffy'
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
if [ "$AND" = 1 ]; then
    ADEPS=${ANDROID_DEPS:-$HOME/Projects/toolchains/android-deps}
    if [ -f "$ADEPS/compiler/libclang.so" ] && [ -f "$ADEPS/compiler/liblld.so" ]; then
        rc=0
        bash tools/android/package_android.sh --debug-key -o build/android-out > "$LOGS/package-android.log" 2>&1 || rc=$?
        au=$(grep -c 'AUDIT PASSED' "$LOGS/package-android.log" || true)
        echo "android package: $au AUDIT PASSED (debug key)"
        [ "$rc" = 0 ] && [ "$au" = 1 ] && ! grep -q 'AUDIT FAILED' "$LOGS/package-android.log" ||
            fail "android package" "$LOGS/package-android.log" "exit status $rc; needs 1 AUDIT PASSED"
    elif [ "$ANDROID_ASKED" = 1 ]; then
        die "--android needs the phone's compiler: $ADEPS/compiler/libclang.so and liblld.so are not there (tools/android/build_toolchain.sh makes them)"
    else
        echo "skipped: the Android package (the phone's compiler is not in $ADEPS: tools/android/build_toolchain.sh and build_deps.sh make it)"
    fi
fi
echo "all gates passed (logs in $LOGS)"
