#!/bin/bash
# The split of a vertex program into a per vertex part and a per pixel part (sdk/runtime/gpu/split.cpp), without a window, a GPU or the game:
# tools/split_check.cpp built here (clang++, with the address and undefined behaviour sanitizers) and run over made up programs
# (tools/split_cases.h) and random microcode. Also, that sharing the microcode decoding (sdk/runtime/gpu/vp_decode.h) changed nothing
# VertexProgramHlsl writes: tools/hlsl_dump.cpp built against shaders.cpp as it was before (git show of $SPLIT_BASE) and as it is, and the
# two files of HLSL compared byte for byte, over the made up programs, the game's own (below) and 4000 random ones.
# Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/check_split.sh
# With SPLIT_FIXTURES=<folder of the survey's fixtures (*.json: microcode words and v registers)>, also each of the game's own programs
# against the survey's split.py (SPLIT_PY_DIR, default the folder above the fixtures: split.py and vsdec.py): the same cut, pixel halves
# and lanes, and halves another output needs. The fixtures stay where they are; what is made from them goes under build/split. Without
# it one SKIP line says so. SPLIT_BASE is the commit the HLSL is compared with: the one before the decoding was shared; once the change is
# committed HEAD is the new code, so a later check is against that commit only.
cd "$(dirname "$0")/.." || exit 1
REPO=$PWD
SPLIT_BASE=${SPLIT_BASE:-f4c2a5b919fe28e142e6ebe2ac996958701df5cf}
O="$REPO/build/split"
rm -rf "$O"; mkdir -p "$O/old/gpu" || { echo "FAIL  cannot make $O"; exit 1; }
rc=0
EXP=
if [ -n "${SPLIT_FIXTURES:-}" ]; then
    PYDIR=${SPLIT_PY_DIR:-$SPLIT_FIXTURES/..}
    if [ ! -f "$PYDIR/split.py" ] || [ ! -d "$SPLIT_FIXTURES" ]; then
        echo "FAIL  SPLIT_FIXTURES is set, but $PYDIR/split.py or $SPLIT_FIXTURES is not there"; exit 1
    fi
    if python3 -I tools/split_expect.py "$PYDIR" "$SPLIT_FIXTURES" "$O/expect" > "$O/expect.log" 2>&1; then
        EXP="$O/expect"; echo "PASS  split.py read $(cat "$O/expect.log")"
    else
        echo "FAIL  split.py could not read the fixtures"; sed 's/^/      /' "$O/expect.log"; exit 1
    fi
fi
clang++ -std=c++20 -O1 -g -Wall -Wextra -fsanitize=address,undefined -I"$REPO/sdk/runtime" -I"$REPO/tools" "$REPO/tools/split_check.cpp" \
    "$REPO/sdk/runtime/gpu/split.cpp" -o "$O/split_check" || { echo "FAIL  split_check does not compile"; exit 1; }
"$O/split_check" $EXP || rc=1

# the HLSL, before and after
if ! git cat-file -e "$SPLIT_BASE^{commit}" 2> /dev/null; then
    echo "SKIP  HLSL comparison: commit $SPLIT_BASE is not in this repository"
else
    git show "$SPLIT_BASE:sdk/runtime/gpu/shaders.cpp" > "$O/old/gpu/shaders.cpp" || { echo "FAIL  git show of shaders.cpp at $SPLIT_BASE"; exit 1; }
    clang++ -std=c++20 -O1 -I"$REPO/sdk/runtime" -I"$REPO/tools" "$REPO/tools/hlsl_dump.cpp" "$O/old/gpu/shaders.cpp" -o "$O/hlsl_dump_old" \
        || { echo "FAIL  hlsl_dump does not compile against the old shaders.cpp"; exit 1; }
    clang++ -std=c++20 -O1 -I"$REPO/sdk/runtime" -I"$REPO/tools" "$REPO/tools/hlsl_dump.cpp" "$REPO/sdk/runtime/gpu/shaders.cpp" -o "$O/hlsl_dump_new" \
        || { echo "FAIL  hlsl_dump does not compile against shaders.cpp"; exit 1; }
    "$O/hlsl_dump_old" "$O/hlsl_old.txt" $EXP > "$O/dump_old.log" 2>&1 && "$O/hlsl_dump_new" "$O/hlsl_new.txt" $EXP > "$O/dump_new.log" 2>&1 \
        || { echo "FAIL  hlsl_dump failed"; cat "$O/dump_old.log" "$O/dump_new.log"; exit 1; }
    n=$(grep -c '^== ' "$O/hlsl_new.txt")
    if cmp -s "$O/hlsl_old.txt" "$O/hlsl_new.txt"; then
        echo "PASS  VertexProgramHlsl unchanged: $n programs ($(grep -c '^== case' "$O/hlsl_new.txt") made up, $(grep -c '^== fixture' "$O/hlsl_new.txt") of the game's, $(grep -c '^== random' "$O/hlsl_new.txt") random), $(wc -c < "$O/hlsl_new.txt" | tr -d ' ') bytes the same as at ${SPLIT_BASE:0:7}"
    else
        echo "FAIL  VertexProgramHlsl changed: first difference at $(cmp "$O/hlsl_old.txt" "$O/hlsl_new.txt" | sed 's/.*differ: //')"; rc=1
    fi
fi
exit $rc
