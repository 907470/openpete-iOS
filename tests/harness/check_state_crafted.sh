#!/usr/bin/env bash
# check_state_crafted.sh - savestate files with a malformed field are
# refused whole at load.
#
# A run of the game (Spyro 2: games/spyro-2/bk2/shady-oasis-flame.bk2; the
# others: a level nobody plays) saves a state at feed key KEY; the harness
# writes crafted copies of it, and a fresh process asks to load each at LKEY.
# Spyro 1 states carry no pending save writes and have no pend legs:
#
#   control   the state unchanged: the log shows it loaded (the load path
#             the crafted legs take engages)
#   cd-0      the CD section's sector size 0 (PsyCross divides by it)
#   cd-2000   the CD section's sector size 2000 (no CD image format)
#   pend-idx  the game-extra section's pending-write trailer holding one
#             entry that covers an empty record at save index 0x01000000
#   pend-wrap the trailer holding entries of length 8 then 0xFFFFFFF8,
#             whose running sum wraps 32 bits
#   card-path the card section's slot 1 path filled to its last byte with
#             no NUL
#   spu-esa   the SPU section's reverb work area at 40000000h, which the
#             reverb unit reads and writes through
#   spu-count voice 0's pitch counter past its decoded block
#
# A crafted leg passes when the run exits 0, the log names the refusal,
# shows no load, and its gameplay hash log is byte-identical to the clean
# run's (nothing was restored).
#
# Usage: tests/harness/check_state_crafted.sh [--game SLUG]   (default spyro-2)
# Exit 0 PASS, 1 FAIL, 64 SKIP (no binary or disc). Runs from anywhere.
set -u
set -o pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
game=spyro-2
pg_only "--game: --game=" "$@" || exit 2
[ $# = 0 ] || game=$(pg_parse_game "$@") || exit 2
pg_resolve "$game" || exit 64
# shellcheck source=scripts/lib/build_lock.sh
source scripts/lib/build_lock.sh
op_build_read_lock "$PG_BIN" state-crafted || exit 75
if [ ! -x "$PG_BIN" ]; then echo "SKIP: no binary at $PG_BIN"; exit 64; fi
if [ ! -f "$PG_DISC" ]; then echo "SKIP: no disc at $PG_DISC"; exit 64; fi

OUT="${TMPDIR:-/tmp}/openpete-state-crafted.$$"
mkdir -p "$OUT"
trap 'rm -rf "${OUT:?}"' EXIT

# Spyro 2 plays a movie; the other games stand idle in a level.
KEY=3000 LKEY=3100 LAST=4000
LEGS=(cd-0 cd-2000 pend-idx pend-wrap card-path spu-count spu-esa)
case "$game" in
    spyro-2) PLAY=(--bk2 games/spyro-2/bk2/shady-oasis-flame.bk2 --bk2-stop-on-end); KEY=1500 LKEY=1560 LAST=3000 ;;
    spyro-1) PLAY=(--skip-to-level dark_hollow); LEGS=(cd-0 cd-2000 card-path spu-count spu-esa) ;;
    spyro-3) PLAY=(--skip-to-level sunny_villa) ;;
esac

run() { # $1 csv  $2 extra-args...
    local csv="$1"; shift
    local PG_CAPTURE_TIMEOUT=600
    pg_capture "$csv.log" "$csv" -- \
        "${PLAY[@]}" --no-card --frame-limit "$LAST" \
        --unlock-frames "0-$LAST" --gameplay-hash-log "$csv" "$@"
}

fail=0
run "$OUT/clean.csv" || { echo "clean run FAILED"; exit 1; }
rm -f "${OUT:?}/base.state"
run "$OUT/save.csv" --state-save-on-frame "$KEY" --state-save-output "$OUT/base.state" ||
    { echo "save run FAILED"; exit 1; }
[ -f "$OUT/base.state" ] || { echo "save run wrote no state FAIL"; exit 1; }

# Write the crafted copies; each leg's name is the file's stem.
python3 - "$OUT" "${LEGS[@]}" <<'EOF' || { echo "crafting FAILED"; exit 1; }
import struct, sys
sys.path.insert(0, "scripts/lib")
import state_file
out = sys.argv[1]
b = bytearray(open(f"{out}/base.state", "rb").read())
# The section walk refuses a state version or layout it does not know,
# naming the writer.
sec = state_file.sections(b)
cd_at, cd = sec["cd"]
extra_at, extra = sec["game-extra"]
EXTRA_FIELD = state_file.FIELD_AT["game_extra_bytes"][0]
assert struct.unpack_from("<i", b, cd_at + 4)[0] in (2048, 2352)
pending = "pend-idx" in sys.argv[2:]
assert not pending or struct.unpack_from("<II", b, extra_at + extra - 8) == (0, 0x31504D4D), "no empty pending trailer"

def write(name, data):
    open(f"{out}/{name}.state", "wb").write(data)

for name, size in (("cd-0", 0), ("cd-2000", 2000)):
    c = bytearray(b)
    struct.pack_into("<i", c, cd_at + 4, size)
    write(name, c)

def with_pend(entries):
    c = bytearray(b)
    at = extra_at + extra - 8
    c[at:at + 8] = entries + struct.pack("<II", len(entries), 0x31504D4D)
    struct.pack_into("<I", c, EXTRA_FIELD, extra + len(entries))
    return c

c = bytearray(b)
CARD_PATH = 1280
c[cd_at + cd + 4:cd_at + cd + 4 + CARD_PATH] = b"A" * CARD_PATH
write("card-path", c)

# SPUALState: two words, 24 voices, the common block; the two offsets below
# are inside a voice and inside that block.
spu_at, spu = sec["spu"]
VOICE, VOICES, COMMON = 296, 24, 668
assert spu == 8 + VOICES * VOICE + COMMON + 4, "SPU section layout"
COUNTER_AT, ESA_AT = 112, 144
assert struct.unpack_from("<I", b, spu_at + 8 + COUNTER_AT)[0] >> 12 < 28
assert struct.unpack_from("<I", b, spu_at + 8 + VOICES * VOICE + ESA_AT)[0] < 0x80000
for name, at, value in (("spu-count", 8 + COUNTER_AT, 0xFFFFFFFF),
                        ("spu-esa", 8 + VOICES * VOICE + ESA_AT, 0x40000000)):
    c = bytearray(b)
    struct.pack_into("<I", c, spu_at + at, value)
    write(name, c)
if pending: write("pend-idx", with_pend(struct.pack("<9I", 36, 0, 0, 0, 0x100, 0, 1, 0x01000000, 1)))
if pending: write("pend-wrap", with_pend(struct.pack("<4I", 8, 1, 0xFFFFFFF8, 0)))
EOF

# The unchanged state loads: the crafted legs below exercise this path.
run "$OUT/control.csv" --state-load-on-frame "$LKEY" --state-load-input "$OUT/base.state" ||
    { echo "control run FAILED"; fail=1; }
if grep -q "loaded $OUT/base.state" "$OUT/control.csv.log"; then
    echo "control: loaded PASS"
else
    echo "control: the unchanged state did not load VACUOUS FAIL"; fail=1
fi

for leg in "${LEGS[@]}"; do
    st="$OUT/$leg.state"
    run "$OUT/$leg.csv" --state-load-on-frame "$LKEY" --state-load-input "$st"
    rc=$?
    case "$leg" in
        cd-*)   why="sector size" ;;
        pend-*) why="pending save write" ;;
        card-*) why="not terminated" ;;
        spu-count) why="voice counter out of range" ;;
        spu-esa) why="reverb work area out of range" ;;
    esac
    n=$(grep -c "$st: .*$why.*load refused\|$st: load refused" "$OUT/$leg.csv.log")
    if [ $rc -ne 0 ]; then
        echo "$leg: run exited $rc FAIL"; fail=1
    elif grep -q "loaded $st" "$OUT/$leg.csv.log"; then
        echo "$leg: the crafted state loaded FAIL"; fail=1
    elif ! grep -q "$st: .*$why" "$OUT/$leg.csv.log" || [ "$n" -eq 0 ]; then
        echo "$leg: no refusal naming the $why logged FAIL"; fail=1
    elif ! cmp -s "$OUT/clean.csv" "$OUT/$leg.csv"; then
        echo "$leg: refused but DIVERGED from clean FAIL"; fail=1
    else
        echo "$leg: $(grep -o "$st: .*$why[^;]*" "$OUT/$leg.csv.log" | head -1 | sed "s|$st|state|"); byte-identical to clean PASS"
    fi
done
[ $fail = 0 ] && echo "check_state_crafted: ALL PASS" || echo "check_state_crafted: FAIL"
exit $fail
