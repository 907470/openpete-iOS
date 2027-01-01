#!/usr/bin/env bash
# check_levelwarp_progress.sh - the in-level warp keeps the player's progress.
#
# Each row of games/<game>/corpus/levelwarp-progress.manifest replays a movie
# from games/<game>/bk2/ (its .bk2.args sidecar names the --skip-to-level
# boot) that collects gems or orbs, then fires the level warp through
# OPENPETE_LEVELWARP_TEST=<trigger>:<target>, the request path a click on the
# dev overlay's Warp button takes. The trigger counts openpete_frame (the
# state lines' frame=) and falls after the movie's last press, so the input
# is idle from the warp on.
#
# Instrument: OPENPETE_STATE_WATCH over the level number, game state and
# attract-demo words, the progress words and digests of the progress arrays
# (games/common/features/state_watch.h, the r entries):
#   Spyro 2  gems 0x800670CC, orbs 0x8006702C (the popcount of the per-level
#            masks 0x80069FD0, which the load recomputes), talismans
#            0x80067108, lives 0x8006712C, levelgems 0x8006AC04 (32 words of
#            per-level gem counts), collected 0x8006AC84 (0x400 bytes, the
#            per-level collected state), orbmask 0x80069FD0 (32 bytes),
#            Spyro's position g_Spyro 0x80069FF0.
# "pre" is the last state line before the trigger frame; "post" is the last
# state line of the run.
#
# Per row:
#   VACUOUS  the warp never started (no "leaving level" line), or pre holds
#            no progress to carry (gems and orbs both 0).
#   FAIL     no "arrived in level N" line (N the target), post not in play in
#            the target (lvl N, gs 0, demo 0), or a compared field (gems,
#            orbs, talismans, lives, levelgems, collected, orbmask) differs
#            between pre and post.
#   PASS     arrived and every compared field equal.
# Each row prints the destination level reached (the engagement line) and
# the pre and post values.
#
#   tests/harness/check_levelwarp_progress.sh [--game SLUG (default spyro-2)] [--build-dir=DIR] [--filter=NAME]
#
# Manifest fields, pipe-separated: name | bk2 | target | trigger | limit
#   bk2      the movie under games/<slug>/bk2/
#   target   the level name OPENPETE_LEVELWARP_TEST names
#   trigger  the openpete_frame at which the warp fires
#   limit    --frame-limit of the run, in VBLs
#
# Outputs under <build-dir>/levelwarp-progress/<slug>/, deleted before each
# run. Exit 0 PASS, 1 FAIL, VACUOUS or a missing manifest, 64 SKIP (binary or
# disc missing, or no watch list for the game). At most
# LEVELWARP_PROGRESS_JOBS (default 2) game processes run at once.
set -uo pipefail
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

BUILD="build/linux-release"; FILTER=""
for a in "$@"; do
    case "$a" in
        --build-dir=*) BUILD="${a#--build-dir=}";;
        --filter=*)    FILTER="${a#--filter=}";;
    esac
done
GAME="$(pg_parse_game --game spyro-2 "$@")" || exit 64
PG_BUILD_DIR="$BUILD" pg_resolve "$GAME" || exit 64
declare -A WATCH=(
    [spyro-2]="lvl=80066F90,gs=800681C8,demo=80067024,gems=800670CC,orbs=8006702C,talismans=80067108,lives=8006712C,levelgems=8006AC04:r80,collected=8006AC84:r400,orbmask=80069FD0:r20,x=80069FF0,y=80069FF4,z=80069FF8"
)
if [[ -z "${WATCH[$GAME]:-}" ]]; then
    echo "check_levelwarp_progress: SKIP (no progress watch for $GAME)"; exit 64
fi
MANIFEST="$(pg_corpus_manifest "$GAME" levelwarp-progress.manifest)"
pg_manifest "$MANIFEST" pipe
OUT="${LEVELWARP_PROGRESS_OUT:-$BUILD/levelwarp-progress/$GAME}"
JOBS="${LEVELWARP_PROGRESS_JOBS:-2}"
BK2_DIR="games/$GAME/bk2"

if [[ ! -x "$PG_BIN" || ! -f "$PG_DISC" ]]; then
    echo "check_levelwarp_progress: SKIP ($PG_BIN or $PG_DISC missing)"; exit 64
fi

mkdir -p "$OUT"
rm -f "${OUT:?}"/*.log "${OUT:?}"/*.rc

NAMES=(); MOVIES=(); TARGETS=(); TRIGGERS=(); LIMITS=()
while IFS='|' read -r name movie target trigger limit; do
    name="${name//[[:space:]]/}"
    [[ -z "$name" || "$name" == \#* ]] && continue
    [[ -n "$FILTER" && "$name" != "$FILTER" ]] && continue
    NAMES+=("$name"); MOVIES+=("${movie//[[:space:]]/}")
    TARGETS+=("${target//[[:space:]]/}"); TRIGGERS+=("${trigger//[[:space:]]/}")
    LIMITS+=("${limit//[[:space:]]/}")
done < "$MANIFEST"
if (( ${#NAMES[@]} == 0 )); then
    echo "check_levelwarp_progress: FAIL (no rows in $MANIFEST${FILTER:+ matching $FILTER})"; exit 1
fi

# run I: one headless replay of row I with the warp armed; log and exit code under $OUT.
run() {
    local i="$1" tag="${NAMES[$1]}" rc
    local -a PG_CAPTURE_ENV=(
        "OPENPETE_LEVELWARP_TEST=${TRIGGERS[$i]}:${TARGETS[$i]}"
        "OPENPETE_STATE_WATCH=${WATCH[$GAME]}")
    PG_CAPTURE_TIMEOUT=900 pg_capture "$OUT/$tag.log" "" -- \
        --renderer vk --aspect 4:3 --lod original --no-card --mute 1 --input-lock \
        --bk2 "$BK2_DIR/${MOVIES[$i]}" --frame-limit "${LIMITS[$i]}"
    rc=$?
    echo "$rc" >"$OUT/$tag.rc"
}

running=0
for i in "${!NAMES[@]}"; do
    run "$i" &
    running=$((running + 1))
    if (( running >= JOBS )); then wait -n; running=$((running - 1)); fi
done
wait

# classify: one line per row, "<VERDICT> <name>: <detail>".
CLASSIFY="$(cat <<'EOF'
import os, re, sys
out, specs = sys.argv[1], sys.argv[2:]
COMPARED = ("gems", "orbs", "talismans", "lives", "levelgems", "collected", "orbmask")
SHOWN = ("lvl", "gems", "orbs", "talismans", "lives", "levelgems", "collected", "x", "y", "z")
def show(s):
    return " ".join(f"{k}={s.get(k)}" for k in SHOWN)
for spec in specs:
    name, trigger = spec.split(":")
    trigger = int(trigger)
    try:
        log = open(os.path.join(out, name + ".log"), errors="replace").read()
        rc = open(os.path.join(out, name + ".rc")).read().strip()
    except OSError:
        print(f"FAIL {name}: no output"); continue
    states = []
    for line in log.splitlines():
        if not line.startswith("[state] "): continue
        f = dict(kv.split("=", 1) for kv in line.split()[1:])
        states.append({k: int(v) for k, v in f.items()})
    m = re.search(r"levelwarp: harness: warp to level (\d+)", log)
    target = int(m.group(1)) if m else None
    before = [s for s in states if s["frame"] < trigger]
    pre = before[-1] if before else None
    post = states[-1] if states else None
    if target is None or "levelwarp: leaving level" not in log or pre is None:
        print(f"VACUOUS {name}: the warp never started"); continue
    if pre["gems"] == 0 and pre["orbs"] == 0:
        print(f"VACUOUS {name}: no progress before the warp; pre {show(pre)}"); continue
    a = re.search(rf"levelwarp: arrived in level {target} at vbl=(\d+)", log)
    print(f"  {name}: warp from level {pre['lvl']} to {target}; destination level "
          f"reached {post['lvl']}{', arrival vbl ' + a.group(1) if a else ', no arrival line'}")
    print(f"    pre  {show(pre)}")
    print(f"    post {show(post)}")
    why = []
    if rc != "0": why.append(f"exit {rc}")
    if not a: why.append("no arrival line")
    if (post["lvl"], post["gs"], post["demo"]) != (target, 0, 0):
        why.append(f"not in play in level {target} (lvl {post['lvl']} gs {post['gs']} demo {post['demo']})")
    why += [f"{k} {pre[k]} -> {post[k]}" for k in COMPARED if pre[k] != post[k]]
    print(f"FAIL {name}: {'; '.join(why)}" if why else f"PASS {name}: progress kept")
EOF
)"
SPECS=()
for i in "${!NAMES[@]}"; do SPECS+=("${NAMES[$i]}:${TRIGGERS[$i]}"); done
# A row without a PASS line counts as failed: one that CLASSIFY died on has none.
RESULT="$(python3 -c "$CLASSIFY" "$OUT" "${SPECS[@]}")"
echo "$RESULT"
fails=$(( ${#NAMES[@]} - $(grep -c '^PASS ' <<<"$RESULT") ))
if (( fails )); then
    echo "check_levelwarp_progress: FAIL ($fails of ${#NAMES[@]} rows, $GAME)"; exit 1
fi
echo "check_levelwarp_progress: PASS (${#NAMES[@]} rows, $GAME)"
