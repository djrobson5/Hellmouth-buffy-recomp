#!/bin/bash
# The soft shadow edge shaders (runtime/gpu/shadow.h), without a window or a GPU: tools/checks/shadow_check.cpp built here (clang++, glslang from
# Homebrew) compiles each entry point as the Vulkan renderer does, and spirv-val checks the result. A shader that does not compile
# would otherwise show only in the window, as the shadow edge staying hard.
# Prints PASS or FAIL for each check; exits 1 on a FAIL. Needs glslang (brew install glslang; spirv-val comes with spirv-tools).
#   tools/checks/check_shadow.sh
# Compiles gpu/state.h with no game: GREENLIGHT_STATE_XDK=<build> (default 4432) picks the XDK whose render state numbers it takes.
source "$(dirname "$0")/common.sh"
BREW=$(brew_prefix)
check_begin shadow
[ -f "$BREW/include/glslang/Public/ShaderLang.h" ] || { echo "FAIL  glslang is not installed ($BREW/include/glslang): brew install glslang"; exit 1; }
clang++ -std=c++20 -O1 -g -Wall -Wextra $XDKFLAG -I"$RT" -I"$BREW/include" -I"$BREW/include/glslang" "$HERE/shadow_check.cpp" "$RT/gpu/spirv.cpp" \
    -L"$BREW/lib" -Wl,-rpath,"$BREW/lib" -lglslang -lSPIRV -lglslang-default-resource-limits -o "$O/shadow_check" || { echo "FAIL  shadow_check does not compile"; exit 1; }
"$O/shadow_check" "$O"
rc=$?
if command -v spirv-val > /dev/null; then
    for f in "$O"/*.spv; do
        [ -f "$f" ] || continue
        if spirv-val --target-env vulkan1.1 "$f" > "$f.val" 2>&1; then echo "PASS  spirv-val: $(basename "$f")"
        else echo "FAIL  spirv-val: $(basename "$f")"; sed 's/^/      /' "$f.val"; rc=1; fi
    done
else
    echo "FAIL  spirv-val is not installed (brew install spirv-tools)"; rc=1
fi
exit $rc
