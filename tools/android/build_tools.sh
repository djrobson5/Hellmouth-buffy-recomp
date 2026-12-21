#!/bin/bash
# build_tools.sh (Android): the first start's two own tools, xbe_recomp (the translator) and buffy_config (the config tool and the pictures), for
# Android arm64-v8a, API 30, with the Android NDK, from tools/CMakeLists.txt with their libraries (Zydis, toml++) as it gets them.
#   tools/android/build_tools.sh [-o <out>]    out: default <repo>/build/android-tools
# Leaves <out>/libxbe_recomp.so and <out>/libbuffy_config.so: stripped PIE executables named lib*.so (an app may run a file only from its native
# library folder, which holds only lib*.so files; see build_toolchain.sh), and <out>/sdk_names.txt, the data file buffy_config reads (the first
# start passes it with --names: beside the program is the read-only library folder). The compiler's own files (libclang.so, liblld.so) are
# made by build_toolchain.sh, which is pinned to an LLVM release; these two change with the repository, so they have their own script.
# CMake's cross build needs buffy_config for this Mac to list the SDK's names (XBE_HOST_TOOLS): <repo>/build/tools (tools/regen.sh's build), brought
# up to date here; Zydis and toml++ are taken from its _deps (fetched from github.com by CMake when that has none).
# The check at the end is the one build_toolchain.sh makes: only libc, libm and libdl needed, PIE, every LOAD segment aligned to 16 KB.
set -euo pipefail

HERE=$(cd "$(dirname "$0")" && pwd -P); REPO=$(cd "$HERE/../.." && pwd -P)
NDK=${NDK:-$HOME/Library/Android/sdk/ndk/27.1.12297006}
OUT=$REPO/build/android-tools
JOBS=${JOBS:-$(sysctl -n hw.ncpu)}
while getopts o: opt; do
    case $opt in o) OUT=$OPTARG ;; *) echo "usage: $0 [-o out folder]" >&2; exit 2 ;; esac
done
mkdir -p "$OUT"; OUT=$(cd "$OUT" && pwd -P)
BIN=$NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin
TC=$NDK/build/cmake/android.toolchain.cmake
[ -f "$TC" ] && [ -x "$BIN/llvm-readelf" ] && [ -x "$BIN/llvm-strip" ] || { echo "no NDK at $NDK (set NDK=)" >&2; exit 1; }
command -v cmake > /dev/null || { echo "cmake is needed (brew install cmake)" >&2; exit 1; }

# the tools for this Mac: only buffy_config is run (it lists the SDK's names)
HOST=$REPO/build/tools
FETCHED=()
for dep in zydis tomlplusplus; do
    [ -d "$HOST/_deps/$dep-src" ] && FETCHED+=("-DFETCHCONTENT_SOURCE_DIR_$(echo "$dep" | tr a-z A-Z)=$HOST/_deps/$dep-src")
done
cmake -S "$REPO/tools" -B "$HOST" -DCMAKE_POLICY_VERSION_MINIMUM=3.5 ${FETCHED[@]+"${FETCHED[@]}"} > "$OUT/host-cmake.log" 2>&1 ||
    { tail -20 "$OUT/host-cmake.log" >&2; exit 1; }
cmake --build "$HOST" -j "$JOBS" --target buffy_config > "$OUT/host-build.log" 2>&1 || { tail -20 "$OUT/host-build.log" >&2; exit 1; }

# the Android build: 16 KB pages (as build_toolchain.sh), no path of this machine in them (an assert's __FILE__)
B=$OUT/cmake
cmake -S "$REPO/tools" -B "$B" -DCMAKE_TOOLCHAIN_FILE="$TC" -DANDROID_ABI=arm64-v8a -DANDROID_PLATFORM=android-30 -DANDROID_STL=c++_static \
    -DCMAKE_BUILD_TYPE=Release -DCMAKE_POLICY_VERSION_MINIMUM=3.5 -DXBE_HOST_TOOLS="$HOST" \
    "-DCMAKE_EXE_LINKER_FLAGS=-Wl,-z,max-page-size=16384" "-DCMAKE_CXX_FLAGS=-ffile-prefix-map=$REPO=." "-DCMAKE_C_FLAGS=-ffile-prefix-map=$REPO=." \
    ${FETCHED[@]+"${FETCHED[@]}"} > "$OUT/cmake.log" 2>&1 || { tail -20 "$OUT/cmake.log" >&2; exit 1; }
cmake --build "$B" -j "$JOBS" --target xbe_recomp buffy_config buffy_config_names > "$OUT/build.log" 2>&1 || { tail -20 "$OUT/build.log" >&2; exit 1; }

rm -f "$OUT/libxbe_recomp.so" "$OUT/libbuffy_config.so" "$OUT/sdk_names.txt"
"$BIN/llvm-strip" -o "$OUT/libxbe_recomp.so" "$B/xbe_recomp"
"$BIN/llvm-strip" -o "$OUT/libbuffy_config.so" "$B/buffy_config"
cp -f "$B/sdk_names.txt" "$OUT/sdk_names.txt"

bad=0
for f in libxbe_recomp.so libbuffy_config.so; do
    p=$OUT/$f
    d=$("$BIN/llvm-readelf" -d "$p")
    n=$(sed -n 's/.*(NEEDED).*Shared library: \[\(.*\)\]/\1/p' <<< "$d" | sort | tr '\n' ' ')
    for s in $n; do case $s in libc.so|libm.so|libdl.so) ;; *) echo "check: $f needs $s" >&2; bad=1 ;; esac; done
    h=$("$BIN/llvm-readelf" -h "$p"); l=$("$BIN/llvm-readelf" -lW "$p")   # (grep -q on a pipe would end it early and fail under pipefail)
    grep -q 'Type: *DYN' <<< "$h" || { echo "check: $f is not ET_DYN (a PIE executable)" >&2; bad=1; }
    grep -q 'PIE' <<< "$d" || { echo "check: $f is not marked PIE" >&2; bad=1; }
    grep -q 'INTERP' <<< "$l" || { echo "check: $f has no interpreter (it is not an executable)" >&2; bad=1; }
    awk '$1 == "LOAD" { n++; if ($NF != "0x4000") { print "check: '"$f"' LOAD align " $NF " is not 0x4000"; bad = 1 } } END { if (!n) { print "check: '"$f"' has no LOAD"; bad = 1 } exit bad }' <<< "$l" >&2 || bad=1
    echo "check: $f NEEDED: $n; $(sed -n 's/^ *Type: *//p' <<< "$h"); LOAD aligns: $(awk '$1 == "LOAD" { print $NF }' <<< "$l" | sort -u | tr '\n' ' '); $(stat -f %z "$p") bytes ($(du -h "$p" | cut -f1))"
done
[ "$bad" = 0 ] || { echo "check: failed" >&2; exit 1; }
echo "built $OUT/libxbe_recomp.so, $OUT/libbuffy_config.so, $OUT/sdk_names.txt"
