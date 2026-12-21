#!/bin/bash
# Every check of the SDK, in one go: each prints one line, `<check>: N PASS, M FAIL`, and its log goes in the log folder. They are independent
# of each other, so all of them run, and the exit status is non-zero if any failed. The checks live in tools/checks/ with the code they test and
# need no game, no window and no game data; this runs from Greenlight's own root (tools/gates_sdk.sh) and from a game that carries Greenlight as
# its sdk/ folder (sdk/tools/gates_sdk.sh), from any working folder; a game's own gates call it and then run the game's checks.
#
#   tools/gates_sdk.sh [--logs <folder>]
#
#   --logs <folder>  where the logs go (default out/gates-sdk in the game, or in Greenlight)
#
# Checks: surround (the 5.1 pan gains, the master volume, the sound groups' gains and, on a Mac, Spatial headphones), vk reuse (the Vulkan renderer's reuse of the draw before), mips
# (generated mip chains), bc decode (the CPU decode of BC1 to BC3 for cards that can't sample them), ao shaders and shadow shaders (compiled to SPIR-V and validated), pixel flags (the pixel shader and key of a texture flag
# such as kTexWide, compiled to SPIR-V and validated), key edit (the menu's key rules), guide (the Guide page's file: its parts, your place and where the
# game looks for it, over a made up guide), menu model and menu
# paint (the in-game menu's rules and look, over the made up game of tools/checks/fixture), msaa (anti-aliasing's sample counts and its carry-over
# pass, compiled to SPIR-V and validated), settings filter (the game-aware settings list), split
# (a vertex program's per vertex and per pixel parts, and VertexProgramHlsl's output against its stored hash), xbe icon (the XBE's dashboard
# icon), and tools/render_states.py --check (the render state headers against the XDK layouts). Those that compile gpu/state.h with no game
# (mips, bc decode, shadow shaders, pixel flags, vk reuse, split) run once for each XDK that has render state numbers (runtime/gpu/render_states_<build>.h: 4432
# and 5455), as `<check> (XDK <build>)`. Each check's own header says more (tools/checks/check_*.sh).
#
# Needs: clang++ (Xcode's, on a Mac; the surround check also builds a Mac audio test with the system frameworks), python3 (3.11 or later: tomllib),
# git, and glslang and spirv-tools from Homebrew (brew install glslang spirv-tools; BREW_PREFIX if brew is not in the path) for the shader
# checks. The menu checks need toml++, and the paint check Dear ImGui: they take TOML_INCLUDE and IMGUI, else the copies a CMake build of the
# game or of Greenlight left (out/build/*/_deps, build/*/_deps), else clone them (the tags cmake/XbeRecomp.cmake names) into GREENLIGHT_DEPS
# (default build/sdk-checks/deps), which needs the network the first time. What the checks build goes under GREENLIGHT_CHECKS_OUT (default
# build/sdk-checks, of the game or of Greenlight, never inside sdk/): run one gates_sdk.sh at a time for one repository. GREENLIGHT_STATE_XDK is
# set by this script for each XDK.
set -uo pipefail

LOGS=
while [ $# -gt 0 ]; do
    case $1 in
        --logs) [ $# -ge 2 ] || { echo "--logs needs a folder" >&2; exit 2; }; LOGS=$2; shift 2 ;;
        -h | --help) sed -n '2,/^[^#]/{/^#/p;}' "$0" | cut -c3-; exit 0 ;;
        *) echo "unknown argument: $1 (see --help)" >&2; exit 2 ;;
    esac
done

source "$(cd "$(dirname "$0")" && pwd -P)/checks/common.sh"
LOGS=${LOGS:-$GAME/out/gates-sdk}
mkdir -p "$LOGS" || exit 1
LOGS=$(cd "$LOGS" && pwd -P)
for tool in clang++ python3 git; do
    command -v "$tool" > /dev/null || { echo "gates_sdk: $tool is not installed" >&2; exit 1; }
done

BAD=0
# counted <label> <log> <command>: a check that prints PASS and FAIL lines and exits non-zero on a FAIL; a failure is shown (the end of its log)
# and the run goes on
counted() {
    local label=$1 log=$2 rc=0 pass bad
    bash -ec "$3" > "$log" 2>&1 || rc=$?
    pass=$(grep -c PASS "$log" || true)
    bad=$(grep -c FAIL "$log" || true)
    echo "$label: $pass PASS, $bad FAIL"
    if [ "$rc" != 0 ] || [ "$bad" != 0 ] || [ "$pass" = 0 ]; then
        echo "FAIL $label: exit status $rc" >&2
        grep FAIL "$log" | head -8 | sed 's/^/    /' >&2
        echo "     the whole log: $log" >&2
        BAD=$((BAD + 1))
    fi
}

# the XDKs that have render state numbers for the checks that compile gpu/state.h with no game
XDKS=
for h in "$RT"/gpu/render_states_*.h; do
    [ -f "$h" ] || continue
    b=${h##*/render_states_}
    XDKS="$XDKS ${b%.h}"
done
[ -n "$XDKS" ] || { echo "gates_sdk: no runtime/gpu/render_states_<build>.h" >&2; exit 1; }

C="$HERE"
counted surround "$LOGS/check-surround.log" "bash '$C/check_surround.sh'"
counted "ao shaders" "$LOGS/check-ao.log" "bash '$C/check_ao.sh'"
counted msaa "$LOGS/check-msaa.log" "bash '$C/check_msaa.sh'"
counted "key edit" "$LOGS/check-key-edit.log" "bash '$C/check_key_edit.sh'"
counted "xbe icon" "$LOGS/check-xbe-icon.log" "bash '$C/check_xbe_icon.sh'"
counted guide "$LOGS/check-guide.log" "bash '$C/check_guide.sh'"
counted "menu model" "$LOGS/check-menu-model.log" "bash '$C/check_menu_model.sh'"
counted "menu paint" "$LOGS/check-menu-paint.log" "bash '$C/check_menu_paint.sh'"
counted "settings filter" "$LOGS/check-settings-filter.log" "bash '$C/check_settings_filter.sh'"
for x in $XDKS; do
    export GREENLIGHT_STATE_XDK=$x
    counted "vk reuse (XDK $x)" "$LOGS/check-vk-reuse-$x.log" "bash '$C/check_vk_reuse.sh'"
    counted "mips (XDK $x)" "$LOGS/check-mips-$x.log" "bash '$C/check_mips.sh'"
    counted "bc decode (XDK $x)" "$LOGS/check-bc-decode-$x.log" "bash '$C/check_bc_decode.sh'"
    counted "shadow shaders (XDK $x)" "$LOGS/check-shadow-$x.log" "bash '$C/check_shadow.sh'"
    counted "pixel flags (XDK $x)" "$LOGS/check-pixel-flags-$x.log" "bash '$C/check_pixel_flags.sh'"
    counted "split (XDK $x)" "$LOGS/check-split-$x.log" "bash '$C/check_split.sh'"
done
unset GREENLIGHT_STATE_XDK
counted "render states" "$LOGS/check-render-states.log" "python3 -I '$SDK/tools/render_states.py' --check"

if [ "$BAD" != 0 ]; then
    echo "$BAD SDK checks failed (logs in $LOGS)" >&2
    exit 1
fi
echo "all SDK checks passed (logs in $LOGS)"
