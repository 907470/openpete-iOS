#!/usr/bin/env bash
# check_scene_identity.sh - two builds extract byte-identical in-between scenes.
#
# A change to the scene extraction that is meant to change no picture (a
# faster sky, a cheaper read path, an emit that builds in place) is proved by
# comparing the scenes, not the pixels: every stored triangle, in scene
# order, with every field the compose reads. A rendered difference of one
# triangle among thousands can sit under another and leave no pixel, while a
# stored-byte difference is a different scene whether or not it shows.
#
# Instrument: OPENPETE_SCENE_SIG=1 prints one [scene-sig] line per
# intermediate capture; its raw field is the FNV-1a hash of the scene's stored
# triangles in order, n the triangle count, S the sky triangles and A the
# actor triangles. Each row replays one boot under both binaries with the same
# --screenshot-intermediate-on-frame keys and OPENPETE_INTERMEDIATE_ALPHA, at
# each thread count asked for.
#
# Pass criterion, per row and thread count: the two runs print the same
# number of [scene-sig] lines, one per key, and the lines' n and raw agree.
# VACUOUS (a failure) when a run prints no line, or when the row's `needs`
# category (S or A) has no triangle in any of its scenes: a row whose purpose
# is a sky crossing the near plane must hold sky. --control runs the second
# binary at another alpha (0.5625 against 0.5), so every row must FAIL: the
# comparison is shown able to see a difference.
#
# Input: games/<slug>/corpus/scene-identity.manifest, rows
#   <name> | <needs> | <keys> | <pose> | <launch>
# <keys> is a comma list of feed keys (at most 64), <needs> is S, A or -,
# <pose> a --freecam-pose value or -, and <launch> the row's arguments,
# whitespace-separated (KEY=VALUE tokens are environment entries).
#
# Verdict line per row and thread count:
#   [scene-identity] game=<g> row=<r> threads=<t> scenes=<n> differ=<n> verdict=PASS|FAIL|VACUOUS
#
# Usage: tests/harness/check_scene_identity.sh --against BIN [--game SLUG]
#            [--threads 1,8] [--row NAME] [--control] [--build-dir=DIR]
# BIN is the reference build's executable (for example the default branch's);
# the build under test is the build directory's. Exit 0 PASS, 1 FAIL or
# VACUOUS or a missing manifest, 64 SKIP (a binary or the disc missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh

AGAINST="" THREADS="1,8" ONLY="" CONTROL=0
args=("$@")
for ((i = 0; i < ${#args[@]}; i++)); do
    case "${args[$i]}" in
        --against) AGAINST="${args[$((i + 1))]:-}";;
        --against=*) AGAINST="${args[$i]#--against=}";;
        --threads) THREADS="${args[$((i + 1))]:-}";;
        --row) ONLY="${args[$((i + 1))]:-}";;
        --control) CONTROL=1;;
        --build-dir=*) PG_BUILD_DIR="${args[$i]#--build-dir=}";;
    esac
done

GAME="$(pg_parse_game "$@")" || exit 64
pg_resolve "$GAME"
MANIFEST="$(pg_corpus_manifest "$GAME" scene-identity.manifest)"
pg_manifest "$MANIFEST" pipe
[[ -n "$AGAINST" && -x "$AGAINST" && -x "$PG_BIN" && -f "$PG_DISC" ]] ||
    { echo "scene-identity: SKIP (--against binary, build binary or disc missing)"; exit 64; }
TEST_BIN="$PG_BIN"

OUT="${PG_BUILD_DIR:-build/linux-release}/scene-identity/$GAME"
mkdir -p "$OUT"

# One run of one binary over a row's keys; the [scene-sig] lines go to LOG.
run_leg() {   # bin log alpha threads
    local bin="$1" log="$2" alpha="$3" th="$4"
    PG_BIN="$bin"
    PG_CAPTURE_ENV=(OPENPETE_SCENE_SIG=1 OPENPETE_INTERMEDIATE_ALPHA="$alpha" OPENPETE_TERRAIN_CACHE_FORCE=1 "${ROW_ENV[@]}")
    PG_CAPTURE_TIMEOUT=1800
    pg_capture "$log" "" -- --renderer vk --mute 1 --no-card --screenshot-native-only \
        --screenshot-intermediate-on-frame "$KEYS" --screenshot-output "$OUT/shot__{n}.png" \
        --frame-limit $((LAST + 3)) --extract-threads "$th" "${ROW_ARGS[@]}"
    local rc=$?
    rm -f "$OUT"/shot__*
    return $rc
}

fail=0 rows=0
while IFS= read -r line; do
    line="${line%%#*}"
    [[ -n "${line// /}" ]] || continue
    IFS='|' read -r name needs KEYS pose launch <<<"$line"
    name="${name// /}"; needs="${needs// /}"; KEYS="${KEYS// /}"
    [[ -z "$ONLY" || "$ONLY" == "$name" ]] || continue
    ROW_ENV=() ROW_ARGS=()
    for tok in $launch; do
        if [[ "$tok" =~ ^[A-Z_][A-Z0-9_]*= ]]; then ROW_ENV+=("$tok"); else ROW_ARGS+=("$tok"); fi
    done
    pose="$(echo "$pose" | sed 's/^ *//; s/ *$//')"
    [[ "$pose" == "-" || -z "$pose" ]] || ROW_ARGS+=(--freecam-pose "$pose")
    LAST="${KEYS##*,}"
    rows=$((rows + 1))
    IFS=',' read -ra ths <<<"$THREADS"
    for th in "${ths[@]}"; do
        a="$OUT/$name.t$th.ref.log" b="$OUT/$name.t$th.test.log"
        run_leg "$AGAINST" "$a" 0.5 "$th" || { echo "[scene-identity] row=$name threads=$th reference run failed"; fail=1; continue; }
        if (( CONTROL )); then run_leg "$AGAINST" "$b" 0.5625 "$th"; else run_leg "$TEST_BIN" "$b" 0.5 "$th"; fi ||
            { echo "[scene-identity] row=$name threads=$th test run failed"; fail=1; continue; }
        python3 - "$GAME" "$name" "$th" "$needs" "$a" "$b" <<'PYEOF' || fail=1
import re, sys
game, row, th, needs, la, lb = sys.argv[1:]
def sigs(path):
    out = []
    for ln in open(path, errors="replace"):
        if ln.startswith("[scene-sig] ") and " leg=inter " in ln:
            f = dict(p.split("=", 1) for p in ln.split()[1:] if "=" in p)
            out.append(f)
    return out
a, b = sigs(la), sigs(lb)
differ = sum(1 for x, y in zip(a, b) if (x["n"], x["raw"]) != (y["n"], y["raw"])) + abs(len(a) - len(b))
held = needs in ("S", "A") and any(int(x.get(needs, "0")) > 0 for x in a)
head = "[scene-identity] game=%s row=%s threads=%s scenes=%d/%d differ=%d" % (game, row, th, len(a), len(b), differ)
if not a or not b or (needs in ("S", "A") and not held):
    print(head + " verdict=VACUOUS (%s)" % ("no scene" if not a or not b else "no %s triangle" % needs))
    sys.exit(1)
print(head + " verdict=%s" % ("FAIL" if differ else "PASS"))
sys.exit(1 if differ else 0)
PYEOF
    done
done <"$MANIFEST"
(( rows )) || { echo "scene-identity: FAIL ($MANIFEST has no rows${ONLY:+ named $ONLY})"; exit 1; }
exit $fail
