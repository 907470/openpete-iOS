#!/usr/bin/env bash
# A texel filter for each kind of surface draws, on every surface, what the runs
# that filter one kind alone draw there.
#
# OPENPETE_FILTER_CHANNELS names a filter for each channel (nr_filter_plan.h).
# Every leg is one headless run to the same captures; the game is the same to
# the byte, so pictures compare pixel by pixel.
# Legs of a view:
#   near, on     nearest and bilinear, by the setting, and `free`, the
#                harness filter 3sf, by the table any:3sf
#   terrain ...  bilinear on that channel alone, one leg each of the seven
#   mixa, mixb   four channels bilinear and the other three, one the
#                complement of the other
#   mixc         three filters at once: 4ib on the terrain, 3sf on Spyro and
#                the flame, bilinear on mobys and particles, the rest nearest
#   ground4      4ib on the terrain alone, whose pipelines mixc may have
#   whole        bilinear on every channel but the tracer, which no full view has:
#                a mix whose picture is that of `on`
#   shared       mixa with every second moby tagged as a particle
#                (OPENPETE_FILTER_TAG_PLANT=1), so that mobys of one class share
#                a material across two filters, which no scene of the demos does
# A view for one channel, one the full view has little or nothing of, has the
# legs near, on, that channel, mixa and mixb, and no judgement of the mix's
# pixels.
#
# Pass, for each view:
#   channels  a channel alone changes at least MIN pixels where the table below
#             says that it has texels in the view, and none where it has not.
#   pixels    a pixel of mixa or mixb where no leg of a filtered channel differs
#             from near equals near; where one does, it equals that leg; where
#             several do, blended layers lie over one another, and it equals
#             near + the sum of their differences within 2 of 255 a colour.
#             Where layers pass 255, or 0, the sum is not known: a pixel that
#             does in one or two colours is judged by the rest, at most 1 in 1000
#             of the pixels a mix changes; one that does in all three is judged
#             by nothing, at most 32 of them.
#             A layer that passes 255 beneath one that subtracts leaves no 255 to
#             see, and the pixel would count as wrong: Spyro 3's flame view has
#             some at VBL 1669, 1677 and 1681. With OPENPETE_SCENE_DROP_BLEND=3
#             their colour stands at 255, with =2 the sum holds. No capture that
#             is judged by its layers has such a pixel.
#             The shares are of a view: Spyro 3's VBL 1645 has 7 of 5363 judged
#             by the rest in mixb, more than 1 in 1000 had it no other capture.
#   whole     equals `on` at every pixel, also at the view's captures for it
#             alone, where flame and particles lie over one another in at least
#             MIN pixels. mixa and mixb filter one of the two each, and mixc is
#             not judged by pixels: no other leg judges both filtered.
#   counts    the triangles each channel drew through each filter, read back
#             from the pipeline bound, are the table's and, summed, the same in
#             every leg, as is the number of the ground's runs; no textured
#             triangle is without a channel. `shared` has triangles of both kinds.
#   ground    it was baked, and a leg that filters it drew runs of retained
#             ground; with --walked neither is so.
#   pipelines a mix makes no pipeline that near, on, free and ground4 do not; the
#             terrain's of a leg with sharp ground are those of near, and its
#             ground is baked as often.
#   table     the retained ground's neighbour table is built in a leg that
#             filters the ground, and with sharp ground as often as in near.
#
# Usage: tests/harness/check_filter_mix.sh [--game SLUG] [--walked] [--out DIR] [--leg-only]
#   --walked    terrain cache off: the ground is drawn by the scene's pipelines
#   --leg-only  judge the captures DIR holds already
# Exit: 0 pass, 1 failures, 64 skip (no binary, disc or PIL, or another game).
set -uo pipefail

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

OUT="" RUN=1 WALKED=0 GROUND=cached ARGS=()
pg_only "--game: --game= --out: --leg-only --walked" "$@" || exit 2
while [ $# -gt 0 ]; do
    case "$1" in
        --out) OUT="$2"; shift 2 ;;
        --leg-only) RUN=0; shift ;;
        --walked) WALKED=1 GROUND=walked; shift ;;
        *) ARGS+=("$1"); shift ;;
    esac
done
GAME="$(pg_parse_game "${ARGS[@]+"${ARGS[@]}"}")" || exit 2
pg_resolve "$GAME"
# view|captures|full, or the one channel it is for|the channels with texels in
# it, one with too few to ask for by a ?, one asked for at one capture by @VBL
# |captures for `whole` alone, with the flame under or over particles
case "$GAME" in
    spyro-1) VIEWS="flame|1782,1826|full|terrain moby player flame particle shadow?
artisans-bridge|1986|shadow|shadow" ;;
    spyro-2) VIEWS="shady-oasis-flame|1421,1897|full|terrain moby player flame particle shadow
attract|14575|tracer|tracer" ;;
    spyro-3) VIEWS="crystal-islands-flame|1645,1685|full|terrain moby player flame@1645 particle@1685 shadow?|1669
sheilas-alp-sheila-water-invisible|5105|shadow|shadow
attract|5074|tracer|tracer" ;;
    *) echo "[filter-mix] SKIP: no view for $GAME"; exit 64 ;;
esac
[ -x "$PG_BIN" ] || { echo "[filter-mix] SKIP: no binary at $PG_BIN"; exit 64; }
[ -f "$PG_DISC" ] || { echo "[filter-mix] SKIP: no disc at $PG_DISC"; exit 64; }
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[filter-mix] SKIP: PIL or numpy unavailable"; exit 64; }

WORK="${OUT:-${TMPDIR:-/tmp}/openpete-filter-mix.$$}"
mkdir -p "$WORK"
[ -n "$OUT" ] || trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
fail=0

MIXA=terrain:bilinear,moby:nearest,player:bilinear,flame:nearest,particle:bilinear,shadow:nearest,tracer:bilinear
MIXB=terrain:nearest,moby:bilinear,player:nearest,flame:bilinear,particle:nearest,shadow:bilinear,tracer:nearest
WHOLE=terrain:bilinear,moby:bilinear,player:bilinear,flame:bilinear,particle:bilinear,shadow:bilinear,tracer:nearest
MIXC=terrain:4ib,moby:bilinear,player:3sf,flame:3sf,particle:bilinear

# leg <view> <captures> <tag> <filter> [env]: the captures at
# $WORK/<view>.<tag>.<VBL>-vk.png, the log at $WORK/<view>.<tag>.log.
leg() {
    local view="$1" caps="$2" tag="$3" filter="$4" last="${2##*,}" out="$WORK/$1.$3"
    shift 4
    local -a movie=() extra=() cache=() PG_CAPTURE_ENV=(OPENPETE_PIPE_CENSUS=2 OPENPETE_TEXFILTER_NBR_CENSUS=1 "$@")
    local PG_CAPTURE_TIMEOUT=1500
    if [ "$view" != attract ]; then
        movie=(--bk2 "$PG_BK2_DIR/$view.bk2")
        if [ -f "$PG_BK2_DIR/$view.bk2.args" ]; then
            mapfile -t extra < <(python3 -c 'import shlex, sys; print("\n".join(shlex.split(open(sys.argv[1]).read(), comments=True)))' \
                                 "$PG_BK2_DIR/$view.bk2.args")
            movie+=("${extra[@]}")
        fi
    fi
    if [ "$WALKED" = 1 ]; then cache=(--terrain-cache 0); else PG_CAPTURE_ENV+=(OPENPETE_TERRAIN_CACHE_FORCE=1); fi
    rm -f "$out".*-vk.png "$out.log"
    pg_capture "$out.log" "$out.$last-vk.png" -- \
        --renderer vk --mute 1 --vibration 0 --no-card "${movie[@]}" --lod extended --aspect 4:3 \
        --texture-filter "$filter" "${cache[@]}" --screenshot-native-only --screenshot-on-frame "$caps" \
        --screenshot-output "$out.{n}.png" --frame-limit $((last + 2)) ||
        { echo "[filter-mix] FAIL: $view $tag: run failed (log $out.log)"; fail=1; }
}
CHANNELS="terrain moby player flame particle shadow tracer"
if [ "$RUN" = 1 ]; then
    while IFS='|' read -r view caps legs _ over; do
        [ -z "$over" ] || caps="$(tr , '\n' <<< "$caps,$over" | sort -n | paste -sd,)"
        leg "$view" "$caps" near nearest
        leg "$view" "$caps" on bilinear
        leg "$view" "$caps" mixa nearest "OPENPETE_FILTER_CHANNELS=$MIXA"
        leg "$view" "$caps" mixb nearest "OPENPETE_FILTER_CHANNELS=$MIXB"
        if [ "$legs" != full ]; then
            leg "$view" "$caps" "$legs" nearest "OPENPETE_FILTER_CHANNELS=$legs:bilinear"
            continue
        fi
        for c in $CHANNELS; do leg "$view" "$caps" "$c" nearest "OPENPETE_FILTER_CHANNELS=$c:bilinear"; done
        leg "$view" "$caps" free nearest OPENPETE_FILTER_CHANNELS=any:3sf
        leg "$view" "$caps" ground4 nearest OPENPETE_FILTER_CHANNELS=terrain:4ib
        leg "$view" "$caps" whole nearest "OPENPETE_FILTER_CHANNELS=$WHOLE"
        leg "$view" "$caps" mixc nearest "OPENPETE_FILTER_CHANNELS=$MIXC"
        leg "$view" "$caps" shared nearest "OPENPETE_FILTER_CHANNELS=$MIXA" OPENPETE_FILTER_TAG_PLANT=1
    done <<< "$VIEWS"
fi
[ "$fail" = 0 ] || exit 1

python3 tests/harness/filter_mix.py "$WORK" "$MIXA" "$MIXB" "$MIXC" "$WHOLE" "$GROUND" <<< "$VIEWS" || fail=1
[ "$fail" = 0 ] && echo "[filter-mix] $GAME PASS" || echo "[filter-mix] $GAME FAIL"
exit "$fail"
