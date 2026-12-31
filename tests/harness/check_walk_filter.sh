#!/usr/bin/env bash
# check_walk_filter.sh - the texture filter on terrain the CPU walk draws,
# against the retained terrain cache without its neighbour table.
#
# With OPENPETE_TEXFILTER_NBR=0 the cache publishes no neighbour table, so a
# tap past a tile reads the tile's edge texel: the rule the walk's texel bound
# (openpete_scene_bound.h) states. One build then draws one rule through both
# feeds, and the two pictures must agree.
#
# The question here is what the filter does: at a tile's edges, on a scrolled
# tile, on the palette ladder, in blended ground, on a portal's inner rim, for a
# borrowed tile. A pose where walk and cache differ at the nearest texel is a row
# of check_cache_walk_ab.sh instead (geometry, tier, fold, colour); its rows
# stand here too, so that a filtered difference at one is told from an old one.
#
# Legs, one capture each, native-only, software device:
#   near-w   the walk (--terrain-cache 0), --texture-filter nearest
#   near-c   the cache, nearest
#   walk     the walk, bilinear
#   tile     the cache, bilinear, OPENPETE_TEXFILTER_NBR=0
#   full     the cache, bilinear, its neighbour table on: the shipped picture
#   reads    full, terrain alone, OPENPETE_TERRAIN_TEXCENSUS=8: the fragments
#            a tap of which read a neighbouring tile
#   paint    the walk, terrain alone, OPENPETE_TEXFILTER=3sp: the filtered
#            fragments by class (psx_filter_scene.glsl op_sf_paint)
# A row marked `ab` runs near-w, walk and tile alone.
#
# Pass, per row (walk-filter.py):
#   tile    walk and tile differ by at most 1 of 255 at every pixel
#   border  every pixel where walk and full differ by more lies where a
#           fragment read a neighbour, or where tile differs from full too: the
#           census resolves neighbours by the filter's per-tap form, which finds
#           fewer than the shipped one at some borders (printed as unmarked)
#   share   walk differs from full by more than 8 on no more pixels than tile
#           does, the pixels where walk and tile differ at all aside
# Engagement: walk differs from near-w and tile from near-c; every textured
# face of the walk has a texel bound, those on an odd tile aside; the classes
# the row names have faces at the captured present and, where the paint form
# tells them, pixels; walk and full differ and some fragment read a neighbour,
# on at most a quarter of the painted terrain. A row that misses one compared
# nothing about its class: VACUOUS, which fails.
#
# Plants (--plant NAME, OPENPETE_TERRAIN_WORD_PLANT): walk is drawn with a
# wrong bound and the row must fail at the criterion the plant is made for.
#   outer    first column and row one lower:   tile fails
#   inner    first column and row one higher:  tile and border fail
#   noring   no scroll ring:                   tile fails, on a row of class
#            ring; the others are left out
#
# Rows: games/<game>/corpus/walk-filter.manifest.
#
# Usage: tests/harness/check_walk_filter.sh [--game SLUG] [--row SUBSTR]
#            [--plant outer|inner|noring] [--build-dir DIR] [--out DIR] [--keep]
# --keep takes a leg whose picture stands in DIR as it is, for a run that was
# stopped or a judge that changed.
# Exit 0 pass, 1 a row failed or was vacuous, 64 skip (no binary, disc, PIL or
# numpy).
set -uo pipefail

# Unattended launcher: silenced (scripts/fences/rumble_guard.py).
export OPENPETE_VIBRATION=0

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

BUILD_DIR=build/linux-release OUT="" ONLY="" PLANT="" KEEP=0 ARGS=()
pg_only "--game: --game= --row: --plant: --build-dir: --out: --keep" "$@" || exit 2
while [ $# -gt 0 ]; do
    case "$1" in
        --row) ONLY="$2"; shift 2 ;;
        --plant) PLANT="$2"; shift 2 ;;
        --build-dir) BUILD_DIR="$2"; shift 2 ;;
        --out) OUT="$2"; shift 2 ;;
        --keep) KEEP=1; shift ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
case "$PLANT" in ""|outer|inner|noring) ;; *) echo "[walk-filter] no plant $PLANT" >&2; exit 2 ;; esac
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 2
PG_BUILD_DIR="$BUILD_DIR"
pg_resolve "$GAME" || exit 64
[ -x "$PG_BIN" ] || { echo "[walk-filter] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[walk-filter] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[walk-filter] SKIP: PIL or numpy unavailable"; exit 64; }
# shellcheck source=scripts/lib/swrender.sh
source scripts/lib/swrender.sh
sw_render_env

MAN="$(pg_corpus_manifest "$PG_GAME" walk-filter.manifest)"
pg_manifest "$MAN" pipe
[ -n "$OUT" ] || OUT="$BUILD_DIR/walk-filter/$PG_GAME"
mkdir -p "$OUT"

# leg <row> <leg> <env ...> -- <args ...>: one capture at the row's VBL; its picture is $OUT/<row>.<leg>-vk.png, the log beside it.
leg() {
    local tag="$1.$2" flag=--screenshot-on-frame
    shift 2
    local -a PG_CAPTURE_ENV=(OPENPETE_BOUND_CENSUS=1 OPENPETE_TERRAIN_GPU_CENSUS=1
                             "OPENPETE_PIPELINE_LIBRARY=${OPENPETE_PIPELINE_LIBRARY:-0}")
    while [ "$1" != -- ]; do PG_CAPTURE_ENV+=("$1"); shift; done
    shift
    [ "$KEEP" = 1 ] && [ -s "$OUT/$tag-vk.png" ] && return
    [ "$when" = inter ] && flag=--screenshot-intermediate-on-frame
    local PG_CAPTURE_TIMEOUT=1200
    pg_capture "$OUT/$tag.log" "$OUT/$tag-vk.png" -- \
        --no-card --mute 1 --vibration 0 --renderer vk --aspect "$aspect" "${where[@]}" \
        --lod "$lod" --fog "$fog" --screenshot-native-only "$flag" "$vbl" \
        --screenshot-output "$OUT/$tag.png" --frame-limit $((vbl + 10)) "$@" ||
        { echo "[walk-filter] FAIL: $tag: run failed (log $OUT/$tag.log)"; return 1; }
}

trim() { sed 's/^[[:space:]]*//; s/[[:space:]]*$//' <<<"$1"; }

# The rows are read before the first run: a child that inherits the loop's
# stdin would eat the ones it has not reached.
mapfile -t ROWS < <(grep -vE '^[[:space:]]*(#|$)' "$MAN")
BASE=(OPENPETE_TERRAIN_CACHE_FORCE=1)
# The leg under a plant has a name of its own, so --keep never takes it for the walk's.
WALK=("${BASE[@]}" ${PLANT:+"OPENPETE_TERRAIN_WORD_PLANT=$PLANT"})
rows=0 fail=0
for line in "${ROWS[@]}"; do
    IFS='|' read -r row level pose at view kind classes <<<"$line"
    row="$(trim "$row")" level="$(trim "$level")" pose="$(trim "$pose")" kind="$(trim "$kind")"
    classes="$(trim "$classes")"
    [[ -z "$ONLY" || "$row" == *"$ONLY"* ]] || continue
    [[ "$PLANT" != noring || ",$classes," == *,ring,* ]] || continue
    read -r vbl when <<<"$at"
    read -r aspect lod fog <<<"$view"
    where=()
    [ "$level" = - ] || where+=(--skip-to-level "$level")
    [ "$pose" = - ] || where+=(--freecam-pose "$pose")
    rows=$((rows + 1))
    ok=1
    leg "$row" near-w "${BASE[@]}" -- --terrain-cache 0 --texture-filter nearest || ok=0
    leg "$row" "walk${PLANT:+-$PLANT}" "${WALK[@]}" -- --terrain-cache 0 --texture-filter bilinear || ok=0
    leg "$row" tile "${BASE[@]}" OPENPETE_TEXFILTER_NBR=0 -- --texture-filter bilinear || ok=0
    if [ "$kind" = full ]; then
        leg "$row" near-c "${BASE[@]}" -- --texture-filter nearest || ok=0
        leg "$row" full "${BASE[@]}" -- --texture-filter bilinear || ok=0
        leg "$row" reads "${BASE[@]}" OPENPETE_TERRAIN_TEXCENSUS=8 -- --texture-filter bilinear --render-paths terrain || ok=0
        leg "$row" paint "${BASE[@]}" OPENPETE_TEXFILTER=3sp -- --terrain-cache 0 --render-paths terrain || ok=0
    fi
    [ "$ok" = 1 ] &&
        python3 tests/harness/walk-filter.py "$OUT/$row" --kind "$kind" --classes "$classes" --vbl "$vbl" ${PLANT:+--plant "$PLANT"} ||
        fail=$((fail + 1))
done
[ "$rows" -gt 0 ] || { echo "[walk-filter] game=$PG_GAME verdict=VACUOUS: no row"; exit 1; }
echo "[walk-filter] game=$PG_GAME${PLANT:+ plant=$PLANT} rows=$rows fail=$fail verdict=$([ "$fail" = 0 ] && echo PASS || echo FAIL)"
[ "$fail" = 0 ]
