#!/bin/bash
# The pixel shader a texture flag changes (runtime/gpu/shaders.cpp PixelHlsl), without a window or a GPU: tools/checks/pixel_flags_check.cpp built here
# (clang++, glslang from Homebrew) looks at the source and the pixel key of a stage with kTexWide (the glow chain's wide taps), kTexSharp and kTexSmooth
# beside one with none, compiles each to SPIR-V as the Vulkan renderer does, and spirv-val checks the result. A flag the key leaves out would show only
# in the window, as a stage taking another stage's shader from the cache.
# Prints PASS or FAIL for each check; exits 1 on a FAIL. Needs glslang (brew install glslang; spirv-val comes with spirv-tools).
#   tools/checks/check_pixel_flags.sh
# Compiles gpu/state.h with no game: GREENLIGHT_STATE_XDK=<build> (default 4432) picks the XDK whose render state numbers it takes.
source "$(dirname "$0")/common.sh"
BREW=$(brew_prefix)
check_begin pixelflags
[ -f "$BREW/include/glslang/Public/ShaderLang.h" ] || { echo "FAIL  glslang is not installed ($BREW/include/glslang): brew install glslang"; exit 1; }
clang++ -std=c++20 -O1 -g $XDKFLAG -I"$RT" -I"$BREW/include" -I"$BREW/include/glslang" "$HERE/pixel_flags_check.cpp" "$RT/gpu/shaders.cpp" \
    "$RT/gpu/spirv.cpp" -L"$BREW/lib" -Wl,-rpath,"$BREW/lib" -lglslang -lSPIRV -lglslang-default-resource-limits -o "$O/pixel_flags_check" ||
    { echo "FAIL  pixel_flags_check does not compile"; exit 1; }
"$O/pixel_flags_check" "$O"
rc=$?
if command -v spirv-val > /dev/null; then
    # before-hlsl-legalization: the tap functions take the texture and the sampler as arguments, which glslang writes as it does and the
    # renderer passes on as it is (sharptap and smoothtap are as old); the validator takes it only said so
    for f in "$O"/*.spv; do
        [ -f "$f" ] || continue
        if spirv-val --target-env vulkan1.1 --before-hlsl-legalization "$f" > "$f.val" 2>&1; then echo "PASS  spirv-val: $(basename "$f")"
        else echo "FAIL  spirv-val: $(basename "$f")"; sed 's/^/      /' "$f.val"; rc=1; fi
    done
else
    echo "FAIL  spirv-val is not installed (brew install spirv-tools)"; rc=1
fi
exit $rc
