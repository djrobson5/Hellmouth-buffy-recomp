#!/bin/bash
# package_android.sh: makes the Android release, out/Hellmouth-<version>-android-arm64.apk, from the repository and the outputs of the toolchain
# scripts, and audits it (tools/audit_android_package.py): a hand built APK (no Gradle) that holds no file made from the game. It is the Android
# counterpart of tools/package_mac.sh and package_windows.sh. Before it, once per machine (each leaves its output outside the repository):
#   tools/android/build_toolchain.sh   the phone's compiler, libclang.so and liblld.so (clang and lld from LLVM source; hours)   ANDROID_DEPS/compiler
#   tools/android/build_deps.sh        SDL3, glslang and the rest, at the pins of the Mac build (tools/mac/build_libs.sh)         ANDROID_DEPS
#   tools/android/make_release_key.sh  the release key (you run it; see below)
# and the game's generated folder (generated/game, tools/regen.sh), which the runtime is built against (nothing of it is compiled in).
#   tools/android/package_android.sh [--debug-key] [--debuggable] [-o <out folder>] [-w <work folder>]
#   tools/android/package_android.sh --check-tools [--debug-key]
#   tools/android/package_android.sh --print-release-cert
#   --debug-key    sign with a debug key (ANDROID_DEBUG_KEYSTORE, default ~/.android/debug.keystore, made if it is not there) instead of the release key.
#                  For a test on a device or the gates only: the file is named ...-debug-key.apk, and the audit and tools/release.sh refuse it as a release.
#                  An app signed with one key can't be updated by one signed with another (only uninstalled, which deletes its saves).
#   --debuggable   also make the app debuggable (run-as, and env.txt is read: GameBase.readEnvFile); never with the release key
#   --audit-only <apk>   builds nothing: audits that file as the release, against the pinned release certificate (tools/release.sh runs it on the
#                  file that goes out); neither the keystore nor the Keychain is touched
#   --check-tools  builds nothing: lists what is missing (the NDK, the SDK's build tools, a JDK, the compiler and the libraries of the toolchain scripts
#                  at the Mac build's pins, the game's generated folder and, without --debug-key, the keystore file, the pinned certificate and the
#                  Keychain item, which is asked for its existence only, never its password) and exits 1 if anything is. tools/release.sh runs it first.
#   --print-release-cert   prints the release certificate's SHA-256 (64 hex digits, nothing else on stdout) from the keystore, with the password from
#                  the Keychain (never printed). Run once after make_release_key.sh, and commit the output as tools/android/release-cert.sha256
#   -o             where the APK goes (default <repo>/out)       -w   the work folder (default <repo>/build/android; objects kept, so a second run is quick)
#                  both are made if they are not there, and refused if they are the repository, a folder that holds it, or the home folder or one that holds it
# Without --debug-key the release key is used and nothing else. Which key that is is PINNED in the repository: tools/android/release-cert.sha256 holds
# the SHA-256 of its certificate (public), and a release without that file is refused before the keystore or the Keychain is looked at. The keystore
# (HELLMOUTH_ANDROID_KEYSTORE, default ~/.android-release-keys/hellmouth-release.p12) is outside every repository, and its password is a macOS Keychain
# item (service HELLMOUTH_ANDROID_KEY_SERVICE, default hellmouth-android-release, account hellmouth): tools/android/make_release_key.sh makes both, and
# you run it. A release is refused before anything is built if the keystore is missing, the Keychain has no password, or the keystore's certificate is
# not the pinned one. This script reads the password from the Keychain only to sign (or to --print-release-cert), hands it to keytool and apksigner by
# environment (never a command line) and prints nothing of it. The audit compares the APK's signer with the pinned file too, never with the keystore,
# and fails on any other signer.
# Version: from src/common/game_info.cpp, as the Mac script's. versionName is it; versionCode = major * 1,000,000 + minor * 1,000 + patch (0.5.3 is
# 5003), which rises with every release as long as the minor and patch stay under 1000. The application ID is org.xboxsdk.t<title id> (the Mac's
# bundle ID scheme; a segment of a package name can't start with a digit): permanent once released. The label is the game's short title.
# What it holds (see tools/audit_android_package.py for the list that is checked):
#   lib/arm64-v8a/libmain.so           the runtime and the SDL host, no game code: the first start builds that on the phone, and dlopens it
#   lib/arm64-v8a/libSDL3.so           SDL3 at the Mac's pin (tools/android/build_deps.sh)
#   lib/arm64-v8a/libclang.so, liblld.so, libxbe_recomp.so, libbuffy_config.so   the compiler and the first start's two tools: programs, named lib*.so
#                                      because an app may run a file only from its native library folder (extractNativeLibs=true; build_toolchain.sh)
#   assets/compiler/                   what the compiler reads beside them: headers, the C library's link stubs, overrides.txt, sdk_names.txt, xdk/4432
#   assets/licenses/                   every third party component's licence and a SOURCE.txt (version, commit)
#   res/mipmap-*/ic_launcher.png       a plain icon of this project's own (tools/make_android_icon.py): nothing is made from the player's disc
# Nothing is uploaded, installed or opened.
set -euo pipefail

CALLER=$PWD
HERE=$(cd "$(dirname "$0")" && pwd -P); REPO=$(cd "$HERE/../.." && pwd -P)
cd "$REPO"
die() { echo "package_android: $*" >&2; exit 1; }
abs() { case $1 in /*) printf '%s' "$1" ;; *) printf '%s/%s' "$CALLER" "$1" ;; esac; }   # a relative -o or -w is the caller's, not the repository's

DEBUG_KEY=0 DEBUGGABLE=false AUDIT_ONLY= CHECK=0 PRINT_CERT=0
OUT_DIR=$REPO/out W=$REPO/build/android
while [ $# -gt 0 ]; do
    case $1 in
        --debug-key) DEBUG_KEY=1; shift ;;
        --debuggable) DEBUGGABLE=true; shift ;;
        --audit-only) [ $# -ge 2 ] || die "--audit-only needs an APK"; AUDIT_ONLY=$2; shift 2 ;;
        --check-tools) CHECK=1; shift ;;
        --print-release-cert) PRINT_CERT=1; shift ;;
        -o) [ $# -ge 2 ] && [ -n "$2" ] || die "-o needs a folder"; OUT_DIR=$(abs "$2"); shift 2 ;;
        -w) [ $# -ge 2 ] && [ -n "$2" ] || die "-w needs a folder"; W=$(abs "$2"); shift 2 ;;
        -h|--help) sed -n '2,/^set -euo/p' "$0" | sed '$d' | sed 's/^# \{0,1\}//'; exit 0 ;;
        *) echo "package_android: unknown argument $1 (-h for help)" >&2; exit 2 ;;
    esac
done
[ "$DEBUG_KEY" = 1 ] || [ "$DEBUGGABLE" = false ] || die "--debuggable goes only with --debug-key: a release is not debuggable"
[ "$CHECK$PRINT_CERT" != 11 ] || die "--check-tools and --print-release-cert do not go together"
[ "$PRINT_CERT" = 0 ] || [ "$DEBUG_KEY" = 0 ] || die "--print-release-cert is for the release key"
[ "$CHECK" = 0 ] || [ -z "$AUDIT_ONLY" ] || die "--check-tools and --audit-only do not go together"
FAILED=0
# a missing tool or file: a refusal, or with --check-tools one line of the list (the checks go on)
need() { if [ "$CHECK" = 1 ]; then echo "  MISSING: $*" >&2; FAILED=1; else die "$*"; fi; }
ok() { if [ "$CHECK" = 1 ]; then echo "  ok: $*"; fi; }

# ---- the tools and the outputs of the toolchain scripts ---------------------------------------------------------------------------------
NDK=${NDK:-$HOME/Library/Android/sdk/ndk/27.1.12297006}
ANDROID_SDK=${ANDROID_SDK:-$HOME/Library/Android/sdk}
BT=$ANDROID_SDK/build-tools/${BUILD_TOOLS_VERSION:-37.0.0}
AJAR=$ANDROID_SDK/platforms/${ANDROID_PLATFORM_DIR:-android-37.0}/android.jar
LLVM=$NDK/toolchains/llvm/prebuilt/darwin-x86_64
DEPS=${ANDROID_DEPS:-$HOME/Projects/toolchains/android-deps}
JOBS=${JOBS:-$(sysctl -n hw.ncpu)}
if [ -z "${JAVA_HOME:-}" ]; then JAVA_HOME="/Applications/Android Studio.app/Contents/jbr/Contents/Home"; fi
export JAVA_HOME
JBIN=$JAVA_HOME/bin
PATH=$JBIN:$PATH   # apksigner and keytool find this JDK's java first, not another one's

# the release key: where it is, and the certificate the repository pins for it (a public SHA-256, tools/android/release-cert.sha256)
KS=${HELLMOUTH_ANDROID_KEYSTORE:-$HOME/.android-release-keys/hellmouth-release.p12} KS_ALIAS=hellmouth
SERVICE=${HELLMOUTH_ANDROID_KEY_SERVICE:-hellmouth-android-release}
PIN_FILE=$HERE/release-cert.sha256 PIN=
KS_PASS=
read_pin() { # sets PIN: the pinned certificate's SHA-256, or a refusal that says what to do (this is the first thing a release looks at)
    PIN=$(grep -v '^[[:space:]]*#' "$PIN_FILE" 2> /dev/null | tr -d ':[:space:]' | tr 'A-F' 'a-f' || true)
    if [[ $PIN =~ ^[0-9a-f]{64}$ ]]; then ok "the pinned release certificate (tools/android/release-cert.sha256): ${PIN:0:16}..."; return 0; fi
    PIN=
    need "no pinned release certificate (tools/android/release-cert.sha256 is missing, or does not hold one SHA-256): once you have the release key, run  bash tools/android/package_android.sh --print-release-cert > tools/android/release-cert.sha256  and commit that file (it is only a fingerprint). A release is signed only by the certificate pinned there."
}
read_keychain_password() { # sets KS_PASS, quietly (no -w output goes anywhere but the variable)
    KS_PASS=$(security find-generic-password -s "$SERVICE" -a "$KS_ALIAS" -w 2> /dev/null) || die "the Keychain has no password for the release key (service $SERVICE, account $KS_ALIAS)"
    [ -n "$KS_PASS" ] || die "the Keychain's password for the release key is empty"
}
keystore_cert() { # prints the SHA-256 of the keystore's certificate (needs KS_PASS); the password goes to keytool by environment
    local fp
    fp=$(HELLMOUTH_KS_PASS=$KS_PASS "$JBIN/keytool" -list -keystore "$KS" -alias "$KS_ALIAS" -storepass:env HELLMOUTH_KS_PASS 2> /dev/null |
        sed -n 's/^Certificate fingerprint (SHA-256): //p' | tr -d ':' | tr 'A-F' 'a-f') || true
    [[ $fp =~ ^[0-9a-f]{64}$ ]] || die "could not read the release certificate's fingerprint from $KS"
    printf '%s\n' "$fp"
}
if [ "$PRINT_CERT" = 1 ]; then
    [ -x "$JBIN/keytool" ] || die "no $JBIN/keytool: a JDK (JAVA_HOME=; Android Studio's own is the default)"
    [ -f "$KS" ] || die "there is no release key ($KS): run  bash tools/android/make_release_key.sh  first"
    read_keychain_password
    keystore_cert
    KS_PASS=
    echo "That is the release certificate's SHA-256. Redirected into tools/android/release-cert.sha256 and committed, it is the one a release is signed with." >&2
    exit 0
fi

[ -x "$LLVM/bin/aarch64-linux-android30-clang++" ] || need "no NDK at $NDK (NDK=): the Android NDK 27 with API 30 is needed"
for t in aapt2 d8 zipalign apksigner; do [ -x "$BT/$t" ] || need "no $BT/$t: the Android SDK's build tools (ANDROID_SDK=, BUILD_TOOLS_VERSION=)"; done
[ -f "$AJAR" ] || need "no $AJAR (ANDROID_SDK=, ANDROID_PLATFORM_DIR=)"
for t in javac keytool; do [ -x "$JBIN/$t" ] || need "no $JBIN/$t: a JDK (JAVA_HOME=; Android Studio's own is the default)"; done
for t in cmake python3 zip shasum git; do command -v $t > /dev/null || need "$t is needed"; done
ok "the NDK ($NDK), the SDK's build tools ($BT), a JDK ($JAVA_HOME) and the commands"
for f in "$DEPS/compiler/libclang.so" "$DEPS/compiler/liblld.so"; do
    [ -f "$f" ] || need "$f is missing: the phone's compiler is made by tools/android/build_toolchain.sh (it takes hours; ANDROID_DEPS=$DEPS)"
done
for f in "$DEPS/lib/libSDL3.so" "$DEPS/sdl-java/org/libsdl/app/SDLActivity.java" "$DEPS/licenses/sdl3/SOURCE.txt" "$DEPS/lib/libglslang.a"; do
    [ -f "$f" ] || need "$f is missing: tools/android/build_deps.sh makes it (ANDROID_DEPS=$DEPS)"
done
{ [ -d generated/game ] && [ -f assets/Default.xbe ]; } || need "generated/game or assets/Default.xbe is missing: the runtime is built against the game's generated headers (tools/regen.sh)"

# the SDL, glslang and SPIR-V of the Android build are the Mac build's (tools/mac/build_libs.sh) and the CMake build's (sdk/cmake/XbeRecomp.cmake)
pin() { sed -n "s/^$1_TAG=\([^;[:space:]]*\);.*$1_COMMIT=\([0-9a-f]\{40\}\).*/\1 \2/p" tools/mac/build_libs.sh; }
check_pin() { # <MAC prefix> <licences folder>
    local want have
    want=$(pin "$1"); have=$(sed -n 's/^commit: //p' "$DEPS/licenses/$2/SOURCE.txt" 2> /dev/null || true)
    if [ -n "$want" ] && [ "${want#* }" = "$have" ]; then ok "$2 is at the Mac build's pin"
    else need "$2 in $DEPS is at ${have:-no commit}, not the Mac build's pin (${want:-none found}): run tools/android/build_deps.sh"; fi
}
for p in VKH:vulkan-headers SPH:spirv-headers SPT:spirv-tools GLS:glslang SDL:sdl3; do check_pin "${p%%:*}" "${p#*:}"; done
SDL_TAG=$(pin SDL); SDL_TAG=${SDL_TAG% *}
grep -q "GIT_TAG $SDL_TAG " sdk/cmake/XbeRecomp.cmake || need "sdk/cmake/XbeRecomp.cmake does not fetch SDL at $SDL_TAG, the Mac build's pin"
echo "SDL3 ${SDL_TAG#release-}: the pin of the Mac and CMake builds ($(sed -n 's/^commit: //p' "$DEPS/licenses/sdl3/SOURCE.txt" 2> /dev/null | cut -c1-12))"
# Dear ImGui: the tag the Mac and CMake builds fetch, and the commit it must be (build_libmain checks the checkout against it)
IMGUI_TAG=v1.91.0 IMGUI_COMMIT=8199457a7d9e453f8d3d9cadc14683fb54a858b5
grep -q "GIT_TAG $IMGUI_TAG " sdk/cmake/XbeRecomp.cmake && grep -q -- "--branch $IMGUI_TAG " sdk/host/build.sh || need "sdk/cmake/XbeRecomp.cmake or sdk/host/build.sh does not fetch Dear ImGui at $IMGUI_TAG"
# the manifest's target SDK: the audit reads the same line
TARGET_SDK=$(sed -n 's/.*android:targetSdkVersion="\([0-9][0-9]*\)".*/\1/p' "$HERE/app/AndroidManifest.xml.in" | head -1)
[[ $TARGET_SDK =~ ^[0-9]+$ ]] || die "no targetSdkVersion in tools/android/app/AndroidManifest.xml.in"

# ---- what it is: version, application ID, label ----------------------------------------------------------------------------------------
GAME_INFO=src/common/game_info.cpp
VERSION=$(sed -n 's/.*\.version = "buffy-port \(.*\)",.*/\1/p' $GAME_INFO)
[[ $VERSION =~ ^([0-9]+)\.([0-9]+)\.([0-9]+)$ ]] || die "no version of the form X.Y.Z in $GAME_INFO (found \"$VERSION\")"
MAJOR=${BASH_REMATCH[1]} MINOR=${BASH_REMATCH[2]} PATCH=${BASH_REMATCH[3]}
[ "$MAJOR" -lt 2000 ] && [ "$MINOR" -lt 1000 ] && [ "$PATCH" -lt 1000 ] || die "version $VERSION does not fit versionCode = major * 1000000 + minor * 1000 + patch"
VERSION_CODE=$((MAJOR * 1000000 + MINOR * 1000 + PATCH))
TITLE_ID=$(sed -n 's/.*\.title_id = 0x\([0-9A-Fa-f]\{8\}\),.*/\1/p' $GAME_INFO | tr 'A-F' 'a-f')
[[ $TITLE_ID =~ ^[0-9a-f]{8}$ ]] || die "no title ID in $GAME_INFO"
APP_ID=org.xboxsdk.t$TITLE_ID
LABEL=$(sed -n 's/.*\.short_title = L"\([^"]*\)",.*/\1/p' $GAME_INFO)
[ -n "$LABEL" ] || die "no short title in $GAME_INFO"
echo "Hellmouth $VERSION: $APP_ID, versionCode $VERSION_CODE, label \"$LABEL\""

# ---- the signing key: checked before anything is built ----------------------------------------------------------------------------------
if [ "$DEBUG_KEY" = 1 ]; then
    KS=${ANDROID_DEBUG_KEYSTORE:-$HOME/.android/debug.keystore} KS_ALIAS=androiddebugkey KS_PASS=android
    if [ ! -f "$KS" ] && [ "$CHECK" = 0 ]; then
        mkdir -p "$(dirname "$KS")"
        "$JBIN/keytool" -genkeypair -keystore "$KS" -storepass android -keypass android -alias androiddebugkey -keyalg RSA -keysize 2048 \
            -validity 10000 -dname "CN=Android Debug,O=Android,C=US" > /dev/null 2>&1 || die "could not make the debug keystore $KS"
    fi
    APK_NAME=Hellmouth-$VERSION-android-arm64-debug-key.apk
    CERT_ARGS=(--debug-signed)
    [ "$CHECK" = 1 ] || echo "WARNING: signing with the DEBUG key ($KS): a build to test on a device. It is not a release, and release.sh will not take it."
else
    APK_NAME=Hellmouth-$VERSION-android-arm64.apk
    CERT_ARGS=(--release)
    # the pinned certificate first, and the keystore file next: with either missing, the Keychain is not asked at all (not even for its existence)
    read_pin
    if [ -z "$AUDIT_ONLY" ]; then
        if [ -f "$KS" ]; then ok "the release keystore ($KS)"
        else need "there is no release key ($KS): run  bash tools/android/make_release_key.sh  yourself once, or use --debug-key for a test build"; fi
        if [ "$CHECK" = 1 ]; then
            # whether the item is there, without its password: no prompt, no secret
            if [ -f "$KS" ] && [ -n "$PIN" ]; then
                if security find-generic-password -s "$SERVICE" -a "$KS_ALIAS" > /dev/null 2>&1; then ok "the Keychain has the release key's password (service $SERVICE)"
                else need "the Keychain has no password for the release key (service $SERVICE, account $KS_ALIAS)"; fi
            fi
        elif [ -n "$PIN" ]; then
            read_keychain_password
            [ "$(keystore_cert)" = "$PIN" ] || die "the certificate in $KS is not the one pinned in tools/android/release-cert.sha256 (${PIN:0:16}...): the wrong keystore, or the pin is of another key"
            echo "signing with the release key in $KS (certificate SHA-256 $PIN, the pinned one)"
        fi
    fi
fi
if [ "$CHECK" = 1 ]; then
    if [ "$FAILED" = 0 ]; then echo "check-tools: everything is there ($([ "$DEBUG_KEY" = 1 ] && echo "debug key" || echo "release key"))"; exit 0; fi
    echo "check-tools: something is missing (above)" >&2
    exit 1
fi

# ---- the audit ---------------------------------------------------------------------------------------------------------------------------
audit() { # <apk>
    local cmd=(python3 -I tools/audit_android_package.py "$1" --xbe "$REPO/assets/Default.xbe" --generated "$REPO/generated/game" --version "$VERSION"
               --build-tools "$BT" --llvm-bin "$LLVM/bin" --java-home "$JAVA_HOME" ${CERT_ARGS[@]+"${CERT_ARGS[@]}"})
    [ "$DEBUGGABLE" = false ] || cmd+=(--allow-debuggable)
    "${cmd[@]}"
}
if [ -n "$AUDIT_ONLY" ]; then
    [ -f "$AUDIT_ONLY" ] || die "$AUDIT_ONLY is not a file"
    audit "$AUDIT_ONLY"
    exit 0
fi

# the work folder is emptied below (rm -rf <work>/apk) and the APK is written to the output folder: neither may be the repository, a folder that holds
# it, the home folder, a folder that holds that, or nothing
HOME_REAL=$(cd "$HOME" && pwd -P)
safe_folder() { # <what> <folder>: makes it, and echoes its real path if it is none of those
    local real
    [ -n "$2" ] || die "$1 is empty"
    mkdir -p "$2"; real=$(cd "$2" && pwd -P)
    [ -n "$real" ] && [ "$real" != / ] || die "$1 is the root folder"
    case $REPO/ in "$real"/*) die "$1 ($real) is the repository or a folder that holds it" ;; esac
    case $HOME_REAL/ in "$real"/*) die "$1 ($real) is the home folder or a folder that holds it" ;; esac
    printf '%s' "$real"
}
W=$(safe_folder "the work folder (-w)" "$W"); OUT_DIR=$(safe_folder "the output folder (-o)" "$OUT_DIR")
APK=$OUT_DIR/$APK_NAME
A=$W/apk
now() { date +%s; }
T0=$(now)
elapsed() { local e=$(( $(now) - $1 )); printf '%d:%02d' $((e / 60)) $((e % 60)); }

# ---- libmain.so: the runtime and the SDL host, with no game code -------------------------------------------------------------------------
# The source list is sdk/host/build.sh's for the Mac without its Mac only files (sdk/host/host_android.cpp stands in) and without Recomp Achievements
# (a C library the Mac build compiles; the code that uses it does nothing without it). Linked as the harness runtime is (sdk/harness/build_android.sh): the
# executable's side of the game code's binding (XBE_GAME_CODE_DLL, default visibility only for X86_HOST_API and X86_FUNC), the one libc++abi of the
# process with its exception names exported, bionic's own unwinder. 16 KB pages, and no path of this machine in its strings (-ffile-prefix-map).
build_libmain() {
    local SO=$W/so SDKH=$REPO/sdk/host RT=$REPO/sdk/runtime IMGUI=$REPO/build/_deps/imgui-src CODE
    mkdir -p "$SO"; CODE=$SO/game_code; mkdir -p "$CODE"
    if [ ! -f "$IMGUI/imgui.h" ]; then   # the same Dear ImGui as the Mac build (sdk/host/build.sh)
        mkdir -p "$(dirname "$IMGUI")"
        git -c advice.detachedHead=false clone -q --depth 1 --branch "$IMGUI_TAG" https://github.com/ocornut/imgui.git "$IMGUI"
    fi
    # the tag is checked against its commit, as build_deps.sh's fetch does: a moved tag fails here, and not in the build
    local have; have=$(git -C "$IMGUI" rev-parse 'HEAD^{commit}' 2> /dev/null || true)
    [ "$have" = "$IMGUI_COMMIT" ] || die "Dear ImGui in $IMGUI is at ${have:-no commit}, not the pinned $IMGUI_COMMIT ($IMGUI_TAG): delete that folder and run again"
    # the token and the flags the game's library is built with on the phone (game_code_flags.h)
    cmake -DPLATFORM=android -DSDK_DIR="$REPO/sdk" -DSOURCE_DIR="$REPO" -DGAME_DIR=game -DOUT_DIR="$CODE" -P "$REPO/sdk/cmake/xbe_abi.cmake" > /dev/null
    local sha want
    sha=$(shasum -a 1 "$REPO"/assets/[Dd]efault.xbe | head -1 | cut -d' ' -f1)
    want="extern const char kImageSha1[] = \"$sha\";"
    [ "$(cat "$SO/xbe_hash.cpp" 2> /dev/null)" = "$want" ] || echo "$want" > "$SO/xbe_hash.cpp"
    local EH_EXPORTS="-Wl,--export-dynamic-symbol=__gxx_personality_v0 -Wl,--export-dynamic-symbol=__cxa_begin_catch -Wl,--export-dynamic-symbol=__cxa_end_catch -Wl,--export-dynamic-symbol=__cxa_rethrow -Wl,--export-dynamic-symbol=_ZSt9terminatev"
    local MAPS="-ffile-prefix-map=$REPO=. -ffile-prefix-map=$DEPS=/deps -ffile-prefix-map=$NDK=/ndk"
    case "$REPO$DEPS$NDK" in *[[:space:]]*) die "a space in the path of the repository, ANDROID_DEPS or NDK: the compiler flags take none" ;; esac
    CXX=$LLVM/bin/aarch64-linux-android30-clang++ JOBS=$JOBS ARCH=-fPIC NO_GEN=1 HOST_OPT=-O2 RENDER_THREAD=1 \
    HOST_FLAGS="$MAPS -I$DEPS/include -I$SDKH -I$DEPS/include/glslang -I$IMGUI -DXBE_HOST_VULKAN -DIMGUI_IMPL_VULKAN_NO_PROTOTYPES -DXBE_ANDROID_LOG -DXBE_GAME_CODE_DLL -fvisibility=hidden -I$CODE" \
    LINK_FLAGS="-shared -static-libstdc++ -unwindlib=none -Wl,--no-undefined -Wl,-z,max-page-size=16384 -Wl,-soname,libmain.so $EH_EXPORTS -L$DEPS/lib -lSDL3 -lglslang -lSPIRV -lglslang-default-resource-limits -lSPIRV-Tools-opt -lSPIRV-Tools -llog -landroid -ldl -lm" \
    "$REPO/sdk/harness/build.sh" -r "$REPO" -g "$REPO/generated/game" -o "$SO" -n libmain.so \
        -x '/harness/(app_headless|main_test|pad_script|null_audio)\.cpp' \
        -e "$SDKH/main.cpp" -e "$SDKH/preview.cpp" -e "$SDKH/script_pad.cpp" -e "$SDKH/audio_sdl.cpp" -e "$SDKH/host_android.cpp" -e "$SDKH/ui_events.cpp" \
        -e "$SDKH/first_start.cpp" -e "$RT/app/game_build.cpp" \
        -e "$RT/app/achievements.cpp" -e "$RT/app/overlay.cpp" -e "$RT/app/subtitles.cpp" -e "$RT/app/menu_paint.cpp" -e "$RT/app/menu_fonts.cpp" -e "$RT/app/touch_host.cpp" \
        -e "$IMGUI/imgui.cpp" -e "$IMGUI/imgui_draw.cpp" -e "$IMGUI/imgui_tables.cpp" -e "$IMGUI/imgui_widgets.cpp" -e "$IMGUI/backends/imgui_impl_vulkan.cpp" \
        -e "$RT/core/input.cpp" -e "$RT/app/keyboard.cpp" -e "$RT/app/game_files.cpp" -e "$RT/app/settings.cpp" \
        -e "$RT/gpu/vk.cpp" -e "$RT/gpu/vk_loader.cpp" -e "$RT/gpu/vk_probe.cpp" -e "$RT/gpu/spirv.cpp" \
        -e "$SO/xbe_hash.cpp" > "$W/libmain.log" 2>&1 || { tail -30 "$W/libmain.log" >&2; die "the build of libmain.so failed (the whole log: $W/libmain.log)"; }
}
echo "== libmain.so"
build_libmain
echo "   built in $(elapsed "$T0") ($(du -h "$W/so/libmain.so" | cut -f1) with its symbols and debug information)"

# ---- the first start's two tools -------------------------------------------------------------------------------------------------------
echo "== libxbe_recomp.so, libbuffy_config.so"
"$HERE/build_tools.sh" -o "$W/tools" > "$W/tools.log" 2>&1 || { tail -30 "$W/tools.log" >&2; die "tools/android/build_tools.sh failed (the whole log: $W/tools.log)"; }
TOOLS=$W/tools
for f in libxbe_recomp.so libbuffy_config.so sdk_names.txt; do [ -f "$TOOLS/$f" ] || die "$TOOLS/$f was not made"; done

# ---- the APK's files --------------------------------------------------------------------------------------------------------------------
echo "== the APK"
rm -rf "$A"; mkdir -p "$A/classes" "$A/dex" "$A/lib/arm64-v8a" "$A/res" "$A/flat" "$A/assets/compiler"
# Java: SDL's own classes (the pinned checkout's) and ours
"$JBIN/javac" --release 8 -Xlint:-options -cp "$AJAR" -d "$A/classes" "$DEPS"/sdl-java/org/libsdl/app/*.java "$HERE"/app/java/org/xboxsdk/greenlight/*.java
"$BT/d8" --lib "$AJAR" --min-api 30 --output "$A/dex" $(find "$A/classes" -name '*.class')
# the icon: this project's own plain H, never anything of the player's disc. --no-crunch keeps the PNGs as they are (the audit compares them).
python3 -I tools/make_android_icon.py "$A/res" > /dev/null
"$BT/aapt2" compile --no-crunch --dir "$A/res" -o "$A/flat"
# the manifest, from the template
esc() { printf '%s' "$1" | sed -e 's/[\\|&]/\\&/g'; }   # for the replacement text of sed
xesc() { printf '%s' "$1" | sed -e 's/&/\&amp;/g' -e 's/</\&lt;/g' -e 's/>/\&gt;/g' -e 's/"/\&quot;/g' -e "s/'/\&apos;/g"; }   # for an attribute's value
sed -e "s|@APPLICATION_ID@|$(esc "$(xesc "$APP_ID")")|g" -e "s|@VERSION_CODE@|$VERSION_CODE|g" -e "s|@VERSION_NAME@|$(esc "$(xesc "$VERSION")")|g" \
    -e "s|@LABEL@|$(esc "$(xesc "$LABEL")")|g" -e "s|@DEBUGGABLE@|$DEBUGGABLE|g" "$HERE/app/AndroidManifest.xml.in" > "$A/AndroidManifest.xml"
left=$(grep -oE '@[A-Z][A-Z_]+@' "$A/AndroidManifest.xml" | sort -u | tr '\n' ' ' || true)
[ -z "$left" ] || die "the manifest has a placeholder left: $left"
# what the compiler reads besides its programs (the activity unpacks it into the app's files folder: GameBase.unpackCompilerData)
C=$A/assets/compiler
RT=$REPO/sdk/runtime
mkdir -p "$C/include/cpu" "$C/include/freestanding" "$C/lib" "$C/xdk/4432"
cp "$RT/cpu/x86_ops.h" "$RT/cpu/x86_context.h" "$C/include/cpu/"
cp "$RT"/cpu/freestanding/* "$C/include/freestanding/"
for l in libc.so libm.so; do cp -f "$LLVM/sysroot/usr/lib/aarch64-linux-android/30/$l" "$C/lib/$l"; done
NM=$LLVM/bin/llvm-nm "$REPO/sdk/host/list_overrides.sh" "$W/so/libmain.so" "$C/overrides.txt"
cp -f "$TOOLS/sdk_names.txt" "$C/sdk_names.txt"
cp -f "$REPO/sdk/xdk/4432/layout.toml" "$C/xdk/4432/"
# the licences: each component's, with a SOURCE.txt (version, commit) where tools/android/build_*.sh made one, and the project's own
L=$A/assets/licenses
mkdir -p "$L"
for c in llvm sdl3 glslang spirv-tools spirv-headers vulkan-headers; do
    [ -f "$DEPS/licenses/$c/SOURCE.txt" ] || die "$DEPS/licenses/$c/SOURCE.txt is missing (tools/android/build_deps.sh and build_toolchain.sh make it)"
    cp -R "$DEPS/licenses/$c" "$L/$c"
done
ZYDIS=; for d in "$REPO/build/tools/_deps/zydis-src"; do [ -f "$d/LICENSE" ] && ZYDIS=$d; done
[ -n "$ZYDIS" ] && [ -f "$ZYDIS/dependencies/zycore/LICENSE" ] || die "no Zydis sources in build/tools/_deps (build_tools.sh fetches them)"
mkdir "$L/zydis"
cp "$ZYDIS/LICENSE" "$L/zydis/Zydis-LICENSE.txt"
cp "$ZYDIS/dependencies/zycore/LICENSE" "$L/zydis/Zycore-LICENSE.txt"
{ echo "name: zydis (and zycore)"; echo "version: $(git -C "$ZYDIS" describe --tags) (zycore $(git -C "$ZYDIS/dependencies/zycore" describe --tags))"
  echo "source: https://github.com/zyantific/zydis"; echo "commit: $(git -C "$ZYDIS" rev-parse HEAD) (zycore $(git -C "$ZYDIS/dependencies/zycore" rev-parse HEAD))"
  echo "used by: libxbe_recomp.so (the recompiler tool of the first start)"; } > "$L/zydis/SOURCE.txt"
cp LICENSE "$L/Hellmouth-LICENSE.txt"
cp sdk/LICENSE "$L/XboxXBERecomp-LICENSE.txt"
cp sdk/ATHELAS-LICENSE "$L/Athelas-LICENSE.txt"
cp sdk/licenses/LiberationSans-OFL.txt sdk/licenses/Exo2-OFL.txt sdk/licenses/ShareTechMono-OFL.txt "$L/"
cp sdk/runtime/third_party/smaa/LICENSE.txt "$L/SMAA-LICENSE.txt"
{
    # the SDK's list up to the parts that are for Windows only
    sed '/^AMD FidelityFX \/ FSR SDK/,$d' sdk/THIRD_PARTY.txt
    echo "Libraries and programs of the Android app, each with its licence and a SOURCE.txt (version, commit) in licenses/<folder>/"
    echo
    for c in sdl3:SDL3 glslang:glslang spirv-tools:SPIRV-Tools spirv-headers:SPIRV-Headers vulkan-headers:Vulkan-Headers llvm:LLVM zydis:Zydis; do
        echo "  ${c#*:} $(sed -n 's/^version: //p' "$L/${c%%:*}/SOURCE.txt" | head -1)  (licenses/${c%%:*}/)"
    done
    echo
    echo "SDL3 is lib/arm64-v8a/libSDL3.so, with SDL's Java classes in classes.dex. glslang and SPIRV-Tools are linked into libmain.so, and the Vulkan and"
    echo "SPIR-V headers are what it is compiled against. LLVM (clang, lld) is libclang.so and liblld.so, built from source with AArch64 only; the C++"
    echo "library of the Android NDK (libc++, libc++abi: LLVM, the same licence) is linked into those and into libmain.so and the tools. Zydis and Zycore are"
    echo "linked into libxbe_recomp.so. Apache License v2.0 with LLVM Exceptions applies to LLVM."
    echo "Dear ImGui, toml++, stb, Liberation Sans, Exo 2, Share Tech Mono and SMAA are above."
    echo "The Xbox SDK this project is based on (XboxXBERecomp by TGP482, and Athelas by Shagg), MIT: XboxXBERecomp-LICENSE.txt, Athelas-LICENSE.txt."
} > "$L/THIRD_PARTY.txt"
# the libraries: the symbols kept (names in a tombstone), the debug information out
"$LLVM/bin/llvm-strip" --strip-debug -o "$A/lib/arm64-v8a/libmain.so" "$W/so/libmain.so"
cp -f "$DEPS/lib/libSDL3.so" "$A/lib/arm64-v8a/libSDL3.so"
cp -f "$DEPS/compiler/libclang.so" "$DEPS/compiler/liblld.so" "$TOOLS/libxbe_recomp.so" "$TOOLS/libbuffy_config.so" "$A/lib/arm64-v8a/"
chmod 755 "$A"/lib/arm64-v8a/*.so
# resources.arsc, the manifest, the assets; then the code and the libraries; aligned (16 KB, for a device with 16 KB pages), signed
"$BT/aapt2" link -o "$A/base.apk" --manifest "$A/AndroidManifest.xml" -I "$AJAR" --min-sdk-version 30 --target-sdk-version "$TARGET_SDK" \
    --version-code "$VERSION_CODE" --version-name "$VERSION" -A "$A/assets" "$A"/flat/*.flat
cp "$A/dex/classes.dex" "$A/classes.dex"
(cd "$A" && zip -q -X -D base.apk classes.dex && zip -q -X -D -r base.apk lib)
"$BT/zipalign" -f -P 16 4 "$A/base.apk" "$A/aligned.apk"
rm -f "$APK" "$APK.idsig"
# the password reaches apksigner by its environment, for this one command
HELLMOUTH_KS_PASS=$KS_PASS "$BT/apksigner" sign --ks "$KS" --ks-pass env:HELLMOUTH_KS_PASS --key-pass env:HELLMOUTH_KS_PASS --ks-key-alias "$KS_ALIAS" \
    --v1-signing-enabled false --v4-signing-enabled false --out "$APK" "$A/aligned.apk"
KS_PASS=

# ---- the audit ---------------------------------------------------------------------------------------------------------------------------
echo "== audit"
audit "$APK"
echo
ls -l "$APK"
echo "built in $(elapsed "$T0")"
