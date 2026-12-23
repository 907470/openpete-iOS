#!/usr/bin/env python3
"""Hand decode of terrain Tiledef entries from the raw record words, by the
game's own emit arithmetic, against the census build's decode.

Usage: handcheck.py <dump_dir> [--show LEVEL_SIG N]

The emit arithmetic (32-bit word adds, so a carry out of a UV halfword
reaches the CLUT or TPAGE halfword):
  Spyro 1 quadrant (r_environment.s 0x80027E98-0x80027ED8): TL = w0,
    TR = w1, BL = w0 + 0x1F00, BR = w0 + 0x1F1F; with o = (w1 >> 25) != 0
    and the D_8006D058 entry (e0, e1) at byte offset o: BL = w0 + (e1 & 0xFFFF),
    BR = w0 + (e1 >> 16), TL = w0 + (e0 & 0xFFFF), TR = w1 + sext(e0 >> 16).
  Spyro 1 LQ (0x8002709C-0x800270B0): TL = w0, TR = w1, BL = w0 + 0x1F00,
    BR = w0 + 0x1F1F.
  Spyro 2/3 quadrant (Spyro 3 environment.s 0x80024D10-0x80024D58): t2 =
    w1 - 0x1F00; TL = w0, TR = t2, BL = w0 + 0x1F00, BR = t2 + 0x1F00 (= w1);
    with o = (t2 >> 25) & 0x38 != 0 and the D_80065D08 entry: as Spyro 1 on
    (w0, t2).
  Spyro 2/3 LQ (layout: uv1 = w1 - 0x1F00, uv3 = w1): TL = w0, TR = w1 -
    0x1F00, BL = w0 + 0x1F00, BR = w1.
Reports every entry whose hand decode differs from the census decode, and
every carry into a CLUT or TPAGE halfword.
"""
import collections
import glob
import json
import os
import sys

M32 = 0xFFFFFFFF


def sext16(x):
    x &= 0xFFFF
    return x - 0x10000 if x & 0x8000 else x


def uv(w):
    return (w & 0xFF, (w >> 8) & 0xFF)


def decode(w0, w1, br_layout, ori_raw, mask, lq):
    carry = []
    if br_layout:
        t2 = (w1 - 0x1F00) & M32
        TL, TR, BL, BR = w0, t2, (w0 + 0x1F00) & M32, w1
        if lq:
            return [TL, TR, BL, BR], carry, 0
        o = (t2 >> 25) & mask
        base1 = t2
    else:
        TL, TR, BL, BR = w0, w1, (w0 + 0x1F00) & M32, (w0 + 0x1F1F) & M32
        if lq:
            return [TL, TR, BL, BR], carry, 0
        o = (w1 >> 25) & mask
        base1 = w1
    if o:
        e0 = ori_raw[o // 4]
        e1 = ori_raw[o // 4 + 1]
        BL = (w0 + (e1 & 0xFFFF)) & M32
        BR = (w0 + (e1 >> 16)) & M32
        TL = (w0 + (e0 & 0xFFFF)) & M32
        TR = (base1 + sext16(e0 >> 16)) & M32
        for name, w, b in (("TL", TL, w0), ("BL", BL, w0), ("BR", BR, w0), ("TR", TR, base1)):
            if (w >> 16) != (b >> 16):
                carry.append(name)
    return [TL, TR, BL, BR], carry, o


def main():
    d = sys.argv[1]
    show = sys.argv[3:5] if len(sys.argv) > 4 and sys.argv[2] == "--show" else None
    C = collections.Counter()
    examples = collections.defaultdict(list)
    for fn in sorted(glob.glob(os.path.join(d, "**", "terrain-*.json"), recursive=True)):
        L = json.load(open(fn))
        br = L["word1_br"]
        mask = L["uv_ori_mask"]
        ori_raw = L["ori_raw"]
        for R in L["records"]:
            for E in R["entries"]:
                k = E["k"]
                if k[0] == "c":
                    continue  # 16-texel cells: span 0x0F (checked through the quarter test)
                lq = k in ("far", "near")
                ws, carry, o = decode(E["w0"], E["w1"], br, ori_raw, mask, lq)
                hand = [uv(w) for w in ws]
                mine = list(zip(E["u"], E["v"]))
                cls = "lq" if lq else "quad"
                C[(cls, "entries")] += 1
                if o:
                    C[(cls, "rotated")] += 1
                if hand != mine:
                    C[(cls, "MISMATCH")] += 1
                    if len(examples[cls]) < 5:
                        examples[cls].append((os.path.basename(fn), R["n"], k, hex(E["w0"]), hex(E["w1"]), hand, mine))
                for c in carry:
                    C[(cls, "carry-" + c)] += 1
                if show and L["sig"] == show[0] and R["n"] == int(show[1]):
                    print(f"{k}: w0={E['w0']:08x} w1={E['w1']:08x} ori={o} hand={hand} census={mine} carry={carry}")
    if C[("quad", "entries")] == 0:
        print("handcheck: REFUSED (zero entries)")
        return 1
    for k, v in sorted(C.items()):
        print(k, v)
    for cls, ex in examples.items():
        for e in ex:
            print("example", cls, e)
    return 0


if __name__ == "__main__":
    sys.exit(main())
