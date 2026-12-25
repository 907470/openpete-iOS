#!/usr/bin/env bash
# pipe_keys.sh BINDIR OUTDIR GAME LEVEL [VAR=VAL...] - one cold-cache cache-forced run
# with the boot precompile forced and OPENPETE_PIPE_CENSUS=2 (pipe-key lines in
# OUTDIR/run.log, the pipeline cache with its key manifest in OUTDIR/cache),
# inside the lock CAP_LOCK names, under nice; KEYS_DEST, when set, receives a
# copy of OUTDIR. OUTDIR lies outside the real data directory.
set -u
BINDIR="$1"; OUT="$2"; GAME="$3"; LEVEL="$4"; shift 4
declare -A DISC=([spyro-1]=games/spyro-1/spyro-1/build/SCUS-94228.cue
                 [spyro-2]=games/spyro-2/spyro-2/build/SCUS-94425.cue
                 [spyro-3]=games/spyro-3/spyro-3/build/SCUS-94467.cue)
rm -rf -- "${OUT:?}"; mkdir -p "$OUT/cache"
export OPENPETE_SANDBOX_CACHE="$OUT/cache"
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
cd "$TF_REPO" || exit 1
mkdir -p "$TF_OUT"
LOCK="${CAP_LOCK:-$TF_OUT/game.lock}"   # one process per lock
source scripts/lib/swrender.sh
sw_render_env
while (( $(free -g | awk '/^Mem:/ {print $7}') < 5 )); do sleep 120; done
root="$(op_sandbox_run_root)" || exit 1
# The claim is taken inside the lock: a run that waits for the lock holds none.
flock "$LOCK" scripts/lib/mem_claim.sh env OPENPETE_SANDBOX="$root" OPENPETE_VIBRATION=0 OPENPETE_TERRAIN_CACHE_FORCE=1 \
  OPENPETE_PRECOMPILE_FORCE=1 OPENPETE_PIPE_CENSUS=2 "$@" \
  timeout -k 10 1500 nice -n 10 "$BINDIR/openpete" --game "$GAME" --headless --no-config \
  --vibration 0 --disc "${DISC[$GAME]}" --disc-cache 0 --renderer vk --mute 1 --no-card \
  --lod original --skip-to-level "$LEVEL" --screenshot-native-only --screenshot-on-frame 1900 \
  --screenshot-output "$OUT/shot__{n}.png" --frame-limit 1910 >"$OUT/run.log" 2>&1
echo "rc=$?" >"$OUT/rc.txt"
rm -rf -- "${root:?}"
# Keep the log and the cache manifest beside the harness (a sandboxed run
# refuses outputs inside the real data directory, so OUT lies in scratch).
if [[ -n "${KEYS_DEST:-}" ]]; then mkdir -p "$KEYS_DEST" && cp -a "$OUT"/. "$KEYS_DEST"/; fi
n=$(grep -c 'pipe-key:' "$OUT/run.log")
echo "keys $OUT: pipe-key lines=$n $(cat "$OUT/rc.txt")"
[[ $n -gt 0 ]]
