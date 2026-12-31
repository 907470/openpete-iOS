#!/usr/bin/env bash
# check_texpack_damaged.sh - a texture-pack image that cannot be used leaves
# the game's own texture and says so once (Spyro 1).
#
# Headless boots to feed key KEY on the title screen, whose texture block a
# pack replaces by the file name title_ui.png. Packs, made here:
#
#   none    no pack.
#   good    an 8x8 image of one colour: its picture differs from none's (the
#           file is drawn, so the legs below reach the code).
#   cut     the good image cut in half: the picture equals none's and the log
#           names the file once.
#   wide    a valid image of 40000x2, over the largest texture of any GPU:
#           the picture equals none's, the log names the size once, and no
#           image creation fails or is refused by the device layer.
#
# Usage: tests/harness/check_texpack_damaged.sh
# Exit: 0 pass, 1 failures, 64 skip (no binary or disc), 75 build lock.
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
pg_only "" "$@" || exit 2
pg_resolve spyro-1 || exit 64
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh
op_build_read_lock "$PG_BIN" texpack-damaged || exit 75
if [ ! -x "$PG_BIN" ]; then echo "SKIP: no binary at $PG_BIN"; exit 64; fi
if [ ! -f "$PG_DISC" ]; then echo "SKIP: no disc at $PG_DISC"; exit 64; fi

KEY=1500
OUT="$(mktemp -d "${TMPDIR:-/tmp}/openpete-texpack-damaged.XXXXXX")"
trap '{ [ -n "${KEEP_OUT:-}" ] && echo "kept: $OUT"; } || rm -rf "${OUT:?}"; op_sandbox_cleanup' EXIT
PG_CAPTURE_TIMEOUT=600

python3 - "$OUT" <<'EOF' || { echo "packs FAILED"; exit 1; }
import os, struct, sys, zlib
out = sys.argv[1]
def chunk(t, d):
    return struct.pack(">I", len(d)) + t + d + struct.pack(">I", zlib.crc32(t + d) & 0xffffffff)
def png(w, h):
    row = b"\x00" + bytes((0, 255, 0, 255)) * w
    return (b"\x89PNG\r\n\x1a\n" + chunk(b"IHDR", struct.pack(">IIBBBBB", w, h, 8, 6, 0, 0, 0)) +
            chunk(b"IDAT", zlib.compress(row * h)) + chunk(b"IEND", b""))
good = png(8, 8)
for name, data in (("good", good), ("cut", good[:len(good) // 2]), ("wide", png(40000, 2))):
    os.makedirs(f"{out}/pack-{name}")
    open(f"{out}/pack-{name}/title_ui.png", "wb").write(data)
EOF

fail=0
for leg in none good cut wide; do
    pack=()
    [ "$leg" != none ] && pack=(--texpack-dir "$OUT/pack-$leg")
    pg_capture "$OUT/$leg.log" "$OUT/${leg}__$KEY-vk.png" -- \
        --renderer vk --no-card --mute 1 "${pack[@]}" \
        --screenshot-on-frame "$KEY" --screenshot-output "$OUT/${leg}__{n}.png" \
        --frame-limit $((KEY + 10)) || { echo "$leg: run exited nonzero FAIL"; fail=1; }
done
same() { cmp -s "$OUT/none__$KEY-vk.png" "$OUT/$1__$KEY-vk.png"; }
count() { grep -c -- "$2" "$OUT/$1.log"; }

if same good; then echo "good: the pack's image is not drawn VACUOUS FAIL"; fail=1; else echo "good: drawn PASS"; fi
n="$(count cut 'title_ui.png: PNG decode failed')"
if same cut && [ "$n" -eq 1 ]; then echo "cut: the game's own picture, named once PASS"
else echo "cut: picture same=$(same cut && echo yes || echo no), named $n times FAIL"; fail=1; fi
n="$(count wide 'image of 40000x2 is over')" r="$(count wide 'vkCreateImage failed\|image of 40000x2 refused')"
if same wide && [ "$n" -eq 1 ] && [ "$r" -eq 0 ]; then echo "wide: the game's own picture, named once PASS"
else echo "wide: picture same=$(same wide && echo yes || echo no), named $n times, $r creations tried FAIL"; fail=1; fi
[ $fail = 0 ] && echo "check_texpack_damaged: ALL PASS" || echo "check_texpack_damaged: FAIL"
exit $fail
