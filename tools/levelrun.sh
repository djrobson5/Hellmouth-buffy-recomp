#!/bin/bash
# One headless run of the game: boot, Extras > Level Select (HELLMOUTH_ALL_LEVELS lists every level), start a level, play a
# pad path from a plan file, capture frames with the reference renderer, then kill the game. For before/after pictures of a
# renderer change, and for anything that needs the same spot of a level reached again. macOS (sips makes the PNGs; without it
# the TGA files are kept).
#
#   tools/levelrun.sh [-n NAME] [-e EXE] [-t SECS] [-r RUNS] <level> <plan> [VAR=value ...]
#
#   <level>  a Level Select entry: a number (DOWN presses from the top, 0 = the top entry) or a name in
#            tools/levelrun/levels.tsv or RUNS/levels-learned.tsv (case-insensitive, a unique part of it is enough). The
#            picked name is checked against the log, and a number's pick is added to levels-learned.tsv. Entry 0 is
#            m00_spanishmission_1, the real top entry; entry 2 (m00_spanishmission_3) is a short opener that chains on to
#            m01_highschool_1 (see advance_to). Before 2026-12-13 the script pressed DOWN twice for entry 0 (macOS's
#            `seq 1 0` counts down), so "0" was really entry 2: a levels-learned.tsv from before that fix is stale (its
#            entry 0 is wrong; the other numbers were right) and is best deleted or ignored.
#   <plan>   a bash file sourced once the level runs, using the functions below; a bare name is looked up in
#            tools/levelrun/plans
#   VAR=value  extra environment for the game (REF=..., XBE_PERF=1, ...)
#   -n NAME  run folder RUNS/NAME (default: plan name + level); emptied first
#   -e EXE   the harness exe (default build/harness/Buffy, built with sdk/harness/build.sh -r . -g generated/game
#            -o build/harness -n Buffy); a build with its own capture hooks is just another EXE; a relative path is fine
#   -t SECS  time limit for the whole run (default 900)
#   -r RUNS  runs folder (default runs/levelrun)
# env: BUFFY_ISO (the disc image; default the "Buffy the Vampire Slayer (USA)" folder in the repo), FPS (default 60),
#      LEVELRUN_LOCK (a folder made as the lock that builds and runs on this machine share; default build/run.lock),
#      NOLOCK=1 when the caller already holds it (the lock is not re-entrant), LOCK_WAIT (seconds, default 3600),
#      MIN_FREE_GB (default 50: no run below that much free disk),
#      SETTINGS_TOML (a settings.toml copied into the run folder before the launch, where the harness reads it; without
#      it the game runs on its defaults),
#      VARS_SEED (a vars.cfg copied to the run folder's hdd/E/TDATA/45410012/vars.cfg before the launch; without it the
#      game writes its own, subtitles=false; do not seed one from build/app: its fpsLimit=0 lost Level Select DOWN presses),
#      SUBTITLES=1 (subtitles on: sets subtitles=true in that vars.cfg, the seed or, with none, a short file (fpsLimit=60,
#      subtitles=true) that the game fills out with its defaults; a file with no fpsLimit makes it 0 and loses DOWN presses).
#      A relative path in any of these (also -e, -r, BUFFY_ISO and the plan) is taken from the folder the script was
#      started in; the Level Select retry starts the script again from there.
#
# Plan functions (each checks the time limit and that the game is still running):
#   press BTN [frames=6] [secs=1.2]   one press through the run folder's cmd file (sdk/harness/pad_script.cpp's buttons);
#                                     waits until the game has read it, then secs
#   hold BTN frames                   held for that many frames; returns once they have passed (at FPS)
#   idle SECS                         sleep (bash's own wait is left alone)
#   waitlog TEXT [secs=60]            until a log line matches TEXT (grep pattern); fails the run on timeout
#   skip_talk [n=10]                  n A presses 2 s apart (the talk most levels open with)
#   advance_to MAP [secs=120]         A every 2 s until MAP begins, then waitlevel
#   waitlevel MAP [secs=240]          until MAP begins and draws (a level start opens a new log, and the game's process id
#                                     changes)
#   map                               the map playing now (the last "extras: level ... begins" line)
#   cap NAME [frames=2]               the harness's snap: frames/NAME_1.png, NAME_2.png (and more for frames > 2) and
#                                     NAME_draws.txt (the first frame's draws); a line in frames/manifest.txt
#   trigger FILE TEXT                 writes TEXT to the run folder's FILE (a hook build's own trigger); a plan can redefine cap
#   frame                             the latest frame number in the log (logged once a second, so approximate)
# Exit: 0 done, 1 the game died or a wait timed out, 2 the wrong level twice (a DOWN press can be lost: the first wrong pick
# is tried once more), 3 time limit, 4 usage, disk or lock. A number's pick is learned as it came, so a lost press can
# teach a wrong name: check a learned name fits its neighbours before moving it into tools/levelrun/levels.tsv.
# Two runs of one plan do not reach the same frames (2026-12-09: the first capture matched with a small camera and pose
# shift, later ones were in other rooms), so take before/after pictures in one run.
# Every process of EXE is killed on any exit (they hold the lock, so they are this run's), and the script checks none is left.

START=$PWD; ORIG=("$@"); SELF=$(cd "$(dirname "$0")" && pwd)/$(basename "$0")
REPO=$(cd "$(dirname "$0")/.." && pwd)
HERE=$REPO/tools/levelrun
usage() { sed -n '2,/^$/{/^$/!p;}' "$0"; exit 4; }
abspath() { echo "$(cd "$(dirname "$1")" && pwd)/$(basename "$1")"; }
NAME=""; EXE=$REPO/build/harness/Buffy; LIMIT=900; RUNS=$REPO/runs/levelrun
while getopts n:e:t:r: opt; do
    case $opt in n) NAME=$OPTARG ;; e) EXE=$OPTARG ;; t) LIMIT=$OPTARG ;; r) RUNS=$OPTARG ;; *) usage ;; esac
done
shift $((OPTIND - 1))
[ $# -ge 2 ] || usage
LEVEL=$1; PLAN=$2; PLANARG=$2; shift 2
GAME=${BUFFY_ISO:-$REPO/Buffy the Vampire Slayer (USA)/Buffy the Vampire Slayer (USA).iso}
FPS=${FPS:-60}
# paths are made absolute here: the game runs in the run folder, and the retry starts the script again
[ -f "$GAME" ] || { echo "no disc image $GAME (set BUFFY_ISO)"; exit 4; }
GAME=$(abspath "$GAME")
[ -f "$PLAN" ] || PLAN=$HERE/plans/$PLANARG
[ -f "$PLAN" ] || PLAN=$PLAN.sh
[ -f "$PLAN" ] || { echo "no plan $PLANARG"; exit 4; }
PLAN=$(abspath "$PLAN")
[ -x "$EXE" ] && [ -f "$EXE" ] || { echo "no exe $EXE"; exit 4; }
EXE=$(abspath "$EXE")
if [ -n "$SETTINGS_TOML" ]; then [ -f "$SETTINGS_TOML" ] || { echo "SETTINGS_TOML: no file $SETTINGS_TOML"; exit 4; }; SETTINGS_TOML=$(abspath "$SETTINGS_TOML"); fi
if [ -n "$VARS_SEED" ]; then [ -f "$VARS_SEED" ] || { echo "VARS_SEED: no file $VARS_SEED"; exit 4; }; VARS_SEED=$(abspath "$VARS_SEED"); fi
mkdir -p "$RUNS" || exit 4
RUNS=$(cd "$RUNS" && pwd)
LEARNED=$RUNS/levels-learned.tsv
levels() { cat "$HERE/levels.tsv" "$LEARNED" 2>/dev/null | grep -v '^#' | sort -un; }

# the level: a number of DOWN presses, or a name looked up in the lists
if [[ $LEVEL =~ ^[0-9]+$ ]]; then
    DOWNS=$LEVEL; WANT=$(levels | awk -v d="$DOWNS" '$1 == d { print $2; exit }')
else
    HITS=$(levels | awk -v w="$(echo "$LEVEL" | tr A-Z a-z)" 'index(tolower($2), w) { print }')
    [ "$(echo "$HITS" | grep -c .)" = 1 ] || { echo "level '$LEVEL' is not one known entry:"; levels; echo "(give the number of DOWN presses instead)"; exit 4; }
    DOWNS=$(echo "$HITS" | awk '{ print $1 }'); WANT=$(echo "$HITS" | awk '{ print $2 }')
fi
NAME=${NAME:-$(basename "$PLAN" .sh)_${WANT:-$DOWNS}}
R=$RUNS/$NAME

FREE=$(df -k "$RUNS" | awk 'NR == 2 { print int($4 / 1048576) }')
[ "${FREE:-0}" -ge "${MIN_FREE_GB:-50}" ] || { echo "only ${FREE} GB free on the runs disk (MIN_FREE_GB ${MIN_FREE_GB:-50}): clean up old runs first"; exit 4; }

LOCK=${LEVELRUN_LOCK:-$REPO/build/run.lock}
HAVE_LOCK=0
if [ -z "$NOLOCK" ]; then
    mkdir -p "$(dirname "$LOCK")"
    W0=$(date +%s)
    until mkdir "$LOCK" 2>/dev/null; do
        [ $(( $(date +%s) - W0 )) -eq 0 ] && echo "waiting for the lock $LOCK (another build or run)"
        [ $(( $(date +%s) - W0 )) -gt ${LOCK_WAIT:-3600} ] && { echo "lock still held after ${LOCK_WAIT:-3600} s: $LOCK"; exit 4; }
        sleep 5
    done
    HAVE_LOCK=1
fi

T0=$(date +%s)
mine() { pgrep -f "^$EXE( |\$)"; }
finish() {
    pkill -f "^$EXE( |\$)" 2>/dev/null; sleep 1; pkill -9 -f "^$EXE( |\$)" 2>/dev/null; sleep 0.5
    if [ -n "$(mine)" ]; then echo "WARNING: game processes still running: $(mine | tr '\n' ' ')"; else echo "game processes: none left"; fi
    [ $HAVE_LOCK = 1 ] && rmdir "$LOCK" 2>/dev/null
}
trap finish EXIT
trap 'exit 3' INT TERM HUP

log() { cat "$R"/logs/*.log 2>/dev/null; }
seen() { log | grep -q "$1"; }
alive() { [ -n "$(mine)" ] || { echo "game died ($(date +%T))"; tail -5 "$R/run.out"; exit 1; }; }
over() { [ $(( $(date +%s) - T0 )) -gt "$LIMIT" ] && { echo "time limit ${LIMIT} s"; exit 3; }; alive; }
frame() { log | grep -o "renderer: frame [0-9]*" | tail -1 | awk '{ print $3 }'; }
press() {
    local i
    over
    echo "$1 ${2:-6}" > "$R/cmd"
    for i in $(seq 1 100); do [ -f "$R/cmd" ] || break; sleep 0.05; done
    sleep "${3:-1.2}"
}
hold() {
    local i
    over
    echo "$1 $2" > "$R/cmd"
    for i in $(seq 1 100); do [ -f "$R/cmd" ] || break; sleep 0.05; done
    sleep "$(echo "scale=3; $2 / $FPS + 0.25" | bc)"
}
idle() { over; sleep "$1"; }
# (counts that can be 0 loop with while: macOS's `seq 1 0` counts down, so it would run twice)
waitlog() {
    local i=0
    while [ $i -lt "${2:-60}" ]; do i=$((i + 1)); seen "$1" && return 0; over; sleep 1; done
    echo "timeout waiting for: $1"; exit 1
}
skip_talk() { local i=0; while [ $i -lt "${1:-10}" ]; do i=$((i + 1)); press A 6 2; done; }
map() { log | grep -o "extras: level [^ ]* begins" | tail -1 | awk '{ print $3 }'; }
drawing() {   # the newest log (a level start opens a new one) has three frame lines
    local i
    for i in $(seq 1 120); do
        [ "$(grep -c "renderer: frame" "$(ls -t "$R"/logs/*.log | head -1)")" -ge 3 ] && return 0
        over; sleep 1
    done
    echo "the level never drew"; exit 1
}
waitlevel() {
    local i=0
    while [ $i -lt "${2:-240}" ]; do i=$((i + 1)); [ "$(map)" = "$(echo "$1" | tr A-Z a-z)" ] && break; over; sleep 1; done
    [ "$(map)" = "$(echo "$1" | tr A-Z a-z)" ] || { echo "timeout waiting for $1 (playing $(map))"; exit 1; }
    drawing; echo "map $(map) at frame $(frame) ($(date +%T))"; echo "map $(map)" >> "$R/run.txt"
}
advance_to() {
    local want=$(echo "$1" | tr A-Z a-z) i=0
    while [ $i -lt $(( ${2:-120} / 2 )) ]; do i=$((i + 1)); [ "$(map)" = "$want" ] && break; press A 6 2; done
    waitlevel "$1" 60
}
trigger() { over; echo "$2" > "$R/$1"; }
cap() {
    local name=$1 n=${2:-2} k=0 i j
    while [ $k -lt "$n" ]; do
        over
        rm -f "$R"/snap_1.tga "$R"/snap_2.tga "$R"/snap_draws.txt
        local f=$(frame)
        touch "$R/snap"
        for i in $(seq 1 600); do [ -f "$R/snap" ] || break; [ $i = 600 ] && { echo "cap $name: no snapshot in 60 s"; exit 1; }; sleep 0.1; alive; done
        for j in 1 2; do
            [ $((k + j)) -le "$n" ] || continue
            [ -f "$R/snap_$j.tga" ] || { echo "cap $name: snap_$j.tga missing"; exit 1; }
            if command -v sips > /dev/null; then sips -s format png "$R/snap_$j.tga" --out "$R/frames/${name}_$((k + j)).png" > /dev/null 2>&1
            else mv "$R/snap_$j.tga" "$R/frames/${name}_$((k + j)).tga"; fi
        done
        [ $k = 0 ] && mv "$R/snap_draws.txt" "$R/frames/${name}_draws.txt" 2>/dev/null
        rm -f "$R"/snap_1.tga "$R"/snap_2.tga
        printf '%s\t%s\t%s\t%s\t%s\n' "$name" $((k + 1)) "${f:-?}" "$(date +%T)" "$(map)" >> "$R/frames/manifest.txt"
        k=$((k + 2))
    done
    echo "cap $name: $n frame(s) near frame ${f:-?} ($(date +%T))"
}

rm -rf "$R"; mkdir -p "$R/frames"
cd "$R" || exit 4
[ -n "$SETTINGS_TOML" ] && cp "$SETTINGS_TOML" settings.toml
VARS=hdd/E/TDATA/45410012/vars.cfg                 # the game's own file is "key=value" lines ended with LF CR
if [ -n "$VARS_SEED" ] || [ -n "$SUBTITLES" ]; then
    mkdir -p "$(dirname "$VARS")"
    if [ -n "$VARS_SEED" ]; then cp "$VARS_SEED" "$VARS"; else : > "$VARS"; fi
    if [ "$SUBTITLES" = 1 ]; then
        if grep -aq 'subtitles=' "$VARS"; then LC_ALL=C sed -i.bak 's/subtitles=[a-z]*/subtitles=true/' "$VARS" && rm -f "$VARS.bak"
        else printf 'fpsLimit=60\n\rsubtitles=true\n\r' >> "$VARS"; fi
    fi
fi
printf 'name\tpart\tframe~\ttime\tmap\n' > frames/manifest.txt
{ echo "level $LEVEL (downs $DOWNS${WANT:+, expect $WANT}), plan $PLAN, exe $EXE, FPS $FPS, env: $*"
  echo "SETTINGS_TOML=${SETTINGS_TOML:-} VARS_SEED=${VARS_SEED:-} SUBTITLES=${SUBTITLES:-}"; date; } > run.txt
echo "run folder $R"
env HELLMOUTH_ALL_LEVELS=1 FPS="$FPS" "$@" "$EXE" "$GAME" > run.out 2>&1 &
GPID=$!
sleep 1
echo "game pid $GPID" >> run.txt

# front end: START skips the movies until the title (menu 10) is up
for i in $(seq 1 60); do
    seen "extras: menu 10" && break
    press START 6 1.5
done
seen "extras: menu 10" || { echo "title menu never came up"; exit 1; }
sleep 1.5
press START 6 3                                    # title -> main menu
press DOWN 6 2; press DOWN 6 2; press A 6 3        # Extras
waitlog "extras: the Extras menu has Level Select" 20
press DOWN 6 2; press DOWN 6 2                     # the Level Select button
for t in 1 2 3; do                                 # the A press can be missed under the reference renderer
    press A 6 4
    seen "Level Select lists every level" && break
done
waitlog "Level Select lists every level" 8
sleep 1.5                                          # the list takes the focus; a DOWN sent at once can be lost
n=0; while [ $n -lt "$DOWNS" ]; do n=$((n + 1)); press DOWN 4 0.8; done
press A 6 4; press A 6 4; press A 6 3              # pick, Normal, start
waitlog "Level Select picked" 20
GOT=$(log | grep -h "Level Select picked" | head -1 | sed 's/.*Level Select picked \([^ ,]*\).*/\1/')
echo "picked $GOT ($(date +%T))"
if [ -n "$WANT" ] && [ "$(echo "$GOT" | tr A-Z a-z)" != "$(echo "$WANT" | tr A-Z a-z)" ]; then
    echo "wrong level: wanted $WANT (a DOWN press was lost)"
    [ -n "$LEVELRUN_RETRY" ] && exit 2
    trap - EXIT; finish; echo "trying once more"
    cd "$START" || exit 4                           # the arguments may be relative to where the script was started
    exec env LEVELRUN_RETRY=1 "$SELF" "${ORIG[@]}"
fi
if [ -z "$WANT" ] && [ -n "$GOT" ]; then printf '%s\t%s\n' "$DOWNS" "$GOT" >> "$LEARNED"; echo "learned: $DOWNS = $GOT ($LEARNED)"; fi

# the picked level runs: its start line, then three frame lines in the newest log
waitlevel "$GOT"
source "$PLAN"
echo "plan done at frame $(frame) in $(map) ($(date +%T)); game pids now: $(mine | tr '\n' ' ')(launched $GPID); frames in $R/frames"
