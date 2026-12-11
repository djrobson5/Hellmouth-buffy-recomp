#!/bin/bash
# The Vulkan renderer's reuse (runtime/gpu/vk_reuse.h), without a window or a GPU: tools/checks/vk_reuse_check.cpp built here (clang++, no libraries)
# runs the decisions over made up draws and events, and a model of the draw built on the same classes over random sequences; and a look through
# runtime/gpu/vk.cpp that every function that records a Vulkan command other than a draw's own says so (Recorded()), because the reuse trusts that
# nothing is recorded between two draws without it: a new function that records a command and forgets would let a draw repeat with stale bindings.
# Prints PASS or FAIL for each check; exits 1 on a FAIL.
#   tools/checks/check_vk_reuse.sh
# Compiles gpu/state.h with no game: GREENLIGHT_STATE_XDK=<build> (default 4432) picks the XDK whose render state numbers it takes.
source "$(dirname "$0")/common.sh"
check_begin vkreuse
clang++ -std=c++20 -O2 -g -Wall -Wextra $XDKFLAG -I"$RT" "$HERE/vk_reuse_check.cpp" -o "$O/vk_reuse_check" || { echo "FAIL  vk_reuse_check does not compile"; exit 1; }
"$O/vk_reuse_check"
rc=$?
python3 -I - "$RT/gpu/vk.cpp" <<'PY' || rc=1
import re, sys
src = open(sys.argv[1]).read().split('\n')
# a function of the backend: its first line at column 0 names VkBackend::Name(, its body runs to the next line that is a bare }
funcs, i = [], 0
while i < len(src):
    m = re.match(r'^[^\s/][^\n]*\bVkBackend::(\w+)\(', src[i])
    if m and not src[i].rstrip().endswith('{}') and not src[i].rstrip().endswith(';'):
        j = i
        while j < len(src) and src[j] != '}':
            j += 1
        funcs.append((m.group(1), i + 1, '\n'.join(src[i:j + 1])))
        i = j
    i += 1
# the draw's own commands (binds, state, vertices, the draw call) are tracked by Draw and RepeatDraw themselves; Cmd begins a buffer
# (Recorded there, with rec_); the rest that record anything must call Recorded()
own = {'Draw', 'RepeatDraw'}
bad = []
for name, line, body in funcs:
    if name in own:
        continue
    code = '\n'.join(l.split('//')[0] for l in body.split('\n'))
    if re.search(r'\bvkCmd\w*\(', code) and 'Recorded()' not in code:
        bad.append('%s (vk.cpp:%d)' % (name, line))
names = {f[0] for f in funcs}
print('%s  every function of vk.cpp that records a Vulkan command calls Recorded() (%d functions looked at)' % ('FAIL' if bad else 'PASS', len(funcs)))
for b in bad:
    print('      records a command and does not call Recorded(): ' + b)
cmd = [f for f in funcs if f[0] == 'Cmd']
ok = len(cmd) == 1 and 'rec_++' in cmd[0][2] and 'set_cache.Clear()' in cmd[0][2] and 'Recorded()' in cmd[0][2]
print('%s  Cmd() counts the new command buffer, clears the frame\'s sets and calls Recorded()' % ('PASS' if ok else 'FAIL'))
draw = [f for f in funcs if f[0] == 'Draw']
d = draw[0][2] if draw else ''
ok = 'rep_.Forget()' in d and 'rep_.Remember(now)' in d and d.index('rep_.Forget()') < d.index('rep_.Remember(now)')
print('%s  Draw() forgets the draw before when it goes the whole way, and remembers itself at its end' % ('PASS' if ok else 'FAIL'))
# a draw that stops short (nothing to assemble, no target) must be noticed by the next before any early return
ok2 = 'if (!draw_done_) rep_.Forget();' in d and d.index('if (!draw_done_) rep_.Forget();') < d.index('Assemble(') and d.count('draw_done_ = ') >= 3
print('%s  Draw() tells the next draw when it stopped short, before it assembles anything' % ('PASS' if ok2 else 'FAIL'))
# the command buffer is begun before the repeat check and the constants and sets are looked up (a ring flush inside the draw ends it)
ok3 = d.index('if (!Cmd()) return;') < d.index('rep_.Check(')
print('%s  Draw() begins the command buffer before it looks at what was kept of the last one' % ('PASS' if ok3 else 'FAIL'))
# texture uploads may flush the ring (a Submit that ends the buffer and resets the pool), so the textures are bound before the
# constants' ring places and the set are taken: a flush after them would leave the draw pointing into the old ring
first = lambda s: d.index(s) if s in d else -1
bt, vc, dc, sc = first('BindTexture('), first('vsc_cache_.Resolve('), first('dc_cache_.Resolve('), first('set_cache')
ok4 = bt >= 0 and vc > bt and dc > bt and (sc < 0 or sc > bt)
print('%s  Draw() binds the textures (which may flush the ring) before it takes the constants\' places and the set' % ('PASS' if ok4 else 'FAIL'))
sys.exit(1 if bad or not ok or not ok2 or not ok3 or not ok4 else 0)
PY
exit $rc
