#!/usr/bin/env python3
"""Lists the effects in an Xbox DirectSound effects image (dsstdfx.bin or a title's own) and the mix bins each reads and writes.

    dsp_fximage.py <image> [--state N] [--dump-code DIR] [--all-bins]

The layout was read from XDK 4432's CMcpxGPDspManager::DownloadEffectsImage and ParseEffectImageInfo (the offsets are the
EffectsImage_* keys in sdk/xdk/*/layout.toml, the same in every XDK version there):

    0x000  0x800 bytes of zeros
    0x800  six dwords: [0] 0, [1] P-memory dwords (Skip0), [2] file offset of the state area, [3] state + Y dwords (Skip1),
           [4] GP mailbox (the library writes 3 and waits for 0), [5] 0
    0x818  the effects' code, one run after another, DSP56300 words as little-endian dwords (top byte 0), ENCRYPTED
    +Skip0*4 (the state area) each effect's state words, then zeroed Y memory; plaintext
    0x818 + (Skip0 + Skip1) * 4: the descriptor
           dword  effect count N
           dword  total scratch size
           N * 32 bytes, per effect four (offset, size) pairs: code, state, Y, scratch
                  code and state offsets are file offsets; Y and scratch ones are DSP and system-memory offsets
           N * 8 bytes of per-effect keys, themselves encrypted

Code decryption (XAudiopUtility_Decode in cipher.obj, a stream cipher over a 64-bit LFSR): see decode() below. The key
table decrypts with the fixed generated key as IV; each effect's code decrypts in place with its table entry as IV.
The state area is not encrypted. Checked on XDK 4432 only.

State words (read from Buffy's image, so a finding, not a spec): [0] scratch offset, [1] scratch size, [2] Y offset, [3] Y size,
[4] flags (the library clears or sets bit 1 of the crosstalk effect's word at speaker setup), then, from [5], the effect's
mix bin buffer addresses: 0x1400 + 0x20 * n for an input read from bin n, 0xC00 + 0x20 * n for an output written to bin n.
The bin numbering is the library's own (0-5 the speakers FL FR C LFE BL BR, 6-9 crosstalk in, 10 the I3DL2 send); the
address bases were confirmed by running the crosstalk effect's code on test input. Which input an output is built from is
decided by the DSP code, not by this list (--dump-code writes it, decrypted, for a disassembler). Buffy's crosstalk effect
mixes only within the front pair and within the back pair, never front into back.

Stdlib only.
"""
import argparse
import struct
import sys
from pathlib import Path

HEADER = 0x800
CODE_START = 0x818
IN_BASE, OUT_BASE, STRIDE, NBINS = 0x1400, 0xC00, 0x20, 32
BIN_NAMES = {0: "FL", 1: "FR", 2: "C", 3: "LFE", 4: "BL", 5: "BR",
             6: "XTLK_FL", 7: "XTLK_FR", 8: "XTLK_BL", 9: "XTLK_BR", 10: "I3DL2"}
GEN_SEED = 0x7FA49BCA49DE12BA


class Lfsr:
    """The library's lfsr(): 64-bit state, shifts right, new top bit = bit0 ^ bit2 ^ bit3 ^ bit63. Every call steps once."""

    def __init__(self):
        self.s = 0

    def step(self, seed=0):
        if seed:
            self.s = seed
        s = self.s
        top = (s ^ (s >> 2) ^ (s >> 3) ^ (s >> 63)) & 1
        self.s = (s >> 1) | (top << 63)
        return self.s.to_bytes(8, "little")


def gen_key():
    """XAudiopUtility_GenerateKey: seed, then the 80th 8-byte output."""
    lf = Lfsr()
    lf.step(GEN_SEED)
    for _ in range(0x50):
        k = lf.step()
    return k


def decode(iv, data):
    """XAudiopUtility_Decode with flag 0: out[i] = K[i&7] ^ stream[i] ^ (in[i] - low8(iv[i&7] * K[i&7])), 8-bit signed multiply."""
    key = gen_key()
    lf = Lfsr()
    lf.step(int.from_bytes(key, "little"))
    s8 = lambda b: b - 256 if b > 127 else b
    out = bytearray()
    for i, c in enumerate(data):
        m = (s8(iv[i & 7]) * s8(key[i & 7])) & 0xFF
        out.append(key[i & 7] ^ lf.step()[0] ^ ((c - m) & 0xFF))
    return bytes(out)


def bin_name(n):
    return f"{n}" + (f" {BIN_NAMES[n]}" if n in BIN_NAMES else "")


def classify(w):
    """-> ('in'|'out', bin) for a word that is a mix bin buffer address, else None."""
    for kind, base in (("in", IN_BASE), ("out", OUT_BASE)):
        if base <= w < base + NBINS * STRIDE and (w - base) % STRIDE == 0:
            return kind, (w - base) // STRIDE
    return None


def parse(d):
    if len(d) < CODE_START:
        raise SystemExit("image shorter than its 0x818-byte header")
    u = lambda o: struct.unpack_from("<I", d, o)[0]
    skip0, state_off, skip1 = u(0x804), u(0x808), u(0x80C)
    desc = CODE_START + (skip0 + skip1) * 4
    if desc + 8 > len(d):
        raise SystemExit(f"descriptor at {desc:#x} is outside the {len(d):#x}-byte image: not an effects image?")
    n, scratch_total = u(desc), u(desc + 4)
    keys_at = desc + 8 + n * 32
    if n == 0 or n > 64 or keys_at + n * 8 > len(d):
        raise SystemExit(f"descriptor at {desc:#x} claims {n} effects and does not fit: not an effects image?")
    hdr = dict(skip0=skip0, state_off=state_off, skip1=skip1, desc=desc, count=n, scratch_total=scratch_total,
               words=[u(o) for o in range(HEADER, CODE_START, 4)])
    key_table = decode(gen_key(), d[keys_at:keys_at + n * 8])
    effects, code_at = [], CODE_START
    for i in range(n):
        o = desc + 8 + i * 32
        seg = [(u(o + k * 8), u(o + k * 8 + 4)) for k in range(4)]
        code = decode(key_table[i * 8:i * 8 + 8], d[code_at:code_at + seg[0][1]])
        so, ss = seg[1]
        state = [u(so + k) for k in range(0, ss - ss % 4, 4)] if so + ss <= len(d) else []
        effects.append(dict(index=i, seg=seg, code=code, code_at=code_at, state=state))
        code_at += seg[0][1]
    return hdr, key_table, effects


def routing(state, all_bins):
    """The leading run of bin addresses from state word 5 (or every bin-shaped word with all_bins)."""
    ins, outs = [], []
    for k in range(5, len(state)):
        c = classify(state[k])
        if c is None:
            if all_bins:
                continue
            break
        (ins if c[0] == "in" else outs).append((k, c[1]))
    return ins, outs


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("image")
    ap.add_argument("--state", type=int, metavar="N", help="also print effect N's state words")
    ap.add_argument("--dump-code", metavar="DIR", help="write each effect's decrypted code (dwords) to DIR/effectN.code")
    ap.add_argument("--all-bins", action="store_true", help="list every bin-shaped state word, not only the run from word 5")
    a = ap.parse_args()
    d = Path(a.image).read_bytes()
    hdr, key_table, effects = parse(d)
    print(f"{a.image}: {len(d)} bytes, {hdr['count']} effects, total scratch {hdr['scratch_total']:#x}")
    print(f"  header dwords {' '.join(f'{x:#x}' for x in hdr['words'])}  (P dwords {hdr['skip0']}, state+Y dwords {hdr['skip1']})")
    print(f"  descriptor at {hdr['desc']:#x}; key table {key_table.hex(' ')}")
    for e in effects:
        c, s, y, sc = e["seg"]
        code = e["code"]
        ok = sum(1 for k in range(3, len(code), 4) if code[k] == 0) * 4 / max(len(code), 1)
        print(f"effect {e['index']}: code {c[1]:#x} B @file {e['code_at']:#x} (decrypt sane {ok:.0%}), state {s[1]:#x} B @file {s[0]:#x}, "
              f"Y {y[1]:#x} B @{y[0]:#x}, scratch {sc[1]:#x} B @{sc[0]:#x}")
        st = e["state"]
        if len(st) >= 5:
            print(f"    state header: scratch {st[0]:#x}/{st[1]:#x} Y {st[2]:#x}/{st[3]:#x} flags {st[4]:#x}")
        ins, outs = routing(st, a.all_bins)
        print("    reads  bins: " + (", ".join(f"[{k}]={bin_name(b)}" for k, b in ins) or "none found"))
        print("    writes bins: " + (", ".join(f"[{k}]={bin_name(b)}" for k, b in outs) or "none found"))
        if a.dump_code:
            Path(a.dump_code).mkdir(parents=True, exist_ok=True)
            (Path(a.dump_code) / f"effect{e['index']}.code").write_bytes(code)
        if a.state == e["index"]:
            for k, w in enumerate(st):
                print(f"    state[{k}] = {w:#x}")


if __name__ == "__main__":
    sys.exit(main())
