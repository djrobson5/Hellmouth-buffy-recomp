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

# gpu/vk.cpp has to carry the sample count wherever it builds a pipeline: a pass built for 1 sample drawing into a twin is a validation error and
# a black picture, and it shows only in the window. The source is read as text: no bare VK_SAMPLE_COUNT_1_BIT in a pipeline, PipeKey has the count
# (it is hashed as bytes, so two pipelines for different counts must differ), the pass pipelines take it, and the clears are by count.
VK="$RT/gpu/vk.cpp"
src_check() {  # name, grep -c pattern, minimum count
    n=$(grep -cE "$2" "$VK")
    if [ "$n" -ge "$3" ]; then echo "PASS  vk.cpp: $1 ($n)"; else echo "FAIL  vk.cpp: $1 (found $n, want at least $3)"; rc=1; fi
}
bare=$(grep -n "rasterizationSamples" "$VK" | grep -vE "^[0-9]+:[[:space:]]*//" | grep -c "VK_SAMPLE_COUNT_1_BIT")
if [ "$bare" -eq 0 ]; then echo "PASS  vk.cpp: no pipeline is built for a fixed single sample"; else echo "FAIL  vk.cpp: $bare pipeline(s) built with VK_SAMPLE_COUNT_1_BIT"; rc=1; fi
src_check "PipeKey has the sample count" "^        uint32_t samples;" 1
src_check "PipeKey is checked for padding" "static_assert\\(sizeof\\(PipeKey\\)" 1
src_check "the draw pipeline takes it from the key" "rasterizationSamples = VkSampleCountFlagBits\\(std::max\\(k\\.samples" 1
src_check "the pass pipelines take a sample count" "uint32_t samples = 1\\);|bool stencil_mask, uint32_t samples\\)" 2
src_check "the masked clear is by sample count" "clear_pipes_\\[4\\]\\[16\\]" 1
src_check "the draw key is set from the target pair" "k\\.samples = UseMs\\(rt, ds\\)" 1
src_check "the carry-over pass is made for the count" "msaa::kUpHlsl, 10, \"psmain\", kColorFormat, false, false, samples_" 1
src_check "the depth resolve takes the first sample" "VK_RESOLVE_MODE_SAMPLE_ZERO_BIT" 2

# the plain image is read after the twin is resolved into it: each reader calls ReadyRes in its own body (a function defined at column 0), and
# each write made outside a draw into a twin ends with MsWritten's barrier (the layout stays, so ToLayout records nothing)
calls() {  # function, what its body has to contain (an extended regex), what that means
    if awk -v fn="VkBackend::$1\\\\(" -v pat="$2" '$0 ~ "^[A-Za-z].*" fn {f=1} f && $0 ~ pat {found=1} f && /^}/ {f=0} END {exit !found}' "$VK"; then
        echo "PASS  vk.cpp: $1 $3"
    else
        echo "FAIL  vk.cpp: $1 does not $3"; rc=1
    fi
}
for fn in BindTexture Copy Sync BlitToScreen SceneDone SoftShadowFade; do calls $fn 'ReadyRes[(]' "calls ReadyRes before it reads a target's plain image"; done
for fn in MakeMs ReadyMs ClearMsStencil ReadyRes; do calls $fn 'MsWritten[(]' "orders its writes into a twin before the next rendering (MsWritten)"; done
calls SceneDone 'ReadyMs[(]' "carries the colour target into its twin before the multiply pass"
calls SoftShadowFade 'ClearMsStencil[(]' "clears the twin's stencil after the mask"
exit $rc
