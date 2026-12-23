#!/usr/bin/env python3
"""Fit where in its sample an SPU voice starts, from console recordings of a voice's first output.

The recordings are the hardware tests' of PCSX-Redux, src/mips/tests/spu/spu
(sine_pitch_*.test.pcm and sine7_pitch_1300.test.pcm): the capture buffer of
voice 1, keyed on with ADSR 000Fh/1FC0h, over a sample spu.c holds as ADPCM.
Each holds a run of zeros and then the voice from its first audible output.

    tools/spu_keyon_fit.py <pcsx-redux checkout>

For every start position a + b * pitch step, a = 0..5 and b = 0..2, the voice is
computed as the 4-point gaussian (the port's table) at that position and one
pitch step further per output, times the envelope's level of that output (0,
3800h, 7000h, 7FFFh, then 3FFFh), and compared with every recorded output from
the last zero on. The table gives the largest difference of the best rules. The
exit status is 0 when 3 + 1 step, the start of PsyX_SPUAL.cpp, fits all six
recordings within one unit, else 1.
"""
import pathlib
import re
import struct
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
TABLE = ROOT / "third_party/PsyCross/src/audio/PsyX_SPUAL_tables.inc"
CASES = (("sine_pitch_0800", "kAdpcmSine", 0x0800), ("sine7_pitch_1300", "kAdpcmSine7", 0x1300),
         ("sine_pitch_1400", "kAdpcmSine", 0x1400), ("sine_pitch_1500", "kAdpcmSine", 0x1500),
         ("sine_pitch_2000", "kAdpcmSine", 0x2000), ("sine_pitch_3000", "kAdpcmSine", 0x3000))
LEVELS = (0, 0x3800, 0x7000, 0x7FFF)
SUSTAIN = 0x3FFF
RULE = (3, 1)


def gauss_table():
    """Return the 512 gaussian coefficients of the port."""
    body = re.search(r"kGauss\s*\[[^\]]*\]\s*=\s*\{(.*?)\};", TABLE.read_text(), re.S).group(1)
    values = [int(v, 0) for v in re.findall(r"-?0x[0-9A-Fa-f]+|-?\d+", re.sub(r"//.*", "", body))]
    values = [v - 0x10000 if v > 0x7FFF else v for v in values]
    if len(values) != 512:
        raise SystemExit(f"{TABLE}: {len(values)} coefficients, expected 512")
    return values


def decode(source, name):
    """Return the 112 samples of one of spu.c's 64-byte sounds (filter 0, shift 0)."""
    body = re.search(name + r"\[64\][^{]*\{(.*?)\};", source, re.S).group(1)
    data = [int(v, 16) for v in re.findall(r"0x([0-9a-f]{2})\b", body)]
    out = []
    for block in range(0, 64, 16):
        if data[block] != 0:
            raise SystemExit(f"{name}: block header {data[block]:#x}, expected filter 0 and shift 0")
        for byte in data[block + 2:block + 16]:
            out += [((nibble ^ 8) - 8) << 12 for nibble in (byte & 15, byte >> 4)]
    return out


def voice(gauss, wave, start, pitch, count):
    """Return `count` outputs of a voice whose head is at `start` (1/4096ths) on the first."""
    out = []
    for n in range(count):
        head = start + n * pitch
        frac, at = head >> 4 & 0xFF, head >> 12
        taps = [wave[k % len(wave)] if k >= 0 else 0 for k in range(at - 3, at + 1)]
        coeffs = (gauss[0xFF - frac], gauss[0x1FF - frac], gauss[0x100 + frac], gauss[frac])
        level = LEVELS[n] if n < len(LEVELS) else SUSTAIN
        out.append(sum(c * t >> 15 for c, t in zip(coeffs, taps)) * level >> 15)
    return out


def main():
    """Print the table; see the module's text."""
    if len(sys.argv) != 2:
        raise SystemExit(__doc__)
    tests = pathlib.Path(sys.argv[1]) / "src/mips/tests/spu/spu"
    source = (tests / "spu.c").read_text()
    gauss, total, bad = gauss_table(), 0, 0
    print(f"{'recording':18} outputs  largest difference of the best three rules      0+0 step  1+0 step")
    for name, wave_name, pitch in CASES:
        blob = (tests / f"{name}.test.pcm").read_bytes()
        head = struct.unpack_from("<I", blob, 4)[0]
        pcm = struct.unpack(f"<{(len(blob) - head) // 2}h", blob[head:])
        first = next(k for k in range(3, len(pcm) - 1) if not any(pcm[k - 3:k + 1]) and pcm[k + 1])
        wave, seen, worst = decode(source, wave_name), pcm[first:], {}
        for a in range(6):
            for b in range(3):
                got = voice(gauss, wave, (a << 12) + b * pitch, pitch, len(seen))
                worst[a, b] = max(abs(x - y) for x, y in zip(seen, got))
        best = sorted(worst.items(), key=lambda kv: (kv[1], kv[0] != RULE))[:3]
        total += len(seen)
        bad += worst[RULE] > 1
        print(f"{name:18} {len(seen):7}  " + ", ".join(f"{a}+{b} step: {w}" for (a, b), w in best).ljust(46)
              + f"  {worst[0, 0]:8}  {worst[1, 0]:8}")
    print(f"{total} outputs; 3 + 1 step fits {len(CASES) - bad} of {len(CASES)} recordings within one unit")
    return 1 if bad else 0


if __name__ == "__main__":
    sys.exit(main())
