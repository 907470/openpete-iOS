#!/usr/bin/env bash
# The capture helper and four harnesses on it refuse a failed run: no game, a
# stand-in program in its place (OPENPETE_BIN, OPENPETE_DISC).
#
# A harness that reads a picture without asking how its run ended can judge the
# picture of an earlier run. The stand-in ends in one of these ways:
#   exit42   exit 42, no picture
#   shot42   the picture, then exit 42
#   noline   the picture and a log without the renderer's bound-words line
#   silent   the picture and an empty log
#   whole    the picture and the line: the control, a run to accept
#   two      as whole with a second picture beside the first
# pg_capture (scripts/lib/game.sh) must refuse the first four and accept whole.
# It must also accept noline from a run that owes no line: one without a native
# picture, one that leaves at --halt-at-pc, and one of a program that does not
# hold the line's text at all.
# check_material_fog.sh, check_material_solid.sh, check_terrain_odd_tile.sh and
# check_texel_bound.sh must each exit 1 on exit42, shot42 and noline over an --out directory that
# holds pictures under every name they read, and say that a run failed; the
# fog harness must refuse two as well.
#
# Usage: tests/harness/check_capture_selftest.sh
# Exit: 0 pass, 1 failures, 2 an argument, 64 skip (no PIL).
set -uo pipefail
[[ $# -eq 0 ]] || { echo "[capture] unknown argument $1" >&2; exit 2; }

cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
python3 -c "import PIL, numpy" 2>/dev/null || { echo "[capture] SKIP: PIL or numpy unavailable"; exit 64; }

WORK="${TMPDIR:-/tmp}/openpete-capture-selftest.$$"
mkdir -p "$WORK/used"
trap 'rm -rf "${WORK:?}"; op_sandbox_cleanup' EXIT
fail=0
ok()  { echo "[capture]   PASS: $*"; }
bad() { echo "[capture]   FAIL: $*"; fail=1; }

: > "$WORK/disc"
python3 -c 'import sys; from PIL import Image; Image.new("RGB", (64, 48), (40, 80, 120)).save(sys.argv[1])' "$WORK/one.png"
cat > "$WORK/game" <<'SH'
#!/usr/bin/env bash
out="" prev=""
for a in "$@"; do [ "$prev" = --screenshot-output ] && out="${a%.png}"; prev="$a"; done
[ "$STANDIN" = exit42 ] && exit 42
[ -n "$out" ] && cp "$STANDIN_PICTURE" "$out-vk.png"
[ "$STANDIN" = two ] && cp "$STANDIN_PICTURE" "$out-2-vk.png"
case "$STANDIN" in
    shot42) exit 42 ;;
    noline) echo "exit: last openpete_frame=1" >&2 ;;
    whole|two) echo "bound-words: presents=0 verts=0 models_filter=0" >&2 ;;
esac
exit 0
SH
sed '/bound-words/d' "$WORK/game" > "$WORK/older"
chmod +x "$WORK/game" "$WORK/older"
export STANDIN_PICTURE="$WORK/one.png" OPENPETE_BIN="$WORK/game" OPENPETE_DISC="$WORK/disc"
# The stand-ins use no memory: one claim of 1 MiB, granted at once, covers them all, and none waits as a game does.
CJ_BUDGET_MIB=1000000 op_mem_claim 1 "a stand-in" || exit $?

# one <want 0|1> <what> <stand-in's end> <outputs> [run args...]: one pg_capture, its verdict against want.
one() {
    local want="$1" what="$2" rc=0; export STANDIN="$3"
    local outs="$4"; shift 4
    pg_capture "$WORK/one.log" "$outs" -- "$@" 2> "$WORK/one.err" || rc=1
    if [ "$rc" = "$want" ]; then ok "pg_capture, $what: $([ "$rc" = 0 ] && echo accepted || echo refused)"
    else bad "pg_capture, $what: $([ "$rc" = 0 ] && echo accepted || echo refused)"; sed 's/^/[capture]     /' "$WORK/one.err"; fi
}
pg_resolve spyro-1
shot=(--screenshot-on-frame 1 --screenshot-output "$WORK/p.png")
one 0 "a whole run" whole "$WORK/p-vk.png" "${shot[@]}"
one 1 "exit 42 without a picture" exit42 "$WORK/p-vk.png" "${shot[@]}"
one 1 "exit 42 after the picture" shot42 "$WORK/p-vk.png" "${shot[@]}"
one 1 "no bound-words line" noline "$WORK/p-vk.png" "${shot[@]}"
one 1 "an empty log" silent "$WORK/p-vk.png" "${shot[@]}"
PG_CAPTURE_ENV=(OPENPETE_HEADLESS_NATIVE=1)
one 1 "no line, native renderer armed without a picture" noline ""
unset PG_CAPTURE_ENV
one 0 "no line, no native picture asked for" noline ""
one 0 "no line, a run that leaves at --halt-at-pc" noline "$WORK/p-vk.png" "${shot[@]}" --halt-at-pc 0x80010000
PG_BIN="$WORK/older"
one 0 "no line, a program that predates it" noline "$WORK/p-vk.png" "${shot[@]}"

# used <names...>: fill the --out directory with a picture and a log of an earlier run per name.
used() {
    local n
    rm -rf "${WORK:?}/used"
    mkdir -p "$WORK/used"
    for n in "$@"; do
        cp "$WORK/one.png" "$WORK/used/$n-vk.png"
        cp "$WORK/one.png" "$WORK/used/$n-2600-vk.png"
        cp "$WORK/one.png" "$WORK/used/$n.png"
        echo "bound-words: presents=0 verts=0 models_filter=0" > "$WORK/used/$n.log"
    done
}
# harness <script> <game> <ends> <names...>: the harness must fail on each end, by its run and not by its judge.
harness() {
    local h="$1" g="$2" ends="$3" e rc; shift 3
    for e in $ends; do
        used "$@"
        STANDIN="$e" "tests/harness/$h" --game "$g" --out "$WORK/used" > "$WORK/h.log" 2>&1
        rc=$?
        if [ "$rc" = 1 ] && grep -qE "FAIL: .*(run failed|pictures, not one)" "$WORK/h.log" && ! grep -q " PASS" "$WORK/h.log"; then
            ok "$h, $e over a used directory: exit 1"
        else
            bad "$h, $e over a used directory: exit $rc"; tail -4 "$WORK/h.log" | sed 's/^/[capture]     /'
        fi
    done
}
harness check_material_fog.sh spyro-2 "exit42 shot42 noline two" spyro-2-{stock,base,modulate,stockC,flatC,stockF,baseF,modulateF,hardF}
harness check_material_solid.sh spyro-2 "exit42 shot42 noline" {terrain,model}-{add,avg}-{solid,holes}-{nearest,bilinear} \
    shadow-{stock,frag}-{classic,high,filter} shadow-vert-{classic,high} shadow-{gone,key}
harness check_terrain_odd_tile.sh spyro-1 "exit42 shot42 noline" plain smooth odd oddf mark area
harness check_texel_bound.sh spyro-3 "exit42 shot42 noline" bound behind hard free
[ "$fail" = 0 ] && echo "[capture] PASS" || echo "[capture] FAIL"
exit "$fail"
