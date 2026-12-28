#!/usr/bin/env bash
# check_card_after_load.sh - loading a savestate stores the memory card
# before a later save can destroy a save on it.
#
# A savestate restores the kernel's copy of the card's directory, not the
# card. Spyro 2 and Spyro 3 write by that copy, so a state from before
# another game's save took a block writes into that save. Spyro 1 finds its
# file by name, and writes an older playthrough's record over a newer one.
#
# Setup, on scratch cards under the build directory: Spyro 2 creates its
# save on an empty card (s2-create-save.bk2), Spyro 3 on another
# (s3-create-save.bk2), Spyro 1 on a third (fairy-save.bk2); each lies in
# block 1. A state of Spyro 2 is taken in play before s2-pause-save.bk2's
# pause save, one of Spyro 1 in play before fairy-save.bk2's fairy save.
#
# Rows. Every row's run must save: a whole record that passes the game's
# checksum lies where the game writes it, differs from the bytes the card
# held there before the run, and (Spyro 2) was written frame by frame after
# the load, in the kernel's command log (OPENPETE_CARD_WINDOW). A row with a
# load also needs the log to say that the state was loaded.
#   load    Spyro 3's card, Spyro 2's state loaded at VBL 200. Pass: one
#           backup, a whole card equal to the one before the run outside
#           frame 63 (the card check's test frame), with Spyro 3's records
#           valid, while the card in play has lost one of them. The backup
#           holds the card's save-record file, card1.modsave, byte for byte
#           and no third file; the planted one is of no known format, which
#           the program never writes.
#   refuse  as load, with a file in the place of the backups folder. Pass:
#           the card outside frame 63 is as before the run, and the log
#           names OP-E-CARD-BACKUP. The game must have tried to write.
#   middle  Spyro 2's own card, the state loaded while the movie's second save
#           writes its record. Pass: two backups, one with a valid record that
#           the run wrote before (the first save's), one with a record broken
#           off: the frames written show that the load fell into the save.
#   fairy   Spyro 1's card with another valid record in its slot 1, Spyro
#           1's state loaded at VBL 200. Pass: one backup equal to it.
#   none    Spyro 2's own card, no load. Pass: no backups folder.
#   rewind  as none, with 40 steps of rewind held between the movie's two
#           saves. Pass as none, and the hold ran to its end with a card
#           write committed after it.
#
# Verdict lines: [card-after-load] row=<row> exit=<rc> ... verdict=...
#
# Usage: tests/harness/check_card_after_load.sh [--build-dir=DIR]
#        OPENPETE_BIN names another binary, as for the other harnesses.
# Exit 0 PASS, 1 FAIL or VACUOUS, 64 SKIP (binary, disc or movie missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        *) echo "card-after-load: unknown argument $a" >&2; exit 64;;
    esac
done
OUT="${PG_BUILD_DIR:-build/linux-release}/card-after-load"
CARD="$OUT/cards/card1.mcr"

# play TAG GAME MOVIE LIMIT [ARG...]: one run on $CARD, its log at $OUT/TAG.log and its card commands at $OUT/TAG.cw. Returns the exit status; exits 64 when an input is missing.
play() {
    local tag="$1" game="$2" movie="games/$2/bk2/$3.bk2" limit="$4"
    shift 4
    pg_resolve "$game"
    [[ -x "$PG_BIN" && -f "$PG_DISC" && -f "$movie" ]] ||
        { echo "[card-after-load] SKIP (binary, disc or movie of $game missing)"; exit 64; }
    op_own_run env OPENPETE_VIBRATION=0 OPENPETE_CARD_WINDOW="$OUT/$tag.cw" timeout -k 10 900 \
        "$PG_BIN" --game "$game" --headless --no-config --disc "$PG_DISC" --disc-cache 0 \
        --no-log-file --mute 1 --vibration 0 --bk2 "$movie" \
        --card1 "$CARD" --no-card2 --frame-limit "$limit" "$@" </dev/null > "$OUT/$tag.log" 2>&1
}

# fresh [IMAGE]: an empty cards folder, holding IMAGE as card 1 when given.
fresh() {
    rm -rf "${OUT:?}/cards"
    mkdir -p "$OUT/cards"
    [[ $# -eq 0 ]] || cp "$1" "$CARD"
}

# setup NAME GAME MOVIE LIMIT [ARG...]: a run whose card becomes $OUT/NAME.mcr; exits 1 when it fails.
setup() {
    local name="$1"
    shift
    play "$name" "$@" && cp "$CARD" "$OUT/$name.mcr" ||
        { echo "[card-after-load] setup $name verdict=FAIL (see $OUT/$name.log)"; exit 1; }
}

# judge ROW RC START GAME [HELD]: judge a run by its card, the backups folder, its log and its card commands; START is the card before it, GAME the one that saves.
judge() {
    python3 - "$OUT" "$@" <<'PY'
import glob, os, sys
out, row, rc, start, game, held = (sys.argv[1:] + ['-'])[:6]
# First record's frame, records, record bytes, checksum word: mod_save_desc.c of each game, its file in block 1.
RULE = {'spyro-1': (68, 3, 0x600, 0x58C), 'spyro-2': (68, 3, 0x600, 0x5A8), 'spyro-3': (69, 3, 0x900, 0x8FC)}
def records(card, g):
    """The valid records of game g's file in block 1, by index."""
    first, count, size, cks = RULE[g]
    recs = {i: card[first * 128 + i * size:][:size] for i in range(count)}
    return {i: r for i, r in recs.items()
            if any(r) and sum(r[:cks]) & 0xFFFFFFFF == int.from_bytes(r[cks:cks + 4], 'little')}
def outside(card): return card[:63 * 128] + card[64 * 128:]
read = lambda p: open(p, 'rb').read()
old, new = read(start), read(out + '/cards/card1.mcr')
log = open('%s/%s.log' % (out, row), errors='replace').read()
first, _, size, _ = RULE[game]
saved = [i for i, r in records(new, game).items() if r != old[first * 128 + i * size:][:size]]
writes = []
for l in open('%s/%s.cw' % (out, row), errors='replace') if os.path.exists('%s/%s.cw' % (out, row)) else ():
    f = l.split()
    if f and f[0] == 'Q' and f[4] == '51f4' and int(f[1]) > 200 and int(f[7]) != 63: writes.append(int(f[7]))
backups = sorted(glob.glob(out + '/cards/backups/**/*.mcr', recursive=True))
backups = [read(p) for p in backups if os.path.isfile(p)]
equal = sum(len(b) == 131072 and outside(b) == outside(old) for b in backups)
loaded = 'savestate: loaded ' in log
print('[card-after-load] row=%s exit=%s loaded=%d saved records=%s frames written=%d backups=%d equal=%d'
      % (row, rc, loaded, saved, len(writes), len(backups), equal), end=' ')
why = None
torn = [b for b in backups if len(b) == 131072 and not records(b, 'spyro-2').get(0)]
earlier = [b for b in backups if len(b) == 131072 and records(b, 'spyro-2').get(0, old[8704:10240]) != old[8704:10240]]
if row in ('load', 'refuse', 'fairy', 'middle') and not loaded: why = 'the log names no loaded state'
elif row != 'refuse' and not saved: why = 'the game wrote no whole save'
elif game == 'spyro-2' and not set(range(68, 80)) <= set(writes) and row != 'refuse': why = 'no save in the card commands'
elif row == 'refuse' and not writes: why = 'the game tried no write'
elif row == 'middle' and not torn: why = 'the load did not fall into a save'
elif held == '0': why = 'the rewind never held, or no save followed it'
elif len(old) != 131072 or len(new) != 131072: why = 'a card is not 128 KiB'
if why:
    print('verdict=VACUOUS: ' + why)
    sys.exit(1)
if row == 'load':
    theirs = records(old, 'spyro-3')
    kept = {os.path.basename(p): read(p) for p in glob.glob(out + '/cards/backups/**/card1.*', recursive=True) if os.path.isfile(p)}
    ok = set(kept) == {'card1.mcr', 'card1.modsave'} and kept['card1.modsave'] == read(out + '/cards/card1.modsave') == b'planted records\n'
    ok = ok and len(backups) == equal == 1 and theirs and records(backups[0], 'spyro-3') == theirs and records(new, 'spyro-3') != theirs
elif row == 'fairy': ok = len(backups) == equal == 1 and records(old, game)
elif row == 'middle': ok = len(backups) == 2 and len(earlier) == 1
elif row == 'refuse': ok = outside(old) == outside(new) and not backups and 'OP-E-CARD-BACKUP' in log
else: ok = not os.path.exists(out + '/cards/backups')
ok = ok and rc == '0'
print('verdict=' + ('PASS' if ok else 'FAIL'))
sys.exit(0 if ok else 1)
PY
}

rm -rf "${OUT:?}"
mkdir -p "$OUT"
fresh; setup s2 spyro-2 s2-create-save 1500
fresh; setup s3 spyro-3 s3-create-save 6000
fresh "$OUT/s2.mcr"
setup state spyro-2 s2-pause-save 2520 --state-save-on-frame 2500 --state-save-output "$OUT/play.state"
fresh; setup s1 spyro-1 fairy-save 3700 --state-save-on-frame 3300 --state-save-output "$OUT/fairy.state"
[[ -f "$OUT/play.state" && -f "$OUT/fairy.state" ]] ||
    { echo "[card-after-load] setup state verdict=FAIL: no state written"; exit 1; }
# A newer playthrough's record in slot 1: another valid one.
python3 tests/harness/modsave_card.py edit "$OUT/s1.mcr" "$OUT/s1-newer.mcr" 0 0x100 >/dev/null ||
    { echo "[card-after-load] setup s1-newer verdict=FAIL"; exit 1; }

FAILED=0
fresh "$OUT/s3.mcr"
echo 'planted records' > "$OUT/cards/card1.modsave"
echo 'records of an earlier version' > "$OUT/cards/card1.mcr.modsave"
play load spyro-2 s2-pause-save 4000 --state-load-on-frame 200 --state-load-input "$OUT/play.state"
judge load $? "$OUT/s3.mcr" spyro-2 || FAILED=1
fresh "$OUT/s3.mcr"
: > "$OUT/cards/backups"
play refuse spyro-2 s2-pause-save 4000 --state-load-on-frame 200 --state-load-input "$OUT/play.state"
judge refuse $? "$OUT/s3.mcr" spyro-2 || FAILED=1
fresh "$OUT/s2.mcr"
play middle spyro-2 s2-pause-save 4000 --state-load-on-frame 2572 --state-load-input "$OUT/play.state"
judge middle $? "$OUT/s2.mcr" spyro-2 || FAILED=1
fresh "$OUT/s1-newer.mcr"
play fairy spyro-1 fairy-save 3700 --state-load-on-frame 200 --state-load-input "$OUT/fairy.state"
judge fairy $? "$OUT/s1-newer.mcr" spyro-1 || FAILED=1
fresh "$OUT/s2.mcr"
play none spyro-2 s2-pause-save 4000
judge none $? "$OUT/s2.mcr" spyro-2 || FAILED=1
fresh "$OUT/s2.mcr"
play rewind spyro-2 s2-pause-save 4200 --rewind 30 --rewind-hold 2500:40
RC=$?
HELD="$(awk '/rewind: hold 40\/40/ { h = 1 } h && /card write committed/ { n++ } END { print n + 0 }' "$OUT/rewind.log")"
judge rewind "$RC" "$OUT/s2.mcr" spyro-2 "$HELD" || FAILED=1
exit "$FAILED"
