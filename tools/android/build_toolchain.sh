#!/bin/bash
# build_toolchain.sh (Android): the compiler the game's first start runs on the player's phone, built from source: clang and lld, AArch64 only,
# static (nothing but libc, libm and libdl at run time), for Android arm64-v8a, API 30, with the Android NDK. The same LLVM as tools/mac/build_toolchain.sh.
#   tools/android/build_toolchain.sh [-o <out>] [-s <work>]   out: default ~/Projects/toolchains/android-deps; work: ~/Projects/toolchains/android-deps-src
# Leaves <out>/compiler/libclang.so and <out>/compiler/liblld.so: the real clang driver and the real lld, stripped, PIE executables (not shared
# libraries) named lib*.so, because Android runs files only from an app's native library folder and only packs lib*.so files into it
# (extractNativeLibs=true). The licences and the pin go in <out>/licenses/llvm/ and a line in <out>/VERSIONS.txt. Skips what is already built from
# the pinned version. The tools aren't wrappers. Clang is told -nostdinc by the first start, so no lib/clang/<version>/include is needed.
# The build tools of the Mac (tablegen) come from Xcode (/usr/bin/clang): nothing from Homebrew. We pass the flag for 16 KB pages (the NDK 27 default is untested):
# both binaries are linked with -z max-page-size=16384 here, and the script checks every LOAD segment.
#
# How the tools behave under these names (findings of the device test on a Retroid Pocket 5, Android 13, Dec 2026):
#  - liblld.so is lld, which picks its flavour from argv[0] and does not know the name: bare, it prints "lld is a generic driver" and exits 1.
#    Call it as `liblld.so -flavor gnu ...` (the ELF linker, ld.lld); `-flavor ld.lld` is the same. Both print LLD 23.1.5 for --version.
#  - libclang.so is the real driver. Its name tells it nothing (not "clang++"), but a .cpp is still C++ (by extension; -std=c++20 is taken),
#    and with -nostdinc -nostdinc++ it needs no resource directory or sysroot: it found nothing missing. Its default target is
#    aarch64-unknown-linux-android30; the first start passes -target aarch64-linux-android30 as the Mac's passes -target arm64-apple-macos13.
#    It reports InstalledDir as the folder it runs from.
#  - Both run from /data/local/tmp as the shell user (a file that is chmod 755 there runs; an app's data folder would not allow it).
#  - Object files are the same bytes as the Mac's clang (same LLVM, same flags, same relative paths) makes: it is a plain AArch64 compile.
set -euo pipefail

NDK=${NDK:-$HOME/Library/Android/sdk/ndk/27.1.12297006}
OUT=${ANDROID_DEPS:-$HOME/Projects/toolchains/android-deps}
WORK=${ANDROID_DEPS_SRC:-$HOME/Projects/toolchains/android-deps-src}
JOBS=${JOBS:-$(sysctl -n hw.ncpu)}
ANDROID_API=30
while getopts o:s: opt; do
    case $opt in o) OUT=$OPTARG ;; s) WORK=$OPTARG ;; *) echo "usage: $0 [-o out folder] [-s source and build folder]" >&2; exit 2 ;; esac
done
mkdir -p "$OUT/licenses" "$OUT/compiler" "$WORK"
OUT=$(cd "$OUT" && pwd -P); WORK=$(cd "$WORK" && pwd -P)

# the same LLVM as tools/mac/build_toolchain.sh (and the llvm-mingw the Windows toolchain is built from)
LLVM_URL=https://github.com/llvm/llvm-project
LLVM_TAG=llvmorg-23.1.5
LLVM_COMMIT=392dfff97d29b59d77e5cac6d4b6ef2585fe7117
PIN="$LLVM_TAG $LLVM_COMMIT android-arm64-v8a api=$ANDROID_API ndk=$(basename "$NDK") static pagesize=16384 zstd=off zlib=off"

TC=$NDK/build/cmake/android.toolchain.cmake
BIN=$NDK/toolchains/llvm/prebuilt/darwin-x86_64/bin
[ -f "$TC" ] && [ -x "$BIN/llvm-readelf" ] && [ -x "$BIN/llvm-strip" ] || { echo "no NDK at $NDK (set NDK=)" >&2; exit 1; }

now() { date +%s; }
elapsed() { local s=$1 e; e=$(( $(now) - s )); printf '%d:%02d' $((e / 60)) $((e % 60)); }

# fetch <name> <repo url> <tag> <commit> : <work>/<name> at the pinned commit (a shallow clone of the tag, then the commit is checked: a
# moved tag fails here and not in the build)
fetch() {
    local name=$1 url=$2 tag=$3 commit=$4 dir=$WORK/$1
    if [ ! -d "$dir/.git" ]; then
        rm -rf "$dir.tmp"
        git -c advice.detachedHead=false clone -q --depth 1 --branch "$tag" "$url" "$dir.tmp"
        mv "$dir.tmp" "$dir"
    fi
    local have; have=$(git -C "$dir" rev-parse 'HEAD^{commit}')
    [ "$have" = "$commit" ] || { echo "$name: $dir is at $have, not the pinned $commit ($tag)" >&2; exit 1; }
}

# no_homebrew <build folder> : a CMake build folder must not have found anything under Homebrew's prefixes (the tools that ran the build,
# cmake, ninja and python, may be there)
no_homebrew() {
    local hits
    hits=$(grep -E '/opt/homebrew|/usr/local' "$1/CMakeCache.txt" |
        grep -Ev '^//|^#|^(FIND_PACKAGE_MESSAGE_DETAILS_(Python[0-9]*|PkgConfig)|PKG_CONFIG_EXECUTABLE|_?Python[0-9]*_[A-Za-z_]*|CMAKE_COMMAND|CMAKE_MAKE_PROGRAM|CMAKE_CPACK_COMMAND|CMAKE_CTEST_COMMAND|CMAKE_EDIT_COMMAND|CMAKE_ROOT|CMAKE_IGNORE_PREFIX_PATH|CMAKE_GENERATOR_INSTANCE|PYTHON_EXECUTABLE|GIT_EXECUTABLE|CMAKE_GENERATOR)[:=]' || true)
    [ -z "$hits" ] || { echo "$1/CMakeCache.txt names Homebrew:" >&2; echo "$hits" >&2; exit 1; }
}

# check_binaries : what must hold of the two files before they go in an APK
check_binaries() {
    local f p s n h l bad=0
    for f in libclang.so liblld.so; do
        p=$OUT/compiler/$f
        [ -f "$p" ] || { echo "check: $p is missing" >&2; return 1; }
        n=$("$BIN/llvm-readelf" -d "$p" | sed -n 's/.*(NEEDED).*Shared library: \[\(.*\)\]/\1/p' | sort | tr '\n' ' ')
        for s in $n; do case $s in libc.so|libm.so|libdl.so) ;; *) echo "check: $f needs $s" >&2; bad=1 ;; esac; done
        h=$("$BIN/llvm-readelf" -h "$p"); l=$("$BIN/llvm-readelf" -lW "$p")   # (grep -q on a pipe would end it early and fail under pipefail)
        grep -q 'Type: *DYN' <<< "$h" || { echo "check: $f is not ET_DYN (a PIE executable)" >&2; bad=1; }
        grep -q 'INTERP' <<< "$l" || { echo "check: $f has no interpreter (it is not an executable)" >&2; bad=1; }
        awk '$1 == "LOAD" { n++; if ($NF != "0x4000") { print "check: '"$f"' LOAD align " $NF " is not 0x4000"; bad = 1 } } END { if (!n) { print "check: '"$f"' has no LOAD"; bad = 1 } exit bad }' <<< "$l" >&2 || bad=1
        echo "check: $f NEEDED: $n; $(sed -n 's/^ *Type: *//p' <<< "$h"); LOAD aligns: $(awk '$1 == "LOAD" { print $NF }' <<< "$l" | sort -u | tr '\n' ' '); $(stat -f %z "$p") bytes ($(du -h "$p" | cut -f1))"
    done
    [ "$bad" = 0 ] || { echo "check: failed" >&2; return 1; }
}

if [ "$(sed -n 's/^pin: //p' "$OUT/licenses/llvm/SOURCE.txt" 2> /dev/null)" = "$PIN" ] && [ -f "$OUT/compiler/libclang.so" ] && [ -f "$OUT/compiler/liblld.so" ]; then
    echo "llvm: $LLVM_TAG already built in $OUT/compiler"
    check_binaries
    exit 0
fi

T0=$(now)
fetch llvm-project "$LLVM_URL" "$LLVM_TAG" "$LLVM_COMMIT"
SRC=$WORK/llvm-project; HB=$WORK/build-llvm-host; B=$WORK/build-llvm-android
export MACOSX_DEPLOYMENT_TARGET=13.0
HIDE=("-DCMAKE_INSTALL_PREFIX=$OUT" "-DCMAKE_IGNORE_PREFIX_PATH=/opt/homebrew;/usr/local" "-DCMAKE_MAKE_PROGRAM=$(command -v ninja)")

# 1. the tools the build runs on this Mac (tablegen), built first with Xcode's clang, and handed to the cross build: LLVM's own nested build of them
#    (LLVM_NATIVE_TOOL_DIR unset) is not used
rm -rf "$HB"; mkdir -p "$HB"
cmake -S "$SRC/llvm" -B "$HB" -G Ninja -DCMAKE_BUILD_TYPE=Release "${HIDE[@]}" -DCMAKE_C_COMPILER=/usr/bin/clang -DCMAKE_CXX_COMPILER=/usr/bin/clang++ \
    -DLLVM_ENABLE_PROJECTS=clang -DLLVM_TARGETS_TO_BUILD=AArch64 -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_LIBXML2=OFF \
    -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_DOCS=OFF \
    -DCLANG_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_DOCS=OFF -DLLVM_ENABLE_ASSERTIONS=OFF -DLLVM_ENABLE_PLUGINS=OFF
no_homebrew "$HB"
cmake --build "$HB" --target llvm-tblgen llvm-min-tblgen clang-tblgen -j "$JOBS"
echo "llvm: host tools built in $(elapsed "$T0")"

# 2. clang and lld for the phone: the project list and the OFF list of tools/mac/build_toolchain.sh; static; no terminfo (Android has none)
rm -rf "$B"; mkdir -p "$B"
cmake -S "$SRC/llvm" -B "$B" -G Ninja -DCMAKE_BUILD_TYPE=Release "${HIDE[@]}" \
    "-DCMAKE_TOOLCHAIN_FILE=$TC" -DANDROID_ABI=arm64-v8a "-DANDROID_PLATFORM=android-$ANDROID_API" -DANDROID_STL=c++_static \
    "-DCMAKE_EXE_LINKER_FLAGS=-Wl,-z,max-page-size=16384" "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384" \
    -DCMAKE_POSITION_INDEPENDENT_CODE=ON "-DLLVM_NATIVE_TOOL_DIR=$HB/bin" \
    -DLLVM_HOST_TRIPLE=aarch64-linux-android "-DLLVM_DEFAULT_TARGET_TRIPLE=aarch64-linux-android$ANDROID_API" \
    -DLLVM_ENABLE_PROJECTS="clang;lld" -DLLVM_TARGETS_TO_BUILD=AArch64 -DLLVM_LINK_LLVM_DYLIB=OFF -DBUILD_SHARED_LIBS=OFF \
    -DLLVM_ENABLE_ZSTD=OFF -DLLVM_ENABLE_ZLIB=OFF -DLLVM_ENABLE_LIBXML2=OFF -DLLVM_ENABLE_LIBEDIT=OFF -DLLVM_ENABLE_TERMINFO=OFF \
    -DCLANG_ENABLE_STATIC_ANALYZER=OFF -DCLANG_ENABLE_ARCMT=OFF -DCLANG_ENABLE_CIR=OFF \
    -DLLVM_INCLUDE_TESTS=OFF -DLLVM_INCLUDE_EXAMPLES=OFF -DLLVM_INCLUDE_BENCHMARKS=OFF -DLLVM_INCLUDE_DOCS=OFF \
    -DCLANG_INCLUDE_TESTS=OFF -DCLANG_INCLUDE_DOCS=OFF -DLLD_INCLUDE_TESTS=OFF \
    -DLLVM_ENABLE_ASSERTIONS=OFF -DLLVM_ENABLE_BINDINGS=OFF -DLLVM_ENABLE_OCAMLDOC=OFF -DLLVM_ENABLE_PLUGINS=OFF
no_homebrew "$B"
cmake --build "$B" --target clang lld -j "$JOBS"

# real binaries: the driver (bin/clang is a link to clang-23) and lld (the real file; ld.lld and the others are links), under the names an APK carries
cp -f "$(realpath "$B/bin/clang")" "$OUT/compiler/libclang.so"
cp -f "$(realpath "$B/bin/lld")" "$OUT/compiler/liblld.so"
chmod u+w "$OUT/compiler/libclang.so" "$OUT/compiler/liblld.so"
"$BIN/llvm-strip" --strip-all "$OUT/compiler/libclang.so" "$OUT/compiler/liblld.so"
chmod 755 "$OUT/compiler/libclang.so" "$OUT/compiler/liblld.so"
check_binaries

# the pin, the licences (a licence is part of what ships) and the line of VERSIONS.txt
D=$OUT/licenses/llvm
rm -rf "$D"; mkdir -p "$D"
for f in "$SRC/LICENSE.TXT" "$SRC/llvm/LICENSE.TXT" "$SRC/clang/LICENSE.TXT" "$SRC/lld/LICENSE.TXT" \
         "$SRC/llvm/include/llvm/Support/LICENSE.TXT" "$SRC/llvm/lib/Support/COPYRIGHT.regex"; do
    [ -f "$f" ] || { echo "llvm: licence file $f is missing" >&2; exit 1; }
    cp "$f" "$D/$(echo "${f#"$WORK"/}" | tr / _)"
done
{
    echo "name: llvm"; echo "version: ${LLVM_TAG#llvmorg-} (clang, lld)"; echo "source: $LLVM_URL"; echo "commit: $LLVM_COMMIT"
    echo "target: Android arm64-v8a API $ANDROID_API, NDK $(basename "$NDK")"; echo "built: $(date -u +%Y-%m-%d)"; echo "pin: $PIN"
} > "$D/SOURCE.txt"
# VERSIONS.txt is shared with the libraries of build_deps.sh: this line is replaced, the others stay as they are
touch "$OUT/VERSIONS.txt"
{ grep -v '^LLVM ' "$OUT/VERSIONS.txt" || true; echo "LLVM ${LLVM_TAG#llvmorg-} $LLVM_COMMIT $LLVM_URL (clang, lld; Android arm64-v8a API $ANDROID_API, NDK $(basename "$NDK"))"; } > "$OUT/VERSIONS.txt.new"
mv "$OUT/VERSIONS.txt.new" "$OUT/VERSIONS.txt"
echo "llvm: built in $(elapsed "$T0"): libclang.so $(du -h "$OUT/compiler/libclang.so" | cut -f1), liblld.so $(du -h "$OUT/compiler/liblld.so" | cut -f1) -> $OUT/compiler"
