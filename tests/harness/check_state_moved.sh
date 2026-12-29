#!/usr/bin/env bash
# check_state_moved.sh - a savestate made in one folder loads in an install in
# another folder, never over one of two different cards, and with a word of
# doubt where the card holds other save files than the state knows.
#
# Setup, on scratch folders under the build directory: Spyro 2 creates its
# save on the card of folder a (s2-create-save.bk2) and a state is taken in
# play (s2-pause-save.bk2); Spyro 1 likewise (fairy-save.bk2). Both slots
# hold the card of the card folder, --card-dir <folder>/cards.
#
# Rows. Each starts from folder a as the state left it and loads the state at
# VBL 200, which waits until the movie reaches play; every row but `home` runs
# in folder b.
#   home     folder a, not moved. Pass: loaded, and no word of another folder
#            or card.
#   replaced folder a, an empty card in the place of its card 1. Pass: loaded,
#            the log says that the card may be another.
#   moved    a renamed to b. Pass: loaded, the log names both paths of card 1
#            with no doubt of it, and b's backups hold the card.
#   copied   b is a copy and a stays. Pass as moved.
#   spyro-1  as moved. Its kernel holds no card directory: the log says that
#            the card may be another.
#   two      as copied, one byte of a save differs on a's card. Pass: refused,
#            the log names both cards.
#   blank    as copied, with an empty card 1 in b. Pass: refused, the log
#            says which card to copy where.
#   other    as moved, with an empty card 1 in b. Pass: loaded, the log says
#            that the card may be another, b's backups hold it.
#   blocked  as moved, with a file in the place of the backups folder. Pass:
#            refused, the copy having failed.
#   named    as moved, with b's card named by --card1. Pass: refused, no
#            slot holds the card.
# A refused load leaves the run going, and no backups folder: every row ends at
# its limit with exit 0.
#
# Verdict lines: [state-moved] row=<row> exit=<rc> ... verdict=...
#
# Usage: tests/harness/check_state_moved.sh [--build-dir=DIR]
# Exit 0 PASS, 1 FAIL, 64 SKIP (binary, disc or movie missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        *) echo "state-moved: unknown argument $a" >&2; exit 64;;
    esac
done
OUT="${PG_BUILD_DIR:-build/linux-release}/state-moved"

# play TAG GAME MOVIE LIMIT FOLDER [ARG...]: one run on FOLDER's cards, its log at $OUT/TAG.log; exits 64 when an input is missing.
play() {
    local tag="$1" game="$2" movie="games/$2/bk2/$3.bk2" limit="$4" folder="$5"
    shift 5
    pg_resolve "$game"
    [[ -x "$PG_BIN" && -f "$PG_DISC" && -f "$movie" ]] ||
        { echo "[state-moved] SKIP (binary, disc or movie of $game missing)"; exit 64; }
    op_own_run env OPENPETE_VIBRATION=0 timeout -k 10 900 \
        "$PG_BIN" --game "$game" --headless --no-config --disc "$PG_DISC" --disc-cache 0 \
        --no-log-file --mute 1 --vibration 0 --bk2 "$movie" \
        --card-dir "$OUT/$folder/cards" --frame-limit "$limit" "$@" </dev/null > "$OUT/$tag.log" 2>&1
}

# setup GAME CREATE LIMIT MOVIE LIMIT AT: keep in $OUT/GAME the cards of folder a and the state that GAME leaves; exits 1 when it fails.
setup() {
    rm -rf "${OUT:?}/a"
    mkdir -p "$OUT/a/cards" "$OUT/$1"
    play "$1-create" "$1" "$2" "$3" a &&
        play "$1-state" "$1" "$4" "$5" a --state-save-on-frame "$6" --state-save-output "$OUT/$1/play.state" &&
        [[ -f "$OUT/$1/play.state" ]] && mv "$OUT/a/cards" "$OUT/$1/cards" ||
        { echo "[state-moved] setup $1 verdict=FAIL (see $OUT/$1-create.log, $OUT/$1-state.log)"; exit 1; }
}

# same A B: the two cards hold the same bytes outside the frame a card check writes.
same() {
    cmp -s -n 8064 "$1" "$2" && cmp -s -i 8192 "$1" "$2"
}

# row NAME loaded|refused TEXT [ARG...]: run the row on the folders as they stand and judge it; TEXT must stand in the log. ROW_GAME names the game, ROW_IN the folder.
row() {
    local name="$1" want="$2" text="$3" game="${ROW_GAME:-spyro-2}" in="${ROW_IN:-b}" movie=s2-pause-save limit=4000 rc got=refused why=
    shift 3
    [[ "$game" == spyro-1 ]] && movie=fairy-save limit=3700
    cp "$OUT/$in/cards/card1.mcr" "$OUT/$name.before"
    play "$name" "$game" "$movie" "$limit" "$in" --state-load-on-frame 200 --state-load-input "$OUT/$game/play.state" "$@"
    rc=$?
    grep -q 'savestate: loaded ' "$OUT/$name.log" && got=loaded
    [[ $rc -eq 0 ]] || why="exit $rc"
    [[ "$got" == "$want" ]] || why="$got, wanted $want"
    grep -qF -- "$text" "$OUT/$name.log" || why="${why:-the log does not say: $text}"
    if [[ "$want" == refused ]]; then
        grep -q 'load refused' "$OUT/$name.log" || why="${why:-the log names no refusal}"
        [[ ! -d "$OUT/$in/cards/backups" ]] || why="${why:-a refused load left a copy}"
    else
        local copies=("$OUT/$in"/cards/backups/card1.mcr/*/card1.mcr)
        [[ ${#copies[@]} -eq 1 ]] && same "$OUT/$name.before" "${copies[0]}" || why="${why:-the backups do not hold the card}"
    fi
    [[ "$name" == home ]] && grep -qE 'comes from another folder|may be another card' "$OUT/$name.log" && why="a state of this folder counts as another's"
    [[ "$name" == moved ]] && grep -qF "$NEW, which may be another" "$OUT/$name.log" && why="card 1's directory counts as another"
    echo "[state-moved] row=$name exit=$rc $got verdict=${why:+FAIL: }${why:-PASS}"
    [[ -z "$why" ]] || FAILED=1
}

# folders GAME a|b|both: put the setup's cards into the named folders and nothing into the others.
folders() {
    local f
    rm -rf "${OUT:?}/a" "${OUT:?}/b"
    for f in a b; do
        [[ "$2" == "$f" || "$2" == both ]] || continue
        mkdir -p "$OUT/$f"
        cp -r "$OUT/$1/cards" "$OUT/$f/cards"
    done
}

# empty_card FILE: write a formatted card with no save.
empty_card() {
    python3 - "$1" <<'PY'
import sys
c = bytearray(131072)
def frame(i, b):
    c[i * 128:i * 128 + len(b)] = b
    x = 0
    for v in c[i * 128:i * 128 + 127]: x ^= v
    c[i * 128 + 127] = x
frame(0, b'MC')
for i in range(1, 16): frame(i, b'\xa0' + bytes(7) + b'\xff\xff')
for i in range(16, 36): frame(i, b'\xff\xff\xff\xff')
frame(63, b'MC')
open(sys.argv[1], 'wb').write(c)
PY
}

rm -rf "${OUT:?}"
mkdir -p "$OUT"
OUT="$(cd "$OUT" && pwd -P)"
OLD="$OUT/a/cards/card1.mcr" NEW="$OUT/b/cards/card1.mcr"
FAILED=0
setup spyro-2 s2-create-save 1500 s2-pause-save 2520 2500
setup spyro-1 fairy-save 3700 fairy-save 3700 3300

folders spyro-2 a
ROW_IN=a row home loaded 'savestate: loaded '
folders spyro-2 a
empty_card "$OLD"
ROW_IN=a row replaced loaded "the card $OLD of slot 1 may be another card"
folders spyro-2 b
row moved loaded "its card $OLD of slot 1 is taken for $NEW"
folders spyro-2 both
row copied loaded "its card $OLD of slot 1 is taken for $NEW"
folders spyro-1 b
ROW_GAME=spyro-1 row spyro-1 loaded "is taken for $NEW, which may be another card"
folders spyro-2 both
printf 'X' | dd of="$OLD" bs=1 seek=9000 conv=notrunc 2>/dev/null
row two refused "the state holds the card $OLD in slot 1; the slot's card $NEW is another card"
folders spyro-2 both
empty_card "$NEW"
row blank refused "copy $OLD to $NEW"
folders spyro-2 b
empty_card "$NEW"
row other loaded "is taken for $NEW, which may be another card"
folders spyro-2 b
: > "$OUT/b/cards/backups"
row blocked refused 'could not be copied first'
folders spyro-2 b
row named refused 'which no slot holds' --card1 "$NEW"
exit "$FAILED"
