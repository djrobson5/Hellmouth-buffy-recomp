#!/usr/bin/env python3
"""What the survey's split.py (T119) makes of each dumped vertex program, as plain text for tools/checks/split_check to compare with.

  python3 -I tools/checks/split_expect.py <folder holding split.py and vsdec.py> <fixtures folder> <output folder>

For each <fixtures>/*.json it writes <output>/<name>.expect: the program's words and the v registers (so the check can feed the C++
analysis and VertexProgramHlsl the same program), then one line for each fact of the split. Nothing of the game goes into the
repository: the fixtures stay where they are and the output goes under build/. Standard library only.
"""
import json
import os
import sys

sys.dont_write_bytecode = True

# this game's light constants (the two ranges of src/common/game_info.cpp) and the limit on the cut, as tools/checks/split_check.cpp gives them
LIGHT = [(170, 181), (105, 112)]
MAX_FLOAT4 = 4
OUTPUTS = ('oPos', 'oD1', 'oFog', 'oPts', 'oB0', 'oB1', 'oT0', 'oT1', 'oT2', 'oT3')
LANES = 'xyzw'


def facts(split, words, regs):
    res = split.analyse(words, regs)
    g, pix, vert, cut = res['g'], res['pix'], res['vert'], res['cut']
    out = []
    reg = split.regname
    for k, reads in cut.items():
        for (r, lane) in reads:
            assert lane == k[2], 'cut read lane differs from the defining lane'
            out.append('cut %s.%s i%d.%s' % (reg(r), LANES[lane], k[0], k[1]))
    halves = {}
    for k in pix:
        halves.setdefault((k[0], k[1]), set()).add(k[2])
    for (n, h), lanes in halves.items():
        out.append('pix i%d.%s %s' % (n, h, ''.join(LANES[i] for i in sorted(lanes))))
    for o in OUTPUTS:
        for n, h in {(k[0], k[1]) for k in g.slice(o) & pix}:
            out.append('feed %s i%d.%s' % (o, n, h))
    for rl, (later, last) in res['cut_overwritten'].items():
        out.append('overwritten %s.%s i%d i%d' % (reg(rl[0]), LANES[rl[1]], min(later), last))
    # cut values that registers cannot carry as they are: two values in one register lane, or a pixel write before the last cut read
    byrl = {}
    for k, reads in cut.items():
        for rl in reads:
            byrl.setdefault(rl, set()).add(g.value_id(k))
    conflicts = {rl for rl, vs in byrl.items() if len(vs) > 1}
    for rl in byrl:
        if rl[0] == 'oD0':
            continue
        writes = [x[0] for x in g.defs_of.get(rl, []) if x in pix]
        reads = [r[0] for r in pix for d in g.nodes[r]['deps'] if d[0] == 'N' and d[2] == rl and d[1] in vert]
        if writes and min(writes) < max(reads):
            conflicts.add(('late', rl))
    out.append('conflicts %d' % len(conflicts))
    out.append('cutvalues %d' % res['cut_lanes'])
    out.append('float4 %d' % res['interpolants'])
    out.append('vertexhalves %d' % res['vert_halves'])
    out.append('instructions %d' % len(g.ins))
    # does it qualify, by the same rules
    ob = bool(g.out_writes.get('oB0') or g.out_writes.get('oB1'))
    light = any(d[0] == 'C' and any(a <= d[1] <= b for a, b in LIGHT) for k in pix for d in g.nodes[k]['deps'])
    has_od0 = any(g.final.get(('oD0', lane)) is not None for lane in range(4))
    bad = bool(res['pix_bad'])
    ok = has_od0 and not ob and not bad and light and res['interpolants'] <= MAX_FLOAT4
    out.append('qualifies %d' % ok)
    return out


def main():
    if len(sys.argv) != 4:
        print(__doc__)
        return 2
    here, fixtures, dest = sys.argv[1:]
    sys.path.insert(0, here)
    import split  # noqa: E402 (the survey's)
    os.makedirs(dest, exist_ok=True)
    n = 0
    for fn in sorted(os.listdir(fixtures)):
        if not fn.endswith('.json'):
            continue
        fx = json.load(open(os.path.join(fixtures, fn)))
        lines = ['words ' + ' '.join(str(w) for w in fx['words']), 'regs %d' % fx['regs']] + sorted(facts(split, fx['words'], fx['regs']))
        with open(os.path.join(dest, fn[:-5] + '.expect'), 'w') as f:
            f.write('\n'.join(lines) + '\n')
        n += 1
    print('%d fixtures read' % n)
    return 0 if n else 1


if __name__ == '__main__':
    sys.exit(main())
