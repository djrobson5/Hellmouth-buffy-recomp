#!/bin/bash
# The split of a vertex program into a per vertex part and a per pixel part (runtime/gpu/split.cpp), without a window, a GPU or the game:
# tools/checks/split_check.cpp built here (clang++, with the address and undefined behaviour sanitizers) and run over made up programs
# (tools/checks/split_cases.h) and random microcode. Also, that nothing changed in what VertexProgramHlsl (runtime/gpu/shaders.cpp) writes:
# tools/checks/hlsl_dump.cpp writes it for the made up programs and 4000 random ones, and the SHA-256 of that file is compared with the one
# stored in tools/checks/split_hlsl.sha256 (the output of Greenlight e799eb1, with `wpos` in the vertex program's VOut). A stored hash works
# in any checkout, a game's sdk/ folder too, where Greenlight's commits are not in the history.
# Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/checks/check_split.sh [--update]
# --update: a change that is meant to alter VertexProgramHlsl's output stores the new hash instead of comparing; say so in the commit.
# SPLIT_BASE=<commit>: also compare the output byte for byte with the one runtime/gpu/shaders.cpp of that commit writes (git show, in the
# repository around the SDK), which names the first difference where the hash can only say there is one.
# SPLIT_FIXTURES=<folder of the survey's fixtures (*.json: microcode words and v registers)> (SPLIT_PY_DIR, default the folder above it:
# split.py and vsdec.py): each of a game's own programs against the survey's split.py (the same cut, pixel halves and lanes, and halves
# another output needs), and, with SPLIT_BASE, the HLSL of those programs too. The fixtures stay where they are; what is made from them goes
# under the check's build folder. Without it split_check says it skipped them.
# GREENLIGHT_STATE_XDK=<build> (default 4432) picks the XDK whose render state numbers gpu/state.h takes; the HLSL is the same for both.
source "$(dirname "$0")/common.sh"
check_begin split
STORED="$HERE/split_hlsl.sha256"
UPDATE=0
case "${1:-}" in
    --update) UPDATE=1 ;;
    "") ;;
    *) echo "usage: check_split.sh [--update]"; exit 2 ;;
esac
sha256() { if command -v shasum > /dev/null; then shasum -a 256 "$1"; else sha256sum "$1"; fi | cut -d' ' -f1; }
rc=0
EXP=
if [ -n "${SPLIT_FIXTURES:-}" ]; then
    PYDIR=${SPLIT_PY_DIR:-$SPLIT_FIXTURES/..}
    if [ ! -f "$PYDIR/split.py" ] || [ ! -d "$SPLIT_FIXTURES" ]; then
        echo "FAIL  SPLIT_FIXTURES is set, but $PYDIR/split.py or $SPLIT_FIXTURES is not there"; exit 1
    fi
    if python3 -I "$HERE/split_expect.py" "$PYDIR" "$SPLIT_FIXTURES" "$O/expect" > "$O/expect.log" 2>&1; then
        EXP="$O/expect"; echo "PASS  split.py read $(cat "$O/expect.log")"
    else
        echo "FAIL  split.py could not read the fixtures"; sed 's/^/      /' "$O/expect.log"; exit 1
    fi
fi
clang++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined $XDKFLAG -I"$RT" -I"$HERE" "$HERE/split_check.cpp" \
    "$RT/gpu/split.cpp" -o "$O/split_check" || { echo "FAIL  split_check does not compile"; exit 1; }
"$O/split_check" $EXP || rc=1

# the HLSL VertexProgramHlsl writes, now
clang++ -std=c++20 -O1 $XDKFLAG -I"$RT" -I"$HERE" "$HERE/hlsl_dump.cpp" "$RT/gpu/shaders.cpp" -o "$O/hlsl_dump_new" ||
    { echo "FAIL  hlsl_dump does not compile against shaders.cpp"; exit 1; }
"$O/hlsl_dump_new" "$O/hlsl_new.txt" > "$O/dump_new.log" 2>&1 || { echo "FAIL  hlsl_dump failed"; cat "$O/dump_new.log"; exit 1; }
n=$(grep -c '^== ' "$O/hlsl_new.txt")
made=$(grep -c '^== case' "$O/hlsl_new.txt")
rand=$(grep -c '^== random' "$O/hlsl_new.txt")
bytes=$(wc -c < "$O/hlsl_new.txt" | tr -d ' ')
got=$(sha256 "$O/hlsl_new.txt")
if [ "$UPDATE" = 1 ]; then
    { grep '^#' "$STORED" | head -2; echo "# programs: $n, bytes: $bytes"; echo "$got"; } > "$STORED.new" && mv "$STORED.new" "$STORED"
    echo "PASS  stored VertexProgramHlsl's output: $n programs, $bytes bytes, sha256 ${got:0:12}"
else
    want=$(grep -v '^#' "$STORED" 2> /dev/null | head -1)
    if [ "$got" = "$want" ]; then
        echo "PASS  VertexProgramHlsl is what it was when tools/checks/split_hlsl.sha256 was made: $n programs ($made made up, $rand random), $bytes bytes, sha256 ${got:0:12}"
    else
        echo "FAIL  VertexProgramHlsl's output changed: sha256 ${got:0:12}, stored ${want:0:12} ($n programs, $bytes bytes); if that is meant, run tools/checks/check_split.sh --update, or SPLIT_BASE=<commit> to see where it differs"
        rc=1
    fi
fi

# the same, byte for byte, against a commit's shaders.cpp
if [ -n "${SPLIT_BASE:-}" ]; then
    PREFIX=$(git -C "$SDK" rev-parse --show-prefix 2> /dev/null)
    mkdir -p "$O/old/gpu"
    if ! git -C "$SDK" cat-file -e "$SPLIT_BASE^{commit}" 2> /dev/null; then
        echo "FAIL  SPLIT_BASE $SPLIT_BASE is not a commit of the repository around the SDK"; exit 1
    fi
    git -C "$SDK" show "$SPLIT_BASE:${PREFIX}runtime/gpu/shaders.cpp" > "$O/old/gpu/shaders.cpp" || { echo "FAIL  git show of shaders.cpp at $SPLIT_BASE"; exit 1; }
    clang++ -std=c++20 -O1 $XDKFLAG -I"$RT" -I"$HERE" "$HERE/hlsl_dump.cpp" "$O/old/gpu/shaders.cpp" -o "$O/hlsl_dump_old" ||
        { echo "FAIL  hlsl_dump does not compile against the old shaders.cpp"; exit 1; }
    clang++ -std=c++20 -O1 $XDKFLAG -I"$RT" -I"$HERE" "$HERE/hlsl_dump.cpp" "$RT/gpu/shaders.cpp" -o "$O/hlsl_dump_new" ||
        { echo "FAIL  hlsl_dump does not compile against shaders.cpp"; exit 1; }
    "$O/hlsl_dump_old" "$O/hlsl_old.txt" $EXP > "$O/dump_old.log" 2>&1 && "$O/hlsl_dump_new" "$O/hlsl_new.txt" $EXP > "$O/dump_new.log" 2>&1 ||
        { echo "FAIL  hlsl_dump failed"; cat "$O/dump_old.log" "$O/dump_new.log"; exit 1; }
    n=$(grep -c '^== ' "$O/hlsl_new.txt")
    if cmp -s "$O/hlsl_old.txt" "$O/hlsl_new.txt"; then
        echo "PASS  VertexProgramHlsl unchanged since ${SPLIT_BASE:0:7}: $n programs ($(grep -c '^== case' "$O/hlsl_new.txt") made up, $(grep -c '^== fixture' "$O/hlsl_new.txt") of the game's, $(grep -c '^== random' "$O/hlsl_new.txt") random), $(wc -c < "$O/hlsl_new.txt" | tr -d ' ') bytes the same"
    else
        echo "FAIL  VertexProgramHlsl changed since ${SPLIT_BASE:0:7}: first difference at $(cmp "$O/hlsl_old.txt" "$O/hlsl_new.txt" | sed 's/.*differ: //')"; rc=1
    fi
fi
exit $rc
