#!/bin/bash
# Anti-aliasing (runtime/gpu/msaa.h, and how gpu/vk.cpp uses it), without a window or a GPU: tools/checks/msaa_check.cpp built here (clang++, glslang
# from Homebrew) runs the sample count rules over cards that take different counts and compiles the carry-over pass as the Vulkan renderer does, and
# spirv-val checks the result. A pass that does not compile would otherwise show only in the window, as a plain target taking no part in a frame.
# Prints PASS or FAIL for each check; exits 1 on a FAIL. Needs glslang (brew install glslang; spirv-val comes with spirv-tools).
#   tools/checks/check_msaa.sh
source "$(dirname "$0")/common.sh"
BREW=$(brew_prefix)
check_begin msaa
[ -f "$BREW/include/glslang/Public/ShaderLang.h" ] || { echo "FAIL  glslang is not installed ($BREW/include/glslang): brew install glslang"; exit 1; }
clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$RT" -I"$BREW/include" -I"$BREW/include/glslang" "$HERE/msaa_check.cpp" "$RT/gpu/spirv.cpp" \
    -L"$BREW/lib" -Wl,-rpath,"$BREW/lib" -lglslang -lSPIRV -lglslang-default-resource-limits -o "$O/msaa_check" || { echo "FAIL  msaa_check does not compile"; exit 1; }
"$O/msaa_check" "$O"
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
