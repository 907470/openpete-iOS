#!/usr/bin/env bash
# check_heavy_fog_scan.sh - the heavy-fog scan across a level load.
#
# The heavy-fog scan (terrain_heavy_fog_refresh) walks the guest sector table
# from the moby draw hooks at any tick, including the ticks of a level load in
# which the level id already names the new level while the table pointer and
# count still name the old one and the load has overwritten the records under
# them. A table entry is then any word. A scan that follows such a word as a
# guest address makes a bus access that reaches no device, which the bus
# logs as a guest access and the hang trace counts as one. The moby
# trailing-edge reveal on the first canonical pass after the load is the
# other host reader on this route: it tests the previous level's queued
# mobys, whose slots the load refilled.
#
# One headless run per game: boot, --skip-to-level through the level load to
# the level, the moby draw path alone (--render-paths moby) so the hooks that
# call the scan run.
#
# Engagement, required, else VACUOUS exit 3: a `terrain: heavy fog: level <id>`
# line whose far-colour count is above 0, so the scan ran on the loaded level.
#
# Criterion: `reached no device` lines = 0. Any is a FAIL, the first three
# quoted.
#
# Verdict line per game:
#   [heavy-fog-scan] game=<g> level=<l> vbl=<n> scans=<n> verdict_line=<text>
#                    bus=<n> verdict=PASS|FAIL|VACUOUS
#
# --leg attract runs the attract loop instead, with every native path on: the
# readers that keep or re-read a guest list outside the level that set it.
# Spyro 1 draws the title screen after a demo with the demo level's
# animation lists still named by the registry and their arrays overwritten.
# Spyro 2 and 3 reveal mobys on the first ticks of the load that ends a demo
# against the sector table of the last walk. Same criterion. Engagement:
# Spyro 1, an `[envm` line of the demo with a scrolling tile and one of the
# title after it, from which on the arrays are overwritten; Spyro 2 and 3,
# two demos' load windows closed with a containment test in each
# (`[sector-filled-window]`, contain above 0), so the run crossed the load
# that follows the second.
#
# Usage: tests/harness/check_heavy_fog_scan.sh [--game SLUG] [--leg load|attract] [--build-dir=DIR]
# Exit 0 PASS, 1 FAIL, 3 VACUOUS, 64 SKIP (binary or disc missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

LEG=load
prev=
pg_only "--game: --game= --build-dir= --leg= --leg:" "$@" || exit 2
for a in "$@"; do
    [[ "$prev" == --leg ]] && LEG="$a"
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        --leg=*) LEG="${a#--leg=}";;
    esac
    prev="$a"
done
[[ "$LEG" == load || "$LEG" == attract ]] || { echo "heavy-fog-scan: --leg load|attract" >&2; exit 2; }

GAME="$(pg_parse_game "$@")" || exit 2
pg_resolve "$GAME"

# The level each game loads and the last VBL. Spyro 1's load into artisans
# overwrites the previous level's sector records with overlay code at VBL
# 1636 while the moby hooks still run; the run ends once the level draws.
case "$GAME" in
    spyro-1) LEVEL=artisans;       VBL=1700;;
    spyro-2) LEVEL=summer_forest;  VBL=2480;;
    spyro-3) LEVEL=sunrise_spring; VBL=2480;;
    *) echo "heavy-fog-scan: SKIP ($GAME has no level row)"; exit 64;;
esac

[[ -x "$PG_BIN" && -f "$PG_DISC" ]] ||
    { echo "heavy-fog-scan: SKIP (binary or disc missing)"; exit 64; }

OUT="${PG_BUILD_DIR:-build/linux-release}/heavy-fog-scan/$GAME"
mkdir -p "$OUT"
LOG="$OUT/$GAME.log"

PG_CAPTURE_TIMEOUT=600
rc=0

# The attract leg: the VBL that ends the run, past the load that shows the
# overwritten list, and the engagement count its game's rows give.
attract_engaged() {
    case "$GAME" in
        spyro-1) awk -F'[= ]' '/^\[envm f=/ { f = $3 + 0; if (f < 5225 && !/ scroll=0 /) a = 1; if (f >= 5225) b = 1 }
                               END { print a && b }' "$LOG";;
        *) echo $(($(grep '^\[sector-filled-window\]' "$LOG" | grep -c ' contain=[1-9]') >= 2));;
    esac
}
if [[ "$LEG" == attract ]]; then
    case "$GAME" in
        spyro-1) VBL=5400;;
        spyro-2) VBL=7900;;
        spyro-3) VBL=6600;;
    esac
    LOG="$OUT/$GAME-attract.log"
    OPENPETE_HEADLESS_NATIVE=1 OPENPETE_TERRAIN_ENVMDBG=1 pg_capture "$LOG" "" -- \
        --no-card --mute 1 --renderer vk --frame-limit "$VBL" </dev/null || rc=$?
    bus=$(grep -c 'reached no device' "$LOG")
    head="[heavy-fog-scan] game=$GAME leg=attract vbl=$VBL bus=$bus"
    if [[ $rc -ne 0 || "$(attract_engaged)" != 1 ]]; then
        echo "$head verdict=VACUOUS: the run did not cross the load with the readers on (rc=$rc); see $LOG"
        exit 3
    fi
    echo "$head verdict=$( ((bus)) && echo FAIL || echo PASS)"
    ((bus)) || exit 0
    grep 'reached no device' "$LOG" | head -3 | sed 's/^/[heavy-fog-scan]   /'
    exit 1
fi
# The scan line logs at debug level on the terrain subsystem.
OPENPETE_LOG="terrain:debug,*:info" pg_capture "$LOG" "" -- \
    --no-card --mute 1 --aspect 4:3 --lod original --render-paths moby \
    --skip-to-level "$LEVEL" --frame-limit "$VBL" </dev/null || rc=$?

if [[ ! -s "$LOG" ]]; then
    echo "[heavy-fog-scan] game=$GAME level=$LEVEL vbl=$VBL verdict=VACUOUS: the run wrote no log (rc=$rc)"
    exit 3
fi

scans=$(grep -c 'terrain: heavy fog: level ' "$LOG")
last=$(grep -E 'terrain: heavy fog: level [0-9]+, [0-9]+ sectors, [1-9][0-9]* far colours' "$LOG" |
       tail -1 | sed 's/.*terrain: heavy fog: //')
bus=$(grep -c 'reached no device' "$LOG")

head="[heavy-fog-scan] game=$GAME level=$LEVEL vbl=$VBL scans=$scans bus=$bus"

if [[ -z "$last" ]]; then
    echo "$head verdict=VACUOUS: no scan found a far colour, so the scan never ran on a level (rc=$rc); see $LOG"
    exit 3
fi
echo "[heavy-fog-scan]   last verdict: $last"
echo "$head verdict=$( ((bus)) && echo FAIL || echo PASS)"
if ((bus)); then
    grep 'reached no device' "$LOG" | head -3 | sed 's/^/[heavy-fog-scan]   /'
    echo "[heavy-fog-scan]   full log: $LOG"
    exit 1
fi
exit 0
