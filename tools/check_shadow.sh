#!/bin/bash
# The soft shadow edge shaders (sdk/runtime/gpu/shadow.h), without a window or a GPU: tools/shadow_check.cpp built here (clang++, glslang from
# Homebrew) compiles each entry point as the Vulkan renderer does, and spirv-val checks the result. A shader that does not compile
# would otherwise show only in the window, as the shadow edge staying hard.
# Prints PASS or FAIL for each check; exits 1 on a FAIL. Needs glslang (brew install glslang; spirv-val comes with spirv-tools).
#   tools/check_shadow.sh
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
BREW=${BREW_PREFIX:-$(brew --prefix 2>/dev/null || echo /opt/homebrew)}
O="$REPO/build/shadow"
rm -rf "$O"; mkdir -p "$O" || { echo "FAIL  cannot make $O"; exit 1; }
[ -f "$BREW/include/glslang/Public/ShaderLang.h" ] || { echo "FAIL  glslang is not installed ($BREW/include/glslang): brew install glslang"; exit 1; }
clang++ -std=c++20 -O1 -g -Wall -Wextra -I"$REPO/sdk/runtime" -I"$BREW/include" -I"$BREW/include/glslang" "$REPO/tools/shadow_check.cpp" "$REPO/sdk/runtime/gpu/spirv.cpp" \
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
