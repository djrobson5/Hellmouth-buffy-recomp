#!/bin/bash
# make_release_key.sh: makes the key that signs the Android release, once. YOU run it, on your own Mac, in a terminal (nothing else makes or reads it):
#   bash tools/android/make_release_key.sh
# It makes a keystore (PKCS #12, one RSA 4096 key, valid for about 100 years) OUTSIDE every repository, in ~/.android-release-keys/hellmouth-release.p12,
# with a random password that goes in your macOS login Keychain as a generic password (service hellmouth-android-release, account hellmouth) and is
# never printed or written anywhere else, and is never on a command line: it reaches `security` on its standard input (security -i) and keytool by
# environment. tools/android/package_android.sh reads the password from the Keychain when it signs a release (macOS may ask once whether it may;
# "Always Allow" is fine), and gives it to apksigner and keytool by environment, never on a command line.
# It prints only where the keystore is, and a reminder to back it up and to pin the certificate. It refuses if the keystore or the Keychain item is
# already there: it never replaces a key (an app signed by another key can't be updated, only uninstalled, which deletes the player's saves). It also
# refuses a keystore inside a git work tree (a key in a repository gets committed), or one whose folder is the home folder or the root; the folder is made
# if it is not there (mode 700) and left as it is if it is. If it is interrupted, or keytool fails, after the Keychain item is made and before the keystore
# is whole, the item goes again, so that nothing is left half made.
# After it, ONCE: bash tools/android/package_android.sh --print-release-cert > tools/android/release-cert.sha256   and commit that file. That fingerprint
# (public) is what a release and its audit require of the signer.
# env: HELLMOUTH_ANDROID_KEYSTORE   another keystore path, absolute (package_android.sh reads the same variable)
#      HELLMOUTH_ANDROID_KEY_SERVICE   another Keychain service name, of letters, digits, . _ - only (same)
# The same defaults are in tools/android/package_android.sh.
set -euo pipefail
KEYSTORE=${HELLMOUTH_ANDROID_KEYSTORE:-$HOME/.android-release-keys/hellmouth-release.p12}
SERVICE=${HELLMOUTH_ANDROID_KEY_SERVICE:-hellmouth-android-release}
ALIAS=hellmouth
die() { echo "make_release_key: $*" >&2; exit 1; }

# ---- what is asked is checked first, and the Keychain is not touched or asked until it all holds ---------------------------------------------
case $KEYSTORE in /*) ;; *) die "the keystore path must be absolute (HELLMOUTH_ANDROID_KEYSTORE=$KEYSTORE)" ;; esac
[[ $SERVICE =~ ^[A-Za-z0-9._-]+$ ]] || die "the Keychain service name may hold only letters, digits, . _ - (HELLMOUTH_ANDROID_KEY_SERVICE=$SERVICE)"
KEYTOOL=$(command -v keytool || true)
[ -n "$KEYTOOL" ] || KEYTOOL="/Applications/Android Studio.app/Contents/jbr/Contents/Home/bin/keytool"
[ -x "$KEYTOOL" ] || die "no keytool: install Android Studio (its JDK has one) or put a JDK's bin in PATH"
command -v openssl > /dev/null || die "openssl is needed"
command -v git > /dev/null || die "git is needed (to see that the keystore is not in a repository)"

[ ! -e "$KEYSTORE" ] || die "$KEYSTORE is already there: not touching it"
DIR=$(dirname "$KEYSTORE")
# the nearest folder that exists: the keystore's own, or the first above it that is there
EXISTING=$DIR
while [ ! -d "$EXISTING" ]; do EXISTING=$(dirname "$EXISTING"); done
REAL=$(cd -P "$EXISTING" && pwd -P)
if git -C "$REAL" rev-parse --is-inside-work-tree > /dev/null 2>&1; then
    die "$DIR is inside a git work tree ($(git -C "$REAL" rev-parse --show-toplevel)): a key there would be committed. Use a folder outside every repository (HELLMOUTH_ANDROID_KEYSTORE=)"
fi
HOME_REAL=$(cd -P "$HOME" && pwd -P)
if [ -d "$DIR" ]; then
    case $REAL in /|"$HOME_REAL") die "the keystore's folder is $REAL: use a folder of its own (the default is ~/.android-release-keys)" ;; esac
fi

if security find-generic-password -s "$SERVICE" -a "$ALIAS" > /dev/null 2>&1; then
    die "the Keychain already has an item for service $SERVICE: not touching it"
fi

# ---- the folder, the password, the Keychain item, the keystore --------------------------------------------------------------------------------
umask 077
if [ ! -d "$DIR" ]; then   # made here, so it is ours to give a mode; a folder that was there is left as it is
    mkdir -p "$DIR"
    chmod 700 "$DIR"
fi
PASSWORD=$(openssl rand -base64 48 | tr -dc 'A-Za-z0-9' | cut -c1-32)
[ ${#PASSWORD} = 32 ] || die "could not make a password"

ITEM_MADE=0 DONE=0
cleanup() {
    local rc=$?
    if [ "$ITEM_MADE" = 1 ] && [ "$DONE" != 1 ]; then
        security delete-generic-password -s "$SERVICE" -a "$ALIAS" > /dev/null 2>&1 || true
        rm -f "$KEYSTORE"   # (there was none when this started)
        echo "make_release_key: stopped before the key was whole: the Keychain item is deleted again and no keystore is left" >&2
    fi
    exit $rc
}
trap cleanup EXIT
trap 'exit 130' INT
trap 'exit 143' TERM
trap 'exit 129' HUP

# The password goes to `security` on its standard input (security -i reads commands from it), so it is on no command line (ps shows those). printf is a
# builtin: it makes no process, and so no argv. The password is letters and digits and the service name was checked above, so the double quotes are all
# the quoting there is to do. The item is looked for afterwards (without -w): security -i's own exit status says little about the command it ran.
ITEM_MADE=1   # from here on, an interruption deletes the item
printf 'add-generic-password -s "%s" -a "%s" -l "Hellmouth Android release key" -w "%s"\n' "$SERVICE" "$ALIAS" "$PASSWORD" |
    security -i > /dev/null 2>&1 || true
security find-generic-password -s "$SERVICE" -a "$ALIAS" > /dev/null 2>&1 || die "the Keychain would not take the password: nothing was made"

HELLMOUTH_KEY_PASSWORD=$PASSWORD "$KEYTOOL" -genkeypair -keystore "$KEYSTORE" -storetype PKCS12 -alias "$ALIAS" -keyalg RSA -keysize 4096 \
    -validity 36500 -dname "CN=Hellmouth, O=org.xboxsdk" -storepass:env HELLMOUTH_KEY_PASSWORD -keypass:env HELLMOUTH_KEY_PASSWORD > /dev/null 2>&1 ||
    die "keytool failed: nothing was made"
PASSWORD=
chmod 600 "$KEYSTORE"
DONE=1
echo "The release keystore is $KEYSTORE"
echo "Its password is in your login Keychain (service $SERVICE)."
echo "BACK IT UP NOW: copy the keystore file somewhere safe and off this Mac, and keep the password (Keychain Access > $SERVICE) with it. If either is lost,"
echo "no later release can be installed over an earlier one: the player would have to uninstall, which deletes the game's saves."
echo "THEN, ONCE, pin its certificate in the repository (a public fingerprint) and commit the file:"
echo "  bash tools/android/package_android.sh --print-release-cert > tools/android/release-cert.sha256"
