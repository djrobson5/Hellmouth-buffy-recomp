#!/bin/bash
# The settings this game declares, as a launcher sees them: the program's --describe-settings output (every setting the host acts on for this game
# and the game's own, with type, default, range, label and page; it comes from src/common/game_info.cpp's GameInfo and the SDK's settings list)
# against tools/describe-settings.json, the list as it was when it was last meant to change. The SDK's checks of the menu and the settings list run
# over a made up game, so this is what holds Hellmouth's real GameInfo to its settings: a feature added or dropped, a default changed, a setting
# renamed, relabelled or moved to another page changes the list and fails here, naming the setting.
# Prints PASS or FAIL for each check; exits 1 on a FAIL. The Mac host's list (the Windows build offers a few settings the Mac host does not).
#   tools/check_describe_settings.sh <the built program, e.g. build/app/Buffy> [--update]
# --update writes the program's list to tools/describe-settings.json (after a change meant to alter the settings; say so in the commit).
cd "$(dirname "$0")/.." || exit 1
EXE=${1:-}
[ -x "$EXE" ] || { echo "FAIL  no program given or built ($EXE): tools/check_describe_settings.sh build/app/Buffy"; exit 1; }
STORED=tools/describe-settings.json
D=$(mktemp -d "${TMPDIR:-/tmp}/describe-settings.XXXXXX") || exit 1
trap 'rm -rf "$D"' EXIT
mkdir "$D/data"
if "$EXE" --describe-settings --data "$D/data" > "$D/out.json" 2> "$D/err.txt"; then
    echo "PASS  --describe-settings ends with status 0"
else
    echo "FAIL  --describe-settings ended with status $?"; sed 's/^/      /' "$D/err.txt"; exit 1
fi
if [ -z "$(ls -A "$D/data")" ]; then echo "PASS  and writes nothing to the data folder"; else echo "FAIL  it wrote to the data folder: $(ls "$D/data")"; exit 1; fi
if [ "${2:-}" = --update ]; then
    cp "$D/out.json" "$STORED" && echo "PASS  wrote $STORED"
    exit 0
fi
[ -f "$STORED" ] || { echo "FAIL  $STORED is missing (tools/check_describe_settings.sh $EXE --update)"; exit 1; }
python3 -I - "$STORED" "$D/out.json" <<'PY'
import json, sys
want = json.load(open(sys.argv[1]))["settings"]
got = json.load(open(sys.argv[2]))["settings"]
key = lambda s: s["section"] + "." + s["key"]
w = {key(s): s for s in want}
g = {key(s): s for s in got}
bad = []
for k in w:
    if k not in g:
        bad.append("%s is gone" % k)
for k in g:
    if k not in w:
        bad.append("%s is new" % k)
for k in w:
    if k in g:
        for f in sorted(set(w[k]) | set(g[k])):
            if w[k].get(f) != g[k].get(f):
                bad.append("%s: %s was %r, is %r" % (k, f, w[k].get(f), g[k].get(f)))
if [key(s) for s in want if key(s) in g] != [key(s) for s in got if key(s) in w]:
    bad.append("the order of the settings changed")
print("FAIL  the settings are not the stored list (%d now, %d stored):" % (len(got), len(want)) if bad else
      "PASS  %d settings, the same as in the stored list (keys, types, defaults, ranges, choices, labels, help, pages)" % len(got))
for b in bad[:20]:
    print("      " + b[:300])
if len(bad) > 20:
    print("      ... and %d more" % (len(bad) - 20))
if bad:
    print("      if that is meant: tools/check_describe_settings.sh <program> --update")
sys.exit(1 if bad else 0)
PY
