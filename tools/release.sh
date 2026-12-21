#!/bin/bash
# Makes a Hellmouth release: checks, builds and audits what is going out, and creates the GitHub release with the Windows and Mac zips and, on a
# machine that has the Android toolchain, the Android APK.
#   tools/release.sh [--dry-run] [--publish] <notes.md>
#
#   <notes.md>   the release notes, written by hand. @SHA256_WINDOWS@, @SHA256_MAC@ and @SHA256_ANDROID@ in it are replaced by the SHA-256 of the two zips
#                and the APK. The notes must name the assets (Hellmouth-<version>-windows-x64.zip, Hellmouth-<version>-macos-arm64.zip and, when
#                the APK is made, Hellmouth-<version>-android-arm64.apk) and no asset of another version (a name copied forward from the last release);
#                with no APK made (no Android toolchain here) they must not name it, or hold @SHA256_ANDROID@.
#   --publish    create the release published and as the latest one. The default is a draft, which only the repository's owners see.
#   --dry-run    do everything up to the release, print the command that would create it, and stop. Nothing is created.
#   -h           this text
#
# The version is the one in src/common/game_info.cpp; the release is v<version>, made from HEAD. In order, stopping at the first failure:
#   1. preconditions: a clean working tree; HEAD is origin/main (this script never pushes); v<version> is not a tag, here or on origin,
#      and no release has its name; gh is signed in; LLVM_MINGW (llvm-mingw for this machine), MAC_DEPS (the source-built Mac libraries and
#      compiler, tools/mac/build_libs.sh) and RECOMPLAUNCHER_GUIDE (RecompLauncher's developer guide, recomplauncher-agent.md) are set and
#      exist; the notes file exists. The Android APK is made only if the phone's compiler is here (ANDROID_DEPS, default
#      ~/Projects/toolchains/android-deps, tools/android/build_toolchain.sh): without it the release has no APK, and says so. With it,
#      tools/android/package_android.sh --check-tools must pass: the NDK, the SDK's build tools, a JDK, the libraries at their pins, and the release key
#      (tools/android/make_release_key.sh, which you run; then --print-release-cert into tools/android/release-cert.sha256, committed): the keystore,
#      the pinned certificate and the Keychain item. A machine that can build the app and is not set up for it stops here, not after the gates
#   2. gates, each logged under out/release-<version>/: the Windows build, the first start's tools, tools/check_game_code_dll.sh,
#      tools/check_config_tool.sh, tools/package_windows.sh (which makes the Windows zip), tools/sim_first_start.sh, the Mac builds, and
#      tools/package_mac.sh (which makes the Mac zip: Buffy.app and recomplauncher.json, signed ad hoc) with tools/mac/sim_package_mac.sh; and,
#      with the Android toolchain, tools/android/package_android.sh signed with the RELEASE key (not the debug key the gates test with)
#   3. the Android APK is audited again against the pinned release certificate (tools/android/package_android.sh --audit-only), and the Mac zip is
#      audited again (tools/audit_mac_package.py on its contents extracted): only the allowed files, none made from the game,
#      nothing naming this machine, the app verifies. The Mac asset is no longer a source archive: GitHub's own "Source code" archives of the tag remain
#   4. the notes, filled in, in out/release-<version>/notes.md
#   5. gh release create (the target is HEAD, from git rev-parse)
#   6. checks after: both assets downloaded back and compared by SHA-256; a published release: the public download URLs answer and
#      releases/latest is the new tag; a draft: its page answers 404 to someone signed out
#
# Tests of this script only (each is refused without --dry-run, and none changes what the checks of a real release do):
#   HELLMOUTH_RELEASE_SKIP_CLEAN_CHECK=1   do not stop for a working tree that is not clean (the files are still listed)
#   HELLMOUTH_RELEASE_SKIP_TAG_CHECK=1     do not stop for a tag or a release that exists (so that an old version can be played through)
#   --skip-gates                           skip step 2; the two zips (and the APK, if it is made) of the version must already be in out/ (and the Mac build in build/app-dylib-deps)
# Needs: git, gh, curl, python3, zip, unzip, ditto, codesign, and what the gates need (see tools/package_windows.sh, tools/package_mac.sh and
# tools/sim_first_start.sh); for the APK also tools/android/package_android.sh's (the Android SDK and NDK, a JDK).
set -euo pipefail

DRY=0 PUBLISH=0 SKIP_GATES=0 NOTES_IN=
die() { echo "release: $*" >&2; exit 1; }

parse_args() {
    local a
    for a in "$@"; do
        case $a in
            -h|--help) awk 'NR == 1 { next } /^#/ { sub(/^# ?/, ""); print; next } { exit }' "$0"; exit 0 ;;
            --dry-run) DRY=1 ;;
            --publish) PUBLISH=1 ;;
            --skip-gates) SKIP_GATES=1 ;;
            -*) echo "release: unknown option $a (-h for help)" >&2; exit 2 ;;
            *) [ -z "$NOTES_IN" ] || { echo "release: one notes file only (-h for help)" >&2; exit 2; }; NOTES_IN=$a ;;
        esac
    done
    [ -n "$NOTES_IN" ] || { echo "usage: tools/release.sh [--dry-run] [--publish] <notes.md>   (-h for help)" >&2; exit 2; }
    if [ "$DRY" = 0 ]; then
        [ "$SKIP_GATES" = 0 ] || die "--skip-gates only goes with --dry-run"
        [ -z "${HELLMOUTH_RELEASE_SKIP_TAG_CHECK:-}" ] && [ -z "${HELLMOUTH_RELEASE_SKIP_CLEAN_CHECK:-}" ] ||
            die "HELLMOUTH_RELEASE_SKIP_TAG_CHECK and HELLMOUTH_RELEASE_SKIP_CLEAN_CHECK only go with --dry-run"
    fi
}

# temporary folders, removed when the script ends, however it ends
TEMPS=()
cleanup() { [ "${#TEMPS[@]}" = 0 ] || rm -rf "${TEMPS[@]}"; }
trap cleanup EXIT

sha256() { shasum -a 256 "$1" | cut -d' ' -f1; }

check_preconditions() {
    # 1a. a clean tree: nothing staged, changed or untracked (ignored files do not count)
    local dirty
    dirty=$(git status --porcelain)
    if [ -n "$dirty" ]; then
        if [ -n "${HELLMOUTH_RELEASE_SKIP_CLEAN_CHECK:-}" ]; then
            echo "note: the working tree is not clean (HELLMOUTH_RELEASE_SKIP_CLEAN_CHECK): $(echo "$dirty" | wc -l | tr -d ' ') path(s)"
        else
            echo "$dirty" | head -20 | sed 's/^/    /' >&2
            die "the working tree is not clean (see above): commit, stash or remove these first"
        fi
    fi
    # 1b. the version
    VERSION=$(sed -n 's/.*\.version = "buffy-port \(.*\)",.*/\1/p' src/common/game_info.cpp)
    [[ $VERSION =~ ^[0-9]+\.[0-9]+\.[0-9]+$ ]] || die "no version of the form X.Y.Z in src/common/game_info.cpp (found \"$VERSION\")"
    TAG=v$VERSION
    WNAME=Hellmouth-$VERSION-windows-x64.zip
    MNAME=Hellmouth-$VERSION-macos-arm64.zip
    ANAME=Hellmouth-$VERSION-android-arm64.apk
    TITLE="Hellmouth $VERSION (experimental)"
    # 1c. HEAD is origin/main
    git fetch --quiet --no-tags origin main || die "git fetch origin main failed"
    HEAD_SHA=$(git rev-parse HEAD)
    local main_sha
    main_sha=$(git rev-parse --verify --quiet refs/remotes/origin/main) || die "origin/main not found"
    [ "$HEAD_SHA" = "$main_sha" ] ||
        die "HEAD (${HEAD_SHA:0:7}) is not origin/main (${main_sha:0:7}): push main first (this script never pushes)"
    # 1d. gh, then the tag and the release names
    command -v gh > /dev/null || die "gh is not installed"
    gh auth status > /dev/null 2>&1 || die "gh is not signed in: run gh auth login"
    SLUG=$(gh repo view --json nameWithOwner --jq .nameWithOwner) || die "cannot read the repository's name with gh repo view"
    if [ -z "${HELLMOUTH_RELEASE_SKIP_TAG_CHECK:-}" ]; then
        [ -z "$(git ls-remote --tags origin "refs/tags/$TAG")" ] || die "tag $TAG exists on origin"
        if git rev-parse --verify --quiet "refs/tags/$TAG" > /dev/null; then die "tag $TAG exists locally"; fi
        # a draft has no tag yet: look through the releases too
        local clash
        clash=$(gh api "repos/$SLUG/releases" --paginate --jq ".[] | select(.tag_name == \"$TAG\" or .name == \"$TITLE\") | .html_url") ||
            die "cannot list the releases with gh api"
        [ -z "$clash" ] || die "a release for $TAG exists ($(echo "$clash" | head -1))"
    else
        echo "note: tag and release checks skipped (HELLMOUTH_RELEASE_SKIP_TAG_CHECK)"
    fi
    # 1e. the environment and the notes
    [ -n "${LLVM_MINGW:-}" ] || die "LLVM_MINGW is not set: llvm-mingw for this machine"
    [ -d "$LLVM_MINGW" ] || die "LLVM_MINGW is not a folder: $LLVM_MINGW"
    [ -n "${RECOMPLAUNCHER_GUIDE:-}" ] || die "RECOMPLAUNCHER_GUIDE is not set: RecompLauncher's developer guide (recomplauncher-agent.md)"
    [ -f "$RECOMPLAUNCHER_GUIDE" ] || die "RECOMPLAUNCHER_GUIDE is not a file: $RECOMPLAUNCHER_GUIDE"
    [ -n "${MAC_DEPS:-}" ] || die "MAC_DEPS is not set: the source-built Mac libraries and compiler (tools/mac/build_toolchain.sh and build_libs.sh), which the Mac zip is made from"
    [ -d "$MAC_DEPS/lib" ] || die "MAC_DEPS is not a folder with lib/: $MAC_DEPS"
    export LLVM_MINGW RECOMPLAUNCHER_GUIDE MAC_DEPS
    # the Android APK: with the phone's compiler on this machine; without it, none (and the notes say nothing of one)
    ANDROID=0
    local adeps=${ANDROID_DEPS:-$HOME/Projects/toolchains/android-deps}
    if [ -f "$adeps/compiler/libclang.so" ] && [ -f "$adeps/compiler/liblld.so" ]; then
        ANDROID=1
        # everything the APK needs, before the long gates: the tools, the libraries at their pins, and the release key (the keystore file, the pinned
        # certificate tools/android/release-cert.sha256, the Keychain item's existence; never its password)
        bash tools/android/package_android.sh --check-tools ||
            die "the Android toolchain is here ($adeps) but the machine is not set up for the APK (the list above; a debug key is never released): fix it, or release without the toolchain"
        echo "note: the Android APK is made and signed with the release key"
    else
        echo "note: no Android toolchain here ($adeps/compiler/libclang.so): this release has no Android APK (tools/android/build_toolchain.sh makes it)"
    fi
    [ -f "$NOTES_IN" ] || die "the notes file does not exist: $NOTES_IN"
    echo "OK preconditions: $TAG from ${HEAD_SHA:0:7} (origin/main) in $SLUG"
}

run_gates() {
    local L=$1
    # the same checks as after any change (tools/gates.sh), plus the Windows zip this release uploads
    bash tools/gates.sh --logs "$L" || die "a gate failed (above); logs in $L"
    [ -f "$WZIP" ] || die "tools/package_windows.sh did not make $WZIP"
    [ -f "$MZIP" ] || die "tools/package_mac.sh did not make $MZIP"
    # the APK: the gates' own Android check is signed with the debug key; the release's is made here, with the release key, and audited as such
    if [ "$ANDROID" = 1 ]; then
        bash tools/android/package_android.sh -o "$REPO/out" > "$L/package-android.log" 2>&1 ||
            { tail -15 "$L/package-android.log" >&2; die "tools/android/package_android.sh failed (the whole log: $L/package-android.log)"; }
        [ -f "$AAPK" ] || die "tools/android/package_android.sh did not make $AAPK"
    fi
}

# The APK is the one tools/android/package_android.sh made (in run_gates): audited again here as the file that goes out, with the release certificate:
# the signer must be the release key's, never the debug key's.
check_android_apk() {
    [ "$ANDROID" = 1 ] || return 0
    [ -f "$AAPK" ] || die "$AAPK is missing: tools/android/package_android.sh makes it"
    bash tools/android/package_android.sh --audit-only "$AAPK" > "$L/audit-android.log" 2>&1 ||
        { tail -15 "$L/audit-android.log" >&2; die "the Android APK fails its audit (the whole list: $L/audit-android.log)"; }
    grep -q 'AUDIT PASSED.*signed with the release key' "$L/audit-android.log" || die "the Android audit did not pass with the release key ($L/audit-android.log)"
    echo "OK android apk: $(grep -m1 'total,' "$L/audit-android.log" | sed 's/^ *[0-9]* *//'); $(grep -m1 '^signature:' "$L/audit-android.log"); audited (the release key's signature, no game code or data, nothing naming this machine)"
}

# The Mac zip is the one tools/package_mac.sh made (in the gates): its contents are extracted and audited again here, as the file that goes out.
check_mac_zip() {
    local tmp B=$REPO/build/app-dylib-deps
    [ -f "$MZIP" ] || die "$MZIP is missing: tools/package_mac.sh makes it (the gates run it)"
    [ -f "$B/build/Buffy.dylib" ] && [ -f "$B/game_code/abi_inputs.txt" ] || die "no Mac build in $B to audit against: sdk/host/build.sh -r . -g generated/game -o build/app-dylib-deps -n Buffy --game-code-dylib"
    tmp=$(mktemp -d "${TMPDIR:-/tmp}/hellmouth-mac-zip.XXXXXX"); TEMPS+=("$tmp")
    ditto -x -k --noqtn "$MZIP" "$tmp"
    python3 -I tools/audit_mac_package.py "$tmp/Hellmouth-$VERSION-macos-arm64" --zip "$MZIP" --dylib "$B/build/Buffy.dylib" --xbe assets/Default.xbe \
        --generated generated/game --abi-inputs "$B/game_code/abi_inputs.txt" --version "$VERSION" > "$L/audit-mac.log" 2>&1 ||
        { tail -15 "$L/audit-mac.log" >&2; die "the Mac zip fails its audit (the whole list: $L/audit-mac.log)"; }
    echo "OK mac zip: $(grep -m1 '^zip:' "$L/audit-mac.log"); $(grep -m1 'total,' "$L/audit-mac.log" | sed 's/^ *[0-9]* *//'); audited (only the allowed files, none made from the game, nothing naming this machine, the app verifies)"
}

fill_notes() {
    local asha=
    [ "$ANDROID" = 0 ] || asha=$(sha256 "$AAPK")
    if [ "$ANDROID" = 0 ]; then
        ! grep -qF "@SHA256_ANDROID@" "$NOTES_IN" || die "the notes hold @SHA256_ANDROID@, but there is no Android APK in this release (no Android toolchain on this machine)"
        ! grep -qF "$ANAME" "$NOTES_IN" || die "the notes name $ANAME, but there is no Android APK in this release (no Android toolchain on this machine)"
    fi
    sed -e "s/@SHA256_WINDOWS@/$(sha256 "$WZIP")/g" -e "s/@SHA256_MAC@/$(sha256 "$MZIP")/g" -e "s/@SHA256_ANDROID@/$asha/g" "$NOTES_IN" > "$NOTES"
    local left other
    left=$(grep -oE '@[A-Z][A-Z0-9_]{2,}@' "$NOTES" | sort -u | tr '\n' ' ' || true)
    [ -z "$left" ] || die "the notes have a placeholder left: $left"
    grep -qF "$WNAME" "$NOTES" || die "the notes do not name $WNAME"
    grep -qF "$MNAME" "$NOTES" || die "the notes do not name $MNAME"
    [ "$ANDROID" = 0 ] || grep -qF "$ANAME" "$NOTES" || die "the notes do not name $ANAME"
    other=$(grep -oE 'Hellmouth-[0-9]+\.[0-9]+\.[0-9]+-[A-Za-z0-9_.-]*' "$NOTES" | grep -vF "Hellmouth-$VERSION-" | sort -u | tr '\n' ' ' || true)
    [ -z "$other" ] || die "the notes name an asset of another version (copied forward?): $other"
    grep -qF "$(sha256 "$WZIP")" "$NOTES" || echo "note: the notes do not hold the Windows zip's SHA-256 (no @SHA256_WINDOWS@ in them)"
    grep -qF "$(sha256 "$MZIP")" "$NOTES" || echo "note: the notes do not hold the Mac zip's SHA-256 (no @SHA256_MAC@ in them)"
    [ "$ANDROID" = 0 ] || grep -qF "$asha" "$NOTES" || echo "note: the notes do not hold the Android APK's SHA-256 (no @SHA256_ANDROID@ in them)"
    echo "OK notes: $NOTES"
}

# After the release is made: the two assets are downloaded back through the API and compared with the local zips.
verify_release() { # uses SLUG TAG TITLE PUBLISH WNAME MNAME WZIP MZIP
    local json id html tmp n
    tmp=$(mktemp -d "${TMPDIR:-/tmp}/hellmouth-verify.XXXXXX"); TEMPS+=("$tmp")
    if [ "$PUBLISH" = 1 ]; then
        json=$(gh api "repos/$SLUG/releases/tags/$TAG") || die "no release for $TAG after the create"
    else
        # a draft has no tag yet: the release is found by its name among the drafts
        id=$(gh api "repos/$SLUG/releases" --paginate --jq ".[] | select(.draft == true and .name == \"$TITLE\") | .id" | head -1)
        [ -n "$id" ] || die "no draft named \"$TITLE\" after the create"
        json=$(gh api "repos/$SLUG/releases/$id")
    fi
    html=$(echo "$json" | python3 -I -c 'import json,sys; print(json.load(sys.stdin)["html_url"])')
    local assets=("$WNAME:$WZIP" "$MNAME:$MZIP") names=("$WNAME" "$MNAME")
    if [ "$ANDROID" = 1 ]; then assets+=("$ANAME:$AAPK"); names+=("$ANAME"); fi
    for n in "${assets[@]}"; do
        local name=${n%%:*} file=${n#*:} aid remote
        aid=$(echo "$json" | python3 -I -c 'import json,sys; print(next((a["id"] for a in json.load(sys.stdin)["assets"] if a["name"] == sys.argv[1]), ""))' "$name")
        [ -n "$aid" ] || die "the release has no asset $name"
        gh api -H "Accept: application/octet-stream" "repos/$SLUG/releases/assets/$aid" > "$tmp/$name"
        remote=$(sha256 "$tmp/$name")
        [ "$remote" = "$(sha256 "$file")" ] || die "$name downloaded back is not the file that was uploaded (SHA-256 ${remote:0:12}... against $(sha256 "$file" | cut -c1-12)...)"
        echo "OK $name: downloaded back, same SHA-256 ($remote)"
    done
    if [ "$PUBLISH" = 1 ]; then
        local url code
        for n in "${names[@]}"; do
            url=$(echo "$json" | python3 -I -c 'import json,sys; print(next(a["browser_download_url"] for a in json.load(sys.stdin)["assets"] if a["name"] == sys.argv[1]))' "$n")
            # the first byte only: the status is 206 for a range, 200 if the server ignores it
            code=$(curl -s -L -r 0-0 -o /dev/null -w '%{http_code}' "$url")
            [ "$code" = 200 ] || [ "$code" = 206 ] || die "the public download of $n answers $code: $url"
            echo "OK public download of $n answers $code"
        done
        local latest
        latest=$(gh api "repos/$SLUG/releases/latest" --jq .tag_name)
        [ "$latest" = "$TAG" ] || die "releases/latest is $latest, not $TAG"
        echo "OK releases/latest is $TAG"
    else
        local code
        code=$(curl -s -o /dev/null -w '%{http_code}' "$html")
        [ "$code" = 404 ] || die "the draft's page answers $code to someone signed out (404 is right): $html"
        echo "OK the draft's page answers 404 signed out"
    fi
    echo "release: $html"
}

main() {
    parse_args "$@"
    cd "$(dirname "$0")/.."
    REPO=$PWD
    NOTES_IN=$(cd "$(dirname "$NOTES_IN")" 2>/dev/null && printf '%s/%s' "$PWD" "$(basename "$NOTES_IN")") || die "the notes file does not exist: $NOTES_IN"
    check_preconditions
    WZIP=$REPO/out/$WNAME MZIP=$REPO/out/$MNAME AAPK=$REPO/out/$ANAME
    L=$REPO/out/release-$VERSION NOTES=$L/notes.md
    mkdir -p "$L"
    if [ "$SKIP_GATES" = 1 ]; then
        echo "note: gates skipped (--skip-gates)"
        [ -f "$WZIP" ] || die "--skip-gates needs $WZIP, made by tools/package_windows.sh"
        [ -f "$MZIP" ] || die "--skip-gates needs $MZIP, made by tools/package_mac.sh"
        [ "$ANDROID" = 0 ] || [ -f "$AAPK" ] || die "--skip-gates needs $AAPK, made by tools/android/package_android.sh (signed with the release key)"
    else
        run_gates "$L"
    fi
    check_android_apk
    check_mac_zip
    fill_notes
    local cmd=(gh release create "$TAG" --target "$(git rev-parse HEAD)" --title "$TITLE" --notes-file "$NOTES")
    if [ "$PUBLISH" = 1 ]; then cmd+=(--latest); else cmd+=(--draft); fi
    cmd+=("$WZIP" "$MZIP")
    [ "$ANDROID" = 0 ] || cmd+=("$AAPK")
    if [ "$DRY" = 1 ]; then
        echo "dry run: this would be run, and is not:"
        printf ' %q' "${cmd[@]}"; echo
        exit 0
    fi
    echo "creating $TAG ($([ "$PUBLISH" = 1 ] && echo published || echo draft))"
    "${cmd[@]}"
    verify_release
}

# sourced (to try a function on its own) or run
if [ "${BASH_SOURCE[0]}" = "$0" ]; then main "$@"; fi
