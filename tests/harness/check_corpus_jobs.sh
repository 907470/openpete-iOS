#!/usr/bin/env bash
#
# check_corpus_jobs.sh - the corpus memory admission
# (scripts/lib/corpus_jobs_default.sh), without a game process.
#
# Classification: cj_leg_mib prices a leg from its game, --lod and the
# launch tokens that follow it (a later --lod, --lod=, --no-lod; the last
# OPENPETE_TERRAIN_CACHE_FORCE among the environment and the tokens), and
# falls back to the class's dearest game for an unknown game and to
# CJ_LEG_PEAK_MIB for an unknown LOD mode.
#
# Admission: jobs of known prices are queued through cj_admit under a budget
# and a core cap. The queue appends a start line when cj_admit returns and
# each job appends an end line as its last act, to one log whose line order is
# the order of the events: a job is running at least from its start line to
# its end line, so a start that waited for a job's exit follows that job's end
# line. No clock is read, since the wall clock can step backwards during the
# run. Replaying the log proves that the running prices never summed past the
# budget (a lone job excepted), that the core cap held, that two or more jobs
# ran at once (the queue was not serialised) and that memory held a start back
# (engagement). A job ends only when an admission blocks, never on a clock.
#
# Two runs: two shells with one MemAvailable reading each queue a leg that
# fits the budget alone; the second waits, passing the timing gate, until the
# first's leg ends, and a run that starts beside a running leg takes the
# budget read before it.
#
# Environment: a golden gate keeps the name of the claims directory.
#
# Exit 0 pass, 1 fail.
set -u
cd "$(dirname "${BASH_SOURCE[0]}")/../.." || exit 1
# shellcheck source=scripts/lib/corpus_jobs_default.sh
source scripts/lib/corpus_jobs_default.sh

fail=0
expect() {  # label want got
    if [[ "$2" == "$3" ]]; then echo "  ok   $1 = $3"
    else echo "  FAIL $1: want $2, got $3"; fail=1; fi
}

echo "[corpus-jobs] classification"
unset OPENPETE_TERRAIN_CACHE_FORCE CJ_CLAIM CJ_CLAIMS_DIR
# Distinct synthetic prices, so every class and game is told apart whatever
# the measured table holds.
CJ_PEAK_MIB=(
    [spyro-1:original:walk]=11 [spyro-1:extended:walk]=12
    [spyro-1:original:cache]=13 [spyro-1:extended:cache]=14
    [spyro-2:original:walk]=21 [spyro-2:extended:walk]=22
    [spyro-2:original:cache]=23 [spyro-2:extended:cache]=24
    [spyro-3:original:walk]=31 [spyro-3:extended:walk]=32
    [spyro-3:original:cache]=33 [spyro-3:extended:cache]=34
)
CJ_LEG_PEAK_MIB=99
w1="${CJ_PEAK_MIB[spyro-1:original:walk]}" x1="${CJ_PEAK_MIB[spyro-1:extended:walk]}"
c1="${CJ_PEAK_MIB[spyro-1:original:cache]}" xc1="${CJ_PEAK_MIB[spyro-1:extended:cache]}"
expect "original, no tokens" "$w1" "$(cj_leg_mib spyro-1 original "")"
expect "extended, no tokens" "$x1" "$(cj_leg_mib spyro-1 extended "")"
expect "row forces the cache" "$c1" "$(cj_leg_mib spyro-1 original "--no-card OPENPETE_TERRAIN_CACHE_FORCE=1 OPENPETE_TC_BAKE_BUDGET_US=off")"
expect "force=0 is the walk" "$w1" "$(cj_leg_mib spyro-1 original "OPENPETE_TERRAIN_CACHE_FORCE=0")"
expect "force empty is the walk" "$w1" "$(cj_leg_mib spyro-1 original "OPENPETE_TERRAIN_CACHE_FORCE=")"
expect "row --lod extended" "$x1" "$(cj_leg_mib spyro-1 original "--skip-to-level artisans --lod extended")"
expect "row --lod=extended" "$x1" "$(cj_leg_mib spyro-1 original "--lod=extended")"
expect "row --no-lod" "$xc1" "$(cj_leg_mib spyro-1 original "--no-lod OPENPETE_TERRAIN_CACHE_FORCE=yes")"
expect "row name ignored" "$w1" "$(cj_leg_mib spyro-1 original "docs:tcforce@lodext")"
expect "environment forces" "$c1" "$(OPENPETE_TERRAIN_CACHE_FORCE=1 cj_leg_mib spyro-1 original "")"
expect "row overrides environment" "$w1" "$(OPENPETE_TERRAIN_CACHE_FORCE=1 cj_leg_mib spyro-1 original "OPENPETE_TERRAIN_CACHE_FORCE=0")"
expect "game keys the price" 22 "$(cj_leg_mib spyro-2 extended "")"
expect "unknown game: dearest game" 34 "$(cj_leg_mib spyro-9 extended "OPENPETE_TERRAIN_CACHE_FORCE=1")"
expect "unknown LOD: dearest class" "$CJ_LEG_PEAK_MIB" "$(cj_leg_mib spyro-1 sideways "")"
expect "budget" 6144 "$(cj_mem_budget_mib $(( 8 * 1024 * 1024 )))"
expect "budget floor" 0 "$(cj_mem_budget_mib 1024)"

echo "[corpus-jobs] admission"
dir="$(mktemp -d -t check-corpus-jobs.XXXXXX)"
trap 'rm -rf "${dir:?}"' EXIT
export OPENPETE_BENCH_DIR="$dir/bench"
log="$dir/log"
CORPUS_JOBS=3 CJ_BUDGET_MIB=1000
job() {  # index mib
    until [[ -e "$dir/end.$1" ]]; do sleep 0.02; done
    echo "end $2" >>"$log"
}
# Every blocked admission ends the oldest running job, and nothing else ends
# one, so the starts held back do not depend on how fast this shell runs.
eval "_cj_wait_real() $(declare -f _cj_pause | tail -n +2)"   # the library's body under another name
ended=0
_cj_pause() {
    ended=$((ended + 1))
    touch "$dir/end.$ended"
    _cj_wait_real "$@"
}
# The last five fit the budget together, so only the core cap holds them.
k=0
for mib in 600 300 600 300 100 900 100 100 1500 200 100 100 100 100; do
    cj_admit "$mib"
    echo "start $mib" >>"$log"
    k=$((k + 1))
    job "$k" "$mib" &
    cj_admitted
done
while (( ended < k )); do ended=$((ended + 1)); touch "$dir/end.$ended"; done
wait
read -r maxsum maxn alone < <(awk '
    $1 == "start" {
        sum += $2; n++
        if (n > 1 && sum > ms) ms = sum
        if (n > mn) mn = n
        if ($2 > 1000 && n == 1) al++
    }
    $1 == "end" { sum -= $2; n-- }
    END { print ms + 0, mn + 0, al + 0 }' "$log")
expect "jobs started" 14 "$(grep -c '^start ' "$log")"
expect "jobs ended" 14 "$(grep -c '^end ' "$log")"
(( maxsum <= CJ_BUDGET_MIB )) && echo "  ok   shared running sum $maxsum <= $CJ_BUDGET_MIB" ||
    { echo "  FAIL shared running sum $maxsum > $CJ_BUDGET_MIB"; fail=1; }
(( maxn >= 2 && maxn <= CORPUS_JOBS )) && echo "  ok   concurrency peaked at $maxn of $CORPUS_JOBS" ||
    { echo "  FAIL concurrency peaked at $maxn (want 2..$CORPUS_JOBS)"; fail=1; }
expect "over-budget job ran alone" 1 "$alone"
(( _cj_held > 0 )) && echo "  ok   memory held $_cj_held start(s)" ||
    { echo "  FAIL memory held no start (admission not engaged)"; fail=1; }
cj_admission_note

echo "[corpus-jobs] two runs"
# Two shells that read the same MemAvailable each queue a leg that fits the
# budget alone and not beside the other's.
wait_any() {  # file...: until one exists, at most 60 s
    local f end=$((SECONDS + 60))
    while (( SECONDS < end )); do
        for f in "$@"; do [[ -e "$f" ]] && return 0; done
        sleep 0.02
    done
    echo "  FAIL none of ${*##*/} appeared in 60 s"; fail=1
    return 1
}
unset CJ_CLAIM_WAIT_S
# name [limit]: a corpus run of one 600 MiB leg, which runs until end.NAME. The
# limit is its CJ_CLAIM_WAIT_S from its first wait on: the clock of that limit
# counts whole seconds, so one set from the start can be over at the first look.
run_of_one() {
    CORPUS_JOBS=3 CJ_MEMAVAIL_KIB=$(( (1000 + CJ_RESERVE_MIB) * 1024 )) \
        bash -c '
            source scripts/lib/corpus_jobs_default.sh
            CJ_BUDGET_MIB="$(cj_shared_budget_mib)"
            d="$1" me="$2" limit="$3"
            op_timing_gate() { touch "$d/blocked.$me"; [[ -z "$limit" ]] || CJ_CLAIM_WAIT_S=$limit; }
            touch "$d/ready.$me"
            until [[ -e "$d/queue.$me" ]]; do sleep 0.02; done
            cj_admit 600
            { touch "$d/started.$me"; until [[ -e "$d/end.$me" ]]; do sleep 0.02; done; } &
            cj_admitted
            wait' corpus-run "$dir" "$1" "${2:-}" 2>"$dir/err.$1" &
}
run_of_one A
run_of_one B
wait_any "$dir/ready.A" && wait_any "$dir/ready.B"
touch "$dir/queue.A"
wait_any "$dir/started.A"
touch "$dir/queue.B"
wait_any "$dir/started.B" "$dir/blocked.B"
expect "second run's leg beside the first's" held "$([[ -e "$dir/started.B" ]] && echo started || echo held)"
expect "it says what it waits for" 1 "$(grep -c '600 MiB waits for memory: 600 of 1000 MiB claimed (pid [0-9]* corpus-run 600)' "$dir/err.B")"
# A run that starts now reads less MemAvailable, the first leg's pages being
# in use, and takes the budget read before that leg ran.
expect "budget beside a running leg" 1000 "$(CJ_MEMAVAIL_KIB=$(( (500 + CJ_RESERVE_MIB) * 1024 )) cj_shared_budget_mib)"
expect "budget after other growth" 700 "$(CJ_MEMAVAIL_KIB=$(( (100 + CJ_RESERVE_MIB) * 1024 )) cj_shared_budget_mib)"
touch "$dir/queue.C"
run_of_one C 1
wait_any "$dir/started.C" && echo "  ok   a run with no leg starts one after CJ_CLAIM_WAIT_S"
expect "it waited first" 1 "$([[ -e "$dir/blocked.C" ]] && echo 1 || echo 0)"
touch "$dir/end.C" "$dir/end.A"
wait_any "$dir/started.B" && echo "  ok   the second run's leg started once the first's ended"
touch "$dir/end.B"
wait
expect "budget with no leg running" 100 "$(CJ_MEMAVAIL_KIB=$(( (100 + CJ_RESERVE_MIB) * 1024 )) cj_shared_budget_mib)"
expect "claims left behind" 0 "$(find "$dir/bench/corpus-mem" -name 'claim.*' | wc -l)"

echo "[corpus-jobs] a gate's environment"
# A gate unsets every OPENPETE_* name that is no harness variable. The claims
# directory has to pass, or each run would count its own legs alone; the
# timing names pass with it.
kept="$(export OPENPETE_BENCH_DIR="$dir/gate" OPENPETE_TIMING_COVERED=1 OPENPETE_TIMING_TOKEN=t \
               OPENPETE_TIMING_GATE_TIMEOUT=5 OPENPETE_FOG=0
        source scripts/presentation-game.sh
        pg_knob_screen --no-harness-rows check >/dev/null
        echo "${OPENPETE_BENCH_DIR:-} ${OPENPETE_TIMING_COVERED:-} ${OPENPETE_TIMING_TOKEN:-}" \
             "${OPENPETE_TIMING_GATE_TIMEOUT:-} ${OPENPETE_FOG:-dropped}")"
expect "names a gate keeps" "$dir/gate 1 t 5 dropped" "$kept"

(( fail )) && { echo "[corpus-jobs] FAIL"; exit 1; }
echo "[corpus-jobs] PASS"
