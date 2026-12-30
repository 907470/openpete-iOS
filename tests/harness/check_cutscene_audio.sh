#!/usr/bin/env bash
# check_cutscene_audio.sh - the Spyro 2/3 cutscene speech ring: every refill
# lands behind the voice head and the voice plays each chunk whole.
#
# Run: one headless `--skip-to-cutscene` run per row, to past the speech
# voice's key-off, under OPENPETE_AUDIO_HEAD_LOG, OPENPETE_AUDIO_DUMP and
# OPENPETE_SPU_WRITE_DUMP. Rows (game, cutscene, --frame-limit, ring runs,
# recipe of the reference's recording):
#   spyro-2 intro                 3673  1  oracle-cutscene-intro.conf
#                                          (key-off at openpete_frame 2957)
#   spyro-2 ending                6573  1  -  (key-off at frame 5877)
#   spyro-3 the_second_warning    4973  1  -  (VBL 4907, frame 4334)
#   spyro-3 an_evil_plot_unfolds 10173  3  -  (last key-off at frame 9384)
# The --frame-limit column is the feed key's (VBLs on Spyro 2 and 3); the
# key-off columns are openpete_frame, 573 fast-boot VBLs behind it.
# A row whose ring run has no key-off stopped mid-cutscene and fails.
#
# Instrument: tools/audio_ring_check.py over the head log (the guest voice
# head and the OpenAL source offset at each ring SpuWrite): per chunk the
# overwrite (unplayed tail of chunk c-2 replaced) and stale (half played
# under old content) in exact decoder samples, the slip steps of the OpenAL
# offset against the guest head, and the body correlation of each chunk.
# Engagement: ring writes per row, nonzero.
#
# Pass criterion, per row: overwrite = 0 and stale = 0 samples on every
# chunk, 0 slip steps, body correlation >= 0.95 on every chunk with signal,
# the expected ring-run count, every run ending in a key-off.
#
# Body reference: a row whose table line names a recipe correlates openpete's mix
# over each chunk against the reference mix of that recipe's recording (.spuq,
# .watch and .wav; never committed), and the instrument prints the reference's own
# overwrite, stale and lead per chunk. The recording is held to its manifest like in
# the gate: a missing one is a SKIP, one of another recorder or cut short a FAIL.
# A row that names none takes the self-consistency body check (each chunk's own SpuWrite payload, decoded
# and resampled, against the engine's mix), which is not a hardware
# reference; the verdict line names which ran (body=reference or
# body=self-consistency). Only the S2 intro has a reference recipe: the
# other rows run under --skip-to-cutscene, an openpete-only flag.
#
# Verdict line per row:
#   [cutscene-audio] <game>/<cutscene> body=<kind> <counters> verdict=PASS|FAIL...
#
# Pitch row (spyro-3 credits-pitch): one headless run of
# games/spyro-3/bk2/credits-cheat.bk2 to VBL 9000 on the device feed's
# synthetic device at drift 0 (OPENPETE_AUDIO_FEED_SIM=0.0,1), which runs on
# the virtual clock with the consumer thread advancing inside each clock
# step, so the row is independent of host load and thread timing.
# Instrument: OPENPETE_AUDIO_FEED_TONE=440 replaces every pushed frame with
# a 440 Hz sine in producer time and OPENPETE_AUDIO_FEED_TAP writes the
# device output; tools/audio_tone_pitch.py reads the tone's FFT-peak pitch
# per 8192-frame window from 3 s, in cents against 440 Hz (calibrated: +1%
# reads +17.23 c), windows with a gap or a splice skipped.
# Engagement: windows read > 0 and primes >= 1. Pass: p99 of |cents| <=
# PITCH_P99_C, |max| <= PITCH_MAX_C, underruns = 0, overflow = 0.
#
# Usage: tests/harness/check_cutscene_audio.sh [--build-dir=DIR] [--game=G]
#            [--row=CUTSCENE]
# Exit (tools/oracle_rows.py): 0 every row owed passed, 2 FAIL or a row without a
# result, 3 VACUOUS, 64 SKIP (a binary, a disc or a recording missing, and none red).
# The rows owed are those of tests/harness/oracle_owed.txt.
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
wrong() { echo "[cutscene-audio] $1" >&2; exit 2; }
# shellcheck source=scripts/lib/oracle_inputs.sh
source scripts/lib/oracle_inputs.sh

only_game="" only_row=""
for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        --game=*) only_game="${a#--game=}";;
        --row=*) only_row="${a#--row=}";;
        *) echo "check_cutscene_audio: unknown argument $a" >&2; exit 2;;
    esac
done

ROWS=(
    "spyro-2 intro 3673 1 oracle-cutscene-intro.conf"
    "spyro-2 ending 6573 1 -"
    "spyro-3 the_second_warning 4973 1 -"
    "spyro-3 an_evil_plot_unfolds 10173 3 -"
)

ROOT="${PG_BUILD_DIR:-build/linux-release}/cutscene-audio"
PITCH_ROWS=("spyro-3 credits-pitch credits-cheat 9000 0.0")
ORACLE_RUN="$(python3 tools/oracle_rows.py open --listed cutscene - ${only_game:+--game "$only_game"} ${only_row:+--row "$only_row"})" || exit 2
ORACLE_RUN="${ORACLE_RUN%%$'\n'*}"   # the rows' names follow
export ORACLE_RUN ORACLE_ROW
# tell PART VERDICT WHY: print the row's line and tell it.
tell() {
    echo "[cutscene-audio] $ORACLE_ROW verdict=$2: $3"
    python3 tools/oracle_rows.py tell "$ORACLE_RUN" "$ORACLE_ROW" "$1" "$2" "$3"
}
for row in "${ROWS[@]}"; do
    read -r game cut limit runs recipe <<<"$row"
    [[ -n "$only_game" && "$game" != "$only_game" ]] && continue
    [[ -n "$only_row" && "$cut" != "$only_row" ]] && continue
    ORACLE_ROW="$game/$cut"
    pg_resolve "$game"
    if [[ ! -x "$PG_BIN" || ! -f "$PG_DISC" ]]; then
        tell ring SKIP "binary or disc missing"
        continue
    fi
    refargs=() body="body=self-consistency"
    if [[ "$recipe" != - ]]; then
        ref="$(op_recipe_golden "$game" "games/$game/$recipe" 2>"$ORACLE_RUN/why")"
        rc=$?
        why="$(tail -n 1 "$ORACLE_RUN/why")"
        case $rc in
            0) tell recording PASS "$ref" ;;
            64) tell recording SKIP "$why"; continue ;;
            *) tell recording FAIL "$why"; continue ;;
        esac
        refargs=(--ref "$ref") body="body=reference"
    fi
    out="$ROOT/$game-$cut"
    mkdir -p "$out"
    rm -f "$out/run.log" "$out/dump.raw" "$out/dump.raw.idx" "$out/head.log" "$out/check.txt"
    rm -rf "$out/writes"
    mkdir -p "$out/writes"
    PG_CAPTURE_ENV=("OPENPETE_AUDIO_DUMP=$out/dump.raw"
                    "OPENPETE_AUDIO_HEAD_LOG=$out/head.log"
                    "OPENPETE_SPU_WRITE_DUMP=$out/writes")
    PG_CAPTURE_TIMEOUT=900
    pg_capture "$out/run.log" "$out/dump.raw,$out/dump.raw.idx,$out/head.log" -- \
        --mute 0 --skip-to-cutscene "$cut" --frame-limit "$limit" </dev/null
    rc=$?
    if (( rc )); then
        tell ring FAIL "run exited $rc (see $out/run.log)"
        continue
    fi
    python3 tools/audio_ring_check.py --head-log "$out/head.log" --dump "$out/dump.raw" \
        --writes "$out/writes" --min-corr 0.95 --expect-runs "$runs" \
        --tag "$game/$cut $body" "${refargs[@]}" >"$out/check.txt" 2>&1
    grep '^\[audio-ring\]' "$out/check.txt" | tail -n 1 | sed 's/^\[audio-ring\]/[cutscene-audio]/'
done

# Pitch bound: p99 and max of |cents| of the tone read against 440 Hz at
# the tick scale in force.
PITCH_P99_C=2
PITCH_MAX_C=5
for row in "${PITCH_ROWS[@]}"; do
    read -r game name bk2 limit drift <<<"$row"
    [[ -n "$only_game" && "$game" != "$only_game" ]] && continue
    [[ -n "$only_row" && "$name" != "$only_row" ]] && continue
    pg_resolve "$game"
    ORACLE_ROW="$game/$name"
    bk2p="games/$game/bk2/$bk2.bk2"
    [[ -f "$bk2p" ]] || { tell ring FAIL "no $bk2p, which the repository holds"; continue; }
    if [[ ! -x "$PG_BIN" || ! -f "$PG_DISC" ]]; then
        tell ring SKIP "binary or disc missing"
        continue
    fi
    out="$ROOT/$game-$name"
    mkdir -p "$out"
    rm -f "${out:?}/run.log" "${out:?}/feed.log" "${out:?}/tap.raw" "${out:?}/pitch.txt"
    PG_CAPTURE_ENV=("OPENPETE_AUDIO_FEED_SIM=$drift,1" "OPENPETE_AUDIO_FEED_LOG=$out/feed.log"
                    "OPENPETE_AUDIO_FEED_TONE=440" "OPENPETE_AUDIO_FEED_TAP=$out/tap.raw")
    PG_CAPTURE_TIMEOUT=900
    pg_capture "$out/run.log" "$out/feed.log" -- \
        --mute 1 --bk2 "$bk2p" --frame-limit "$limit" </dev/null
    rc=$?
    if (( rc )); then
        tell ring FAIL "run exited $rc (see $out/run.log)"
        continue
    fi
    feed="$(grep -ao 'feed: pushed=.*' "$out/run.log" | tail -n 1)"
    python3 tools/audio_tone_pitch.py --tap "$out/tap.raw" --tone 440 --drift "$drift" --from-s 3 \
        --p99 "$PITCH_P99_C" --max "$PITCH_MAX_C" --tag "$game/$name" >"$out/pitch.txt" 2>&1
    rm -f "${out:?}/tap.raw"
    python3 - "$out/pitch.txt" "$feed" "[cutscene-audio] $game/$name drift=$drift" <<'PY'
import re, sys
sys.path.insert(0, 'tools')
import oracle_rows
text, feed, head = open(sys.argv[1]).read(), sys.argv[2], sys.argv[3]
def num(key, t):
    m = re.search(r'\b' + key + r'=([-+0-9.]+)', t)
    return float(m.group(1)) if m else None
v = {k: num(k, feed) for k in ('underruns', 'overflow', 'primes')}
read = re.search(r'steady n=(\d+) median=(\S+) p99=(\S+) max=(\S+)', text)
tone = re.search(r'verdict=(.*)', text)
if any(x is None for x in v.values()) or not read or not tone:
    oracle_rows.say('ring', head + ' no tone read or feed counter line')
    sys.exit()
fails = []
if v['primes'] < 1 or int(read.group(1)) == 0: fails.append('VACUOUS (no data played)')
if tone.group(1) != 'PASS': fails.append(tone.group(1))
if v['underruns']: fails.append(f"underruns {v['underruns']:.0f}")
if v['overflow']: fails.append(f"overflow {v['overflow']:.0f}")
oracle_rows.say('ring', f"{head} windows={read.group(1)} median={read.group(2)} p99={read.group(3)} max={read.group(4)} "
                f"underruns={v['underruns']:.0f} overflow={v['overflow']:.0f} {'; '.join(fails)}".rstrip(), not fails)
PY
done

python3 tools/oracle_rows.py close "$ORACLE_RUN"
