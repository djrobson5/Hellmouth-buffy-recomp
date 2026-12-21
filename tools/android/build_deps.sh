#!/bin/bash
# build_deps.sh (Android): the libraries the Android app's libmain.so is built against, from source, for arm64-v8a, API 30, with the Android NDK:
#   SDL3 (shared: libSDL3.so goes in the APK, with SDL's own Java sources, copied from the same checkout), and, static, glslang with SPIRV-Tools and
#   its optimizer, and the build time headers (Vulkan-Headers, SPIRV-Headers).
#   tools/android/build_deps.sh [-o <out>] [-s <work>]   out: default ~/Projects/toolchains/android-deps; work: ~/Projects/toolchains/android-deps-src
# The pins are those of tools/mac/build_libs.sh (and, for SDL, of sdk/cmake/XbeRecomp.cmake): the same SDL3, glslang and SPIRV-Tools as the Mac and
# Windows builds. tools/android/package_android.sh checks that SDL's commit in <out>/licenses/sdl3/SOURCE.txt is the Mac's.
# Leaves in <out>: lib/libSDL3.so, lib/*.a, include/, sdl-java/ (SDL's Java classes, org/libsdl/app/*.java) and the licences in licenses/<name>/ with a
# SOURCE.txt (version, commit, pin) each. VERSIONS.txt is rewritten from them; the LLVM line that build_toolchain.sh keeps there stays. Skips what is
# already built from the pin (the pin names the flags too; FORCE=1 builds all again).
# Two things every file of the APK needs, and so every library here is built with them: 16 KB pages (-z max-page-size=16384: a LOAD segment of
# another alignment does not load on a device with 16 KB pages; tools/audit_android_package.py checks it) and no path of this machine in it
# (-ffile-prefix-map: SDL's and glslang's __FILE__ strings, an assert's message, would name the source folder).
set -euo pipefail

NDK=${NDK:-$HOME/Library/Android/sdk/ndk/27.1.12297006}
OUT=${ANDROID_DEPS:-$HOME/Projects/toolchains/android-deps}
WORK=${ANDROID_DEPS_SRC:-$HOME/Projects/toolchains/android-deps-src}
JOBS=${JOBS:-$(sysctl -n hw.ncpu)}
ANDROID_API=30
while getopts o:s: opt; do
    case $opt in o) OUT=$OPTARG ;; s) WORK=$OPTARG ;; *) echo "usage: $0 [-o out folder] [-s source and build folder]" >&2; exit 2 ;; esac
done
TC=$NDK/build/cmake/android.toolchain.cmake
[ -f "$TC" ] || { echo "no NDK at $NDK (set NDK=)" >&2; exit 1; }
for t in cmake ninja git; do command -v $t > /dev/null || { echo "$t is needed" >&2; exit 1; }; done
mkdir -p "$OUT/licenses" "$OUT/lib" "$OUT/include" "$WORK"
OUT=$(cd "$OUT" && pwd -P); WORK=$(cd "$WORK" && pwd -P)

KHR=https://github.com/KhronosGroup
# name, tag, commit: the same as tools/mac/build_libs.sh
VKH_TAG=vulkan-sdk-1.4.363.0;  VKH_COMMIT=6802bb4733b63ed5efd3adb308a6c885ef180ea1     # Vulkan-Headers
SPH_TAG=vulkan-sdk-1.4.363.0;  SPH_COMMIT=496543121ce6419f23d6fa5d7194ba66c36212d2     # SPIRV-Headers
SPT_TAG=vulkan-sdk-1.4.363.0;  SPT_COMMIT=ef96ed763b43b59b33b31b362f09a02b729fa1c9     # SPIRV-Tools
GLS_TAG=16.6.0;                GLS_COMMIT=e1b562a8bed273a02f30b59b66a5d499793cede5     # glslang
SDL_TAG=release-3.4.18;        SDL_COMMIT=829a65d769d935c4852f8159e964312c0957260a     # SDL3
BUILD="android-arm64-v8a api=$ANDROID_API ndk=$(basename "$NDK") pagesize=16384 prefix-map"

now() { date +%s; }
elapsed() { local s=$1 e; e=$(( $(now) - s )); printf '%d:%02d' $((e / 60)) $((e % 60)); }

# fetch <name> <repo url> <tag> <commit> : <work>/<name> at the pinned commit (a shallow clone of the tag, then the commit is checked: a moved
# tag fails here and not in the build)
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

# skip <name> <pin> <file>... : true if <name> was built from exactly this pin and its files are still there
skip() {
    local n=$1 pin=$2; shift 2
    [ -z "${FORCE:-}" ] && [ "$(sed -n 's/^pin: //p' "$OUT/licenses/$n/SOURCE.txt" 2> /dev/null)" = "$pin" ] || return 1
    local f; for f in "$@"; do [ -e "$OUT/$f" ] || return 1; done
}

# record <name> <version> <url> <commit> <pin> <licence file>... : SOURCE.txt and the licences, in <out>/licenses/<name>/ (a licence is part of what ships)
record() {
    local name=$1 version=$2 url=$3 commit=$4 pin=$5; shift 5
    local d=$OUT/licenses/$name f
    rm -rf "$d"; mkdir -p "$d"
    for f in "$@"; do
        [ -f "$f" ] || { echo "$name: licence file $f is missing" >&2; exit 1; }
        cp "$f" "$d/$(echo "${f#"$WORK"/}" | tr / _)"
    done
    { echo "name: $name"; echo "version: $version"; echo "source: $url"; echo "commit: $commit"
      echo "target: Android arm64-v8a API $ANDROID_API, NDK $(basename "$NDK")"; echo "built: $(date -u +%Y-%m-%d)"; echo "pin: $pin"; } > "$d/SOURCE.txt"
    # VERSIONS.txt: the LLVM line of build_toolchain.sh stays, one line for each component of this script follows
    local f2
    { grep '^LLVM ' "$OUT/VERSIONS.txt" 2> /dev/null || true
      for f2 in vulkan-headers spirv-headers spirv-tools glslang sdl3; do
          f=$OUT/licenses/$f2/SOURCE.txt
          [ -f "$f" ] && echo "$(sed -n 's/^name: //p' "$f") $(sed -n 's/^version: //p' "$f") $(sed -n 's/^commit: //p' "$f") $(sed -n 's/^source: //p' "$f")"
      done; } > "$OUT/VERSIONS.txt.new"
    mv "$OUT/VERSIONS.txt.new" "$OUT/VERSIONS.txt"
}

# CMake's build: the NDK's toolchain, the output the only prefix searched, 16 KB pages, and the folders of this machine out of the strings
MAPS="-ffile-prefix-map=$WORK=/src -ffile-prefix-map=$NDK=/ndk -ffile-prefix-map=$OUT=/deps"
COMMON=(-G Ninja "-DCMAKE_TOOLCHAIN_FILE=$TC" -DANDROID_ABI=arm64-v8a "-DANDROID_PLATFORM=android-$ANDROID_API" -DANDROID_STL=c++_static
        -DCMAKE_BUILD_TYPE=Release "-DCMAKE_INSTALL_PREFIX=$OUT" "-DCMAKE_PREFIX_PATH=$OUT" "-DCMAKE_FIND_ROOT_PATH=$OUT"
        -DCMAKE_POSITION_INDEPENDENT_CODE=ON -DCMAKE_INSTALL_LIBDIR=lib "-DCMAKE_MAKE_PROGRAM=$(command -v ninja)"
        "-DCMAKE_C_FLAGS=$MAPS" "-DCMAKE_CXX_FLAGS=$MAPS"
        "-DCMAKE_SHARED_LINKER_FLAGS=-Wl,-z,max-page-size=16384" "-DCMAKE_EXE_LINKER_FLAGS=-Wl,-z,max-page-size=16384")
cmake_build() { # <name> <source dir> <options...>
    local name=$1 src=$2; shift 2
    local b=$WORK/build-$name
    rm -rf "$b"
    cmake -S "$src" -B "$b" "${COMMON[@]}" "$@" > "$WORK/build-$name.log" 2>&1 || { tail -30 "$WORK/build-$name.log" >&2; exit 1; }
    cmake --build "$b" -j "$JOBS" >> "$WORK/build-$name.log" 2>&1 || { tail -30 "$WORK/build-$name.log" >&2; exit 1; }
    cmake --install "$b" >> "$WORK/build-$name.log" 2>&1
}

PIN="$VKH_TAG $VKH_COMMIT $BUILD"
if skip vulkan-headers "$PIN" include/vulkan/vulkan.h; then echo "vulkan-headers: $VKH_TAG already built"; else
    T0=$(now); fetch Vulkan-Headers $KHR/Vulkan-Headers.git "$VKH_TAG" "$VKH_COMMIT"
    cmake_build vulkan-headers "$WORK/Vulkan-Headers"
    record vulkan-headers "${VKH_TAG#vulkan-sdk-}" $KHR/Vulkan-Headers "$VKH_COMMIT" "$PIN" "$WORK/Vulkan-Headers/LICENSE.md" \
        "$WORK/Vulkan-Headers/LICENSES/Apache-2.0.txt" "$WORK/Vulkan-Headers/LICENSES/MIT.txt"
    echo "vulkan-headers: $(elapsed "$T0")"
fi

PIN="$SPH_TAG $SPH_COMMIT $BUILD"
if skip spirv-headers "$PIN" include/spirv/unified1/spirv.hpp; then echo "spirv-headers: $SPH_TAG already built"; else
    T0=$(now); fetch SPIRV-Headers $KHR/SPIRV-Headers.git "$SPH_TAG" "$SPH_COMMIT"
    cmake_build spirv-headers "$WORK/SPIRV-Headers" -DSPIRV_HEADERS_ENABLE_TESTS=OFF -DSPIRV_HEADERS_ENABLE_INSTALL=ON
    record spirv-headers "${SPH_TAG#vulkan-sdk-}" $KHR/SPIRV-Headers "$SPH_COMMIT" "$PIN" "$WORK/SPIRV-Headers/LICENSE"
    echo "spirv-headers: $(elapsed "$T0")"
fi

PIN="$SPT_TAG $SPT_COMMIT static headers=$SPH_COMMIT $BUILD"
if skip spirv-tools "$PIN" lib/libSPIRV-Tools.a lib/libSPIRV-Tools-opt.a; then echo "spirv-tools: $SPT_TAG already built"; else
    T0=$(now); fetch SPIRV-Tools $KHR/SPIRV-Tools.git "$SPT_TAG" "$SPT_COMMIT"
    cmake_build spirv-tools "$WORK/SPIRV-Tools" -DBUILD_SHARED_LIBS=OFF -DSPIRV_TOOLS_BUILD_STATIC=ON -DSPIRV_BUILD_COMPRESSION=OFF \
        -DSPIRV_SKIP_TESTS=ON -DSPIRV_SKIP_EXECUTABLES=ON -DSPIRV_WERROR=OFF -DSPIRV-Headers_SOURCE_DIR="$WORK/SPIRV-Headers"
    record spirv-tools "${SPT_TAG#vulkan-sdk-}" $KHR/SPIRV-Tools "$SPT_COMMIT" "$PIN" "$WORK/SPIRV-Tools/LICENSE"
    echo "spirv-tools: $(elapsed "$T0")"
fi

PIN="$GLS_TAG $GLS_COMMIT static opt tools=$SPT_COMMIT $BUILD"
if skip glslang "$PIN" lib/libglslang.a lib/libSPIRV.a lib/libglslang-default-resource-limits.a; then echo "glslang: $GLS_TAG already built"; else
    T0=$(now); fetch glslang $KHR/glslang.git "$GLS_TAG" "$GLS_COMMIT"
    cmake_build glslang "$WORK/glslang" -DBUILD_SHARED_LIBS=OFF -DENABLE_OPT=ON -DALLOW_EXTERNAL_SPIRV_TOOLS=ON -DENABLE_GLSLANG_BINARIES=OFF \
        -DGLSLANG_TESTS=OFF -DENABLE_CTEST=OFF -DBUILD_EXTERNAL=OFF
    record glslang "$GLS_TAG" $KHR/glslang "$GLS_COMMIT" "$PIN" "$WORK/glslang/LICENSE.txt"
    echo "glslang: $(elapsed "$T0")"
fi

# SDL3 (shared): zlib licence. The Java the app is built with is this checkout's, so that the classes and libSDL3.so are one version.
PIN="$SDL_TAG $SDL_COMMIT shared $BUILD"
if skip sdl3 "$PIN" lib/libSDL3.so include/SDL3/SDL.h sdl-java/org/libsdl/app/SDLActivity.java; then echo "sdl3: $SDL_TAG already built"; else
    T0=$(now); fetch SDL https://github.com/libsdl-org/SDL.git "$SDL_TAG" "$SDL_COMMIT"
    cmake_build sdl3 "$WORK/SDL" -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_TESTS=OFF -DSDL_INSTALL_TESTS=OFF -DSDL_EXAMPLES=OFF -DSDL_TEST_LIBRARY=OFF \
        -DSDL_INSTALL_DOCS=OFF
    rm -rf "$OUT/sdl-java"; mkdir -p "$OUT/sdl-java/org/libsdl"
    cp -R "$WORK/SDL/android-project/app/src/main/java/org/libsdl/app" "$OUT/sdl-java/org/libsdl/app"
    record sdl3 "${SDL_TAG#release-}" https://github.com/libsdl-org/SDL "$SDL_COMMIT" "$PIN" "$WORK/SDL/LICENSE.txt"
    echo "sdl3: $(elapsed "$T0")"
fi

echo "done: $OUT"; cat "$OUT/VERSIONS.txt"
du -h "$OUT/lib/libSDL3.so"
