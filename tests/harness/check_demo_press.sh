#!/usr/bin/env bash
# check_demo_press.sh - a button press ends the attract demo.
#
# Each run boots a game headless into its first attract demo under a movie
# this script makes (scripts/make_bk2.py) that presses Start inside it, and
# reads the game's own words (OPENPETE_STATE_WATCH): its state, its demo-mode
# word and the word its press check sets. Rows per game:
#
#   hold   Start held 120 VBLs. Pass: the press check's word is set within
#          FLAG_MAX VBLs of the press (the two VBLs of the tick that reads
#          it), and the title state returns within TITLE_MAX VBLs. The demo's
#          recording runs on for longer than the run, so its own end cannot
#          pass the row.
#   tap    Start for one VBL, once at each parity of the two-VBL tick. The
#          line states whether it ended the demo; neither answer fails. The
#          game reads one sample per tick, so a tap on the other VBL is not
#          seen, and which of the two VBLs a console samples depends on the
#          tick's CPU time.
#
# Spyro 2 and 3 store a rest pad over the buffer before their check and
# depend on the pad data stored back at the check
# (games/common/features/pad_reread.c); Spyro 1 stores none and is the control
# row, which passes with or without it.
#
# Engagement: at the press the demo is live (the gameplay state, demo mode 1,
# the word still 0), and on Spyro 2 and 3 the hold run's exit line counts
# ticks whose stored pad data had a button pressed. A run that misses the
# first is VACUOUS, which fails; a hold run of Spyro 2 or 3 without the second
# is a FAIL (nothing stored the pad data).
#
# Verdict line per row: [demo-press] <game> <row> <verdict> <numbers>.
# Usage: tests/harness/check_demo_press.sh [--game SLUG] [--build-dir=DIR]
#            [--row=hold|tap]
#   (default: every game, both rows)
# Outputs: <build-dir>/demo-press/<slug>-<row>.{bk2,log}
# Exit 0 PASS, 2 FAIL or VACUOUS, 64 SKIP (binary or disc missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

games=() only=""
while [[ $# -gt 0 ]]; do
    case "$1" in
        --game) games+=("${2:?--game needs a slug}"); shift;;
        --game=*) games+=("${1#--game=}");;
        --build-dir=*) PG_BUILD_DIR="${1#--build-dir=}";;
        --row=*) only="${1#--row=}";;
        *) echo "check_demo_press: unknown argument $1" >&2; exit 64;;
    esac
    shift
done
[[ ${#games[@]} -eq 0 ]] && games=(spyro-1 spyro-2 spyro-3)
case "$only" in ""|hold|tap) ;; *) echo "check_demo_press: no row $only" >&2; exit 64;; esac

ROOT="${PG_BUILD_DIR:-build/linux-release}/demo-press"
mkdir -p "$ROOT"
FLAG_MAX=2 TITLE_MAX=150 HOLD_LEN=120
export FLAG_MAX TITLE_MAX
failed=0

# judge <log> <row> <press VBL> <title state> <needs stored pad data>
judge() {
    python3 - "$@" <<'EOF'
import os, re, sys
log, row, press, title, stored = sys.argv[1], sys.argv[2], int(sys.argv[3]), int(sys.argv[4]), int(sys.argv[5])
flag_max, title_max = int(os.environ["FLAG_MAX"]), int(os.environ["TITLE_MAX"])
states, pressed = [], 0
for ln in open(log, errors="replace"):
    m = re.search(r"\[state\] vbl=(\d+) frame=\d+ gs=(-?\d+) demo=(-?\d+) end=(-?\d+)", ln)
    if m:
        states.append(tuple(int(x) for x in m.groups()))
    m = re.search(r"tick\(s\) given the last pad data, (\d+) with a button pressed", ln)
    if m:
        pressed = int(m.group(1))
before = [s for s in states if s[0] < press]
if not before or before[-1][1:] != (0, 1, 0):
    print(f"VACUOUS no live demo at the press: state={before[-1] if before else None} press={press}")
    sys.exit(1)
flag = next((s[0] for s in states if s[0] >= press and s[3] != 0), None)
back = next((s[0] for s in states if s[0] > press and s[1] == title), None)
nums = (f"press={press} flag={'+%d' % (flag - press) if flag else 'never'} "
        f"title={'+%d' % (back - press) if back else 'never'} stored-pressed={pressed}")
if row == "tap":
    print("PASS", "ended" if flag and back else "not-ended", nums)
    sys.exit(0)
ok = flag is not None and flag - press <= flag_max and back is not None and back - press <= title_max
ok = ok and (pressed > 0 or not stored)
print("PASS" if ok else "FAIL", nums)
sys.exit(0 if ok else 1)
EOF
}

# leg <row> <name> <press VBL> <VBLs held>
leg() {
    local row="$1" name="$2" at="$3" len="$4"
    local bk2="$ROOT/$PG_GAME-$name.bk2" log="$ROOT/$PG_GAME-$name.log" rc line
    rm -f "$bk2"
    python3 scripts/make_bk2.py "$bk2" --frames 9000 --load-delay 66 --feed-key "$KEY" \
        --hold "$at:$((at + len)):Start" >/dev/null || { echo "check_demo_press: no movie $bk2" >&2; exit 2; }
    PG_CAPTURE_ENV=("OPENPETE_STATE_WATCH=$WATCH") PG_CAPTURE_TIMEOUT=600
    pg_capture "$log" "" -- --mute 1 --load-delay 66 --bk2 "$bk2" \
        --frame-limit "$((at + TITLE_MAX + 50))"
    rc=$?
    line="$(judge "$log" "$row" "$at" "$TITLE" "$STORED")" || failed=1
    [[ $rc -eq 0 ]] || { line="FAIL run exited $rc ($log)"; failed=1; }
    echo "[demo-press] $PG_GAME $name $line"
}

for g in "${games[@]}"; do
    # The press VBLs lie inside the first demo, more than the run's length
    # before its recording ends. Spyro 1 has no word of its own for the
    # press: its check starts the fade-out, whose counter is the word read.
    case "$g" in
        spyro-1) WATCH=gs=0x800757D8,demo=0x80075714,end=0x80075884 KEY=frame AT=3700 TITLE=13 STORED=0;;
        spyro-2) WATCH=gs=0x800681C8,demo=0x80067024,end=0x80067178 KEY=vbl AT=3700 TITLE=11 STORED=1;;
        spyro-3) WATCH=gs=0x8006E344,demo=0x8006C658,end=0x8006C7E4 KEY=vbl AT=2700 TITLE=11 STORED=1;;
        *) echo "check_demo_press: no row for $g" >&2; exit 64;;
    esac
    pg_resolve "$g"
    [[ -x "$PG_BIN" ]] || { echo "check_demo_press: SKIP, no binary $PG_BIN" >&2; exit 64; }
    [[ -f "$PG_DISC" ]] || { echo "check_demo_press: SKIP, no disc $PG_DISC" >&2; exit 64; }
    if [[ -z "$only" || "$only" == hold ]]; then leg hold hold "$AT" "$HOLD_LEN"; fi
    if [[ -z "$only" || "$only" == tap ]]; then
        leg tap tap-even "$AT" 1
        leg tap tap-odd "$((AT + 1))" 1
    fi
done
[[ $failed -eq 0 ]] || exit 2
echo "[demo-press] PASS"
