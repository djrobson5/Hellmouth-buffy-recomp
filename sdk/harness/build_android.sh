#!/bin/bash
# build_android.sh: the headless harness for Android, split the way the app is: a few lines of executable, the runtime as a shared library named
# libmain.so (what the app's Java side loads), and the game's code as a third file built from the generated sources by the recipe the first start
# runs (app/game_build.cpp, Target::Elf), which makes it ON the phone with the Android build of clang and lld (tools/android/build_toolchain.sh).
#   -r repo (holding sdk/ and src/)   -g generated folder of the image   -o out folder   -n exe name (default Buffy: the relaunch finds it by that name)
#   -G folder for the generated objects (unused: none are built)
#   -t folder tools/android/build_tools.sh left (its sdk_names.txt goes in compiler/, the names buffy_config binds)
# env: NDK (the Android NDK), JOBS, HOST_OPT (-O1, as the harness's other builds)
# Leaves in <out>: <name> (the executable), libmain.so (the runtime), game_code/ (the ABI token, game_code_flags.h, first_start_check: the first
# start's build code for Android), compiler/ (what that build finds beside the tools: include/, lib/ with the C library's link stubs,
# overrides.txt, and with -t sdk_names.txt and xdk/4432/layout.toml). The tools themselves are not made here: libclang.so and liblld.so (tools/android/build_toolchain.sh)
# and libxbe_recomp.so and libbuffy_config.so (tools/android/build_tools.sh) are lib*.so files of the app's native library folder, which first_start_check
# is given with --tools; compiler/ is its --app folder's data files (the app unpacks them from its assets).
# The game's code is not built here: `first_start_check --tools <folder of the lib*.so tools> --app <out> --data <folder> --game <disc image> --runtime <out>/libmain.so`
# does it, on the phone (or on a Mac, with a clang and an lld that run there under those names, as a check of the link line).
set -e
while getopts r:g:o:n:G:t: opt; do
    case $opt in
        r) REPO=$OPTARG ;; g) GEN=$OPTARG ;; o) OUT=$OPTARG ;; n) NAME=$OPTARG ;; G) ;; t) TOOLS=$OPTARG ;;
        *) sed -n 2,15p "$0"; exit 2 ;;
    esac
done
[ -n "$REPO" ] && [ -n "$GEN" ] && [ -n "$OUT" ] || { sed -n 2,15p "$0"; exit 2; }
NAME=${NAME:-Buffy}
REPO=$(realpath "$REPO"); GEN=$(realpath "$GEN"); mkdir -p "$OUT"; OUT=$(realpath "$OUT")
HERE=$(dirname "$(realpath "$0")"); RT=$REPO/sdk/runtime
NDK=${NDK:-$HOME/Library/Android/sdk/ndk/27.1.12297006}
LLVM=$NDK/toolchains/llvm/prebuilt/darwin-x86_64
[ -x "$LLVM/bin/aarch64-linux-android30-clang++" ] || { echo "no NDK at $NDK (NDK=)" >&2; exit 1; }
export CXX=$LLVM/bin/aarch64-linux-android30-clang++
JOBS=${JOBS:-$(sysctl -n hw.ncpu)}
CODE=$OUT/game_code; C=$OUT/compiler
mkdir -p "$CODE" "$C"

# the token and the flags the game's code is built with
cmake -DPLATFORM=android -DSDK_DIR="$(realpath "$HERE/..")" -DSOURCE_DIR="$REPO" -DGAME_DIR="$(basename "$GEN")" -DOUT_DIR="$CODE" -P "$HERE/../cmake/xbe_abi.cmake"

# The runtime: every source of the harness, as a shared library. -fvisibility=hidden leaves the names that carry X86_HOST_API and X86_FUNC (cpu/x86_ops.h)
# as its exports. The C++ exception runtime that the game's frames unwind through is the runtime's own copy of libc++abi (static), which must be the
# process's only one (its per thread record of the exceptions being handled is what x86_try_resume asks): the names the game's code calls are
# exported (EH_EXPORTS; host_exports.def.in lists the same for Windows). The unwinder is bionic's own (libc.so exports _Unwind_* since API 30):
# -unwindlib=none keeps the NDK's static copy of libunwind, whose names are hidden, out, so that this is the process's only one too.
EH_EXPORTS=${EH_EXPORTS:-"-Wl,--export-dynamic-symbol=__gxx_personality_v0 -Wl,--export-dynamic-symbol=__cxa_begin_catch -Wl,--export-dynamic-symbol=__cxa_end_catch -Wl,--export-dynamic-symbol=__cxa_rethrow -Wl,--export-dynamic-symbol=_ZSt9terminatev"}
export ARCH=-fPIC NO_GEN=1 JOBS
export HOST_FLAGS="-DXBE_GAME_CODE_DLL -DXBE_HARNESS_LIB -fvisibility=hidden -I$CODE"
export LINK_FLAGS="-shared -static-libstdc++ -unwindlib=none -Wl,--no-undefined -Wl,-soname,libmain.so $EH_EXPORTS"
"$HERE/build.sh" -r "$REPO" -g "$GEN" -o "$OUT" -n libmain.so

# the executable: main, and the runtime beside it (DT_NEEDED libmain.so, found in the executable's own folder: a relaunch runs it from there)
cat > "$OUT/exe_main.cpp" <<'EOF'
extern "C" int xbe_harness_main(int argc, char** argv);
int main(int argc, char** argv) { return xbe_harness_main(argc, argv); }
EOF
"$CXX" -O1 -pie -static-libstdc++ -o "$OUT/$NAME" "$OUT/exe_main.cpp" "$OUT/libmain.so" "-Wl,-rpath,\$ORIGIN" -Wl,--no-undefined
echo "built $OUT/$NAME and $OUT/libmain.so"

# the first start's build code, for Android: with the ELF flags (game_code_flags.h) it builds a shared library
"$CXX" -std=c++20 -O1 -pie -static-libstdc++ -Wl,-z,max-page-size=16384 -Wno-deprecated-declarations -I"$RT" -I"$CODE" -I"$GEN" \
    "$REPO/tools/first_start_check.cpp" "$RT/app/game_build.cpp" "$RT/kernel/disc.cpp" "$RT/kernel/crypto.cpp" -o "$CODE/first_start_check"

# what it finds beside the compiler: the headers, the C library's link stubs (API 30) and the runtime's overrides
rm -rf "$C/include"
mkdir -p "$C/include/cpu" "$C/include/freestanding" "$C/lib"
cp "$RT/cpu/x86_ops.h" "$RT/cpu/x86_context.h" "$C/include/cpu/"
cp "$RT"/cpu/freestanding/* "$C/include/freestanding/"
for l in libc.so libm.so; do cp -f "$LLVM/sysroot/usr/lib/aarch64-linux-android/30/$l" "$C/lib/$l"; done
NM=$LLVM/bin/llvm-nm "$REPO/sdk/host/list_overrides.sh" "$OUT/libmain.so" "$C/overrides.txt"
if [ -n "${TOOLS:-}" ]; then
    mkdir -p "$C/xdk/4432"
    cp -f "$TOOLS/sdk_names.txt" "$C/sdk_names.txt"
    cp -f "$REPO/sdk/xdk/4432/layout.toml" "$C/xdk/4432/"
fi
