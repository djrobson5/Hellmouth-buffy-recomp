# Shared by the check scripts in this folder: source it, never run it.
#
# The checks run from Greenlight's own root and from a game that carries Greenlight as its sdk/ folder. Neither is assumed: the
# SDK is where this folder sits (two levels up), and what a check builds goes outside it, so a game's sdk/ stays clean.
#
#   SDK     the SDK's root: Greenlight's, or the game's sdk/
#   RT      $SDK/runtime
#   HERE    this folder
#   GAME    the repository around the SDK: the game's root, or Greenlight's own root when it runs on its own
#   OUT     where this check builds: $GREENLIGHT_CHECKS_OUT (default <GAME>/build/sdk-checks) /<name>; started empty by check_begin
#
# GREENLIGHT_STATE_XDK (default 4432) is the XDK whose render state numbers (xdk/<build>/layout.toml, runtime/gpu/render_states.h) a check that
# compiles gpu/state.h with no game takes; the checks that depend on it pass XDKFLAG to the compiler.
#
# Environment (all optional): GREENLIGHT_STATE_XDK, GREENLIGHT_CHECKS_OUT, BREW_PREFIX (default `brew --prefix`), TOML_INCLUDE, IMGUI, GREENLIGHT_DEPS (where
# toml++ and Dear ImGui are fetched to when none is found: default $GREENLIGHT_CHECKS_OUT/deps).
HERE=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd -P)
SDK=$(cd "$HERE/../.." && pwd -P)
RT="$SDK/runtime"
GAME=$SDK
if top=$(git -C "$SDK" rev-parse --show-toplevel 2> /dev/null) && [ -n "$top" ] && [ "$(cd "$top" && pwd -P)" != "$SDK" ]; then
    GAME=$(cd "$top" && pwd -P)
fi
CHECKS_OUT=${GREENLIGHT_CHECKS_OUT:-$GAME/build/sdk-checks}
XDKFLAG=-DGREENLIGHT_STATE_XDK=${GREENLIGHT_STATE_XDK:-4432}

# check_begin <name>: OUT is $CHECKS_OUT/<name>, empty
check_begin() {
    OUT="$CHECKS_OUT/$1"
    rm -rf "$OUT"
    mkdir -p "$OUT" || { echo "FAIL  cannot make $OUT"; exit 1; }
    O=$OUT
}

# brew_prefix: where Homebrew's glslang and spirv-tools are
brew_prefix() { echo "${BREW_PREFIX:-$(brew --prefix 2> /dev/null || echo /opt/homebrew)}"; }

# pinned_tag <name>: the git tag cmake/XbeRecomp.cmake fetches a dependency at, so that there is one place that says which
pinned_tag() { sed -n "s/.*FetchContent_Declare($1 .*GIT_TAG \([^ )]*\).*/\1/p" "$SDK/cmake/XbeRecomp.cmake" | head -1; }

# fetch_dep <name> <url> <folder>: a shallow clone of the pinned tag into the dependency folder, unless it is there
fetch_dep() {
    local name=$1 url=$2 dir=$3 tag
    [ -d "$dir" ] && return 0
    tag=$(pinned_tag "$name")
    [ -n "$tag" ] || { echo "FAIL  no tag for $name in cmake/XbeRecomp.cmake" >&2; return 1; }
    mkdir -p "$(dirname "$dir")"
    git clone --quiet --depth 1 --branch "$tag" "$url" "$dir" > /dev/null 2>&1 || { rm -rf "$dir"; echo "FAIL  could not fetch $name $tag from $url (set the include folder, or fetch it by hand to $dir)" >&2; return 1; }
}

# need_toml: sets TOML_INCLUDE to a folder holding toml++/. Looks where a CMake build of the game or of Greenlight left it, and fetches
# it (tomlplusplus, the tag the CMake build uses) when there is none.
need_toml() {
    if [ -z "${TOML_INCLUDE:-}" ] || [ ! -d "$TOML_INCLUDE/toml++" ]; then
        TOML_INCLUDE=$(ls -d "$GAME"/out/build/*/_deps/tomlplusplus-src/include "$GAME"/build/*/_deps/tomlplusplus-src/include 2> /dev/null | head -1)
    fi
    if [ ! -d "${TOML_INCLUDE:-}/toml++" ]; then
        local deps=${GREENLIGHT_DEPS:-$CHECKS_OUT/deps}
        fetch_dep tomlplusplus https://github.com/marzer/tomlplusplus.git "$deps/tomlplusplus" || exit 1
        TOML_INCLUDE="$deps/tomlplusplus/include"
    fi
    [ -d "$TOML_INCLUDE/toml++" ] || { echo "FAIL  no toml++ in $TOML_INCLUDE"; exit 1; }
}

# need_imgui: sets IMGUI to Dear ImGui's source folder, the same way
need_imgui() {
    if [ -z "${IMGUI:-}" ] || [ ! -f "$IMGUI/imgui.h" ]; then
        IMGUI=$(ls -d "$GAME"/build/_deps/imgui-src "$GAME"/out/build/*/_deps/imgui-src "$GAME"/build/*/_deps/imgui-src 2> /dev/null | head -1)
    fi
    if [ ! -f "${IMGUI:-}/imgui.h" ]; then
        local deps=${GREENLIGHT_DEPS:-$CHECKS_OUT/deps}
        fetch_dep imgui https://github.com/ocornut/imgui.git "$deps/imgui" || exit 1
        IMGUI="$deps/imgui"
    fi
    [ -f "$IMGUI/imgui.h" ] || { echo "FAIL  no Dear ImGui in $IMGUI"; exit 1; }
}
