#!/usr/bin/env bash
#
# check_mem_claim.sh - the memory claim of a scripted launch
# (scripts/lib/mem_claim.sh), without a game process.
#
# The game is a stand-in script named openpete that touches started.<name>
# and runs until end.<name> exists. Each harness is a shell of its own that
# sources the shared libraries and starts it as the real ones do. The claims
# directory, the timing window and MemAvailable are this test's own, so
# nothing here waits for the machine or is seen by it.
#
#   price     the class is read from the launch's words and environment; a
#             Windows exe and a command that is no game take no claim
#   unrelated two launches that do not fit together: the second starts after
#             the first ends, and says on the harness's stderr, not in the
#             game's log, what it waits for
#   nested    a launch under a corpus leg's claim, after a gate's knob
#             screen, and under a harness's own, starts beside it
#   group     two games claimed together start together, and count together
#   killed    a harness killed with SIGKILL leaves the claim to its game; the
#             game's end frees it
#   window    a launch in an open timing window waits without a claim; the
#             timing job's own launch waits for nobody's; a launch waiting
#             for memory lets a timing job have the window
#   small     a machine too small for one game: it starts after the bounded
#             wait and says so
#   python    hostenv.mem_claim waits for a shell's claim, and a shell for its
#
# Exit 0 pass, 1 fail.
#
# The launches below start the stand-in, never the game:
# rumble-guard: no-launch, sandbox-guard: no-launch, input-lock-guard: no-launch,
# wslenv-guard: no-launch, xvfb-guard: no-launch
set -u
cd "$(dirname "${BASH_SOURCE[0]}")/../.." || exit 1

fail=0
expect() {  # label want got
    if [[ "$2" == "$3" ]]; then echo "  ok   $1 = $3"
    else echo "  FAIL $1: want $2, got $3"; fail=1; fi
}

D="$(mktemp -d -t check-mem-claim.XXXXXX)"
finish() {
    local p
    for p in "$D"/pid.*; do [[ -e "$p" ]] && kill -KILL "$(cat "$p")" 2>/dev/null; done
    rm -rf "${D:?}"
}
trap finish EXIT
export D OPENPETE_BENCH_DIR="$D/bench" OPENPETE_SANDBOX_PARENT="$D/sandbox" OPENPETE_SANDBOX_CACHE="$D/cache"
unset CJ_CLAIM CJ_CLAIMS_DIR CJ_BUDGET_MIB CJ_CLAIM_WAIT_S CJ_ALONE_WAIT_S CJ_CLAIMANT PG_GAME
unset OPENPETE_TIMING_TOKEN OPENPETE_TIMING_COVERED OPENPETE_TERRAIN_CACHE_FORCE OPENPETE_SANDBOX
CLAIMS="$OPENPETE_BENCH_DIR/corpus-mem"
# A launch that waits for what never ends fails this test instead of hanging it.
export CJ_CLAIM_WAIT_S=40

# One game of the walk class fits the budget, two do not.
source scripts/lib/corpus_jobs_default.sh
WALK="$(cj_leg_mib spyro-1 original)"
mem() { echo $(( ($1 + CJ_RESERVE_MIB) * 1024 )); }
export CJ_MEMAVAIL_KIB; CJ_MEMAVAIL_KIB="$(mem $((WALK * 3 / 2)))"

mkdir -p "$D/bin"
GAMEBIN="$D/bin/openpete"; export GAMEBIN
cat >"$GAMEBIN" <<'EOF'
#!/usr/bin/env bash
# openpete NAME ...: the stand-in game.
echo $$ >"$D/pid.$1"
echo "game $1 log line" >&2
touch "$D/started.$1"
until [[ -e "$D/end.$1" ]]; do sleep 0.05; done
rm -f "${D:?}/pid.$1"
EOF
chmod +x "$GAMEBIN"

wait_any() {  # file...: until one exists, at most 30 s
    local f end=$((SECONDS + 30))
    while (( SECONDS < end )); do
        for f in "$@"; do [[ -e "$f" ]] && return 0; done
        sleep 0.05
    done
    echo "  FAIL none of ${*##*/} appeared in 30 s"; fail=1
    return 1
}
wait_line() {  # file text: until the file holds the text, at most 30 s
    local end=$((SECONDS + 30))
    while (( SECONDS < end )); do grep -qF -- "$2" "$1" 2>/dev/null && return 0; sleep 0.05; done
    echo "  FAIL ${1##*/} never said '$2'"; fail=1
    return 1
}
is() { [[ -e "$D/$1.$2" ]] && echo yes || echo no; }
# live: how many claims a process holds.
live() {
    local f n=0
    for f in "$CLAIMS"/claim.*; do [[ -e "$f" ]] && ! flock -n "$f" true && n=$((n + 1)); done
    echo "$n"
}
# harness NAME SCRIPT: SCRIPT in a shell of its own, whose stderr is
# err.NAME; `game NAME` in it is a launch through op_own_run with the game's
# output in log.NAME.
harness() {
    bash -c 'source scripts/lib/own_children.sh
             game() { op_own_run timeout 60 "$GAMEBIN" "$1" --game spyro-1 --headless >"$D/log.$1" 2>&1; }
             eval "$1"' "$1" "$2" 2>"$D/err.$1" &
}
# after_wait NAME: until the launch NAME has started or said that it waits.
after_wait() {
    local end=$((SECONDS + 30))
    while (( SECONDS < end )); do
        [[ -e "$D/started.$1" ]] && return
        grep -q 'waits for memory' "$D/err.$1" 2>/dev/null && return
        sleep 0.05
    done
    echo "  FAIL $1 neither started nor waited in 30 s"; fail=1
}

echo "[mem-claim] price"
price() { bash -c 'source scripts/lib/mem_claim.sh; if op_mem_game "$@"; then op_mem_price "$@"; else echo none; fi' _ "$@"; }
CACHE="$(cj_leg_mib spyro-3 original OPENPETE_TERRAIN_CACHE_FORCE=1)"
expect "a walk launch" "$WALK" "$(price env A=1 timeout 5 openpete --headless --disc games/spyro-1/spyro-1/build/x.cue)"
expect "a forced cache in the words" "$CACHE" "$(price env OPENPETE_TERRAIN_CACHE_FORCE=1 openpete --headless --disc games/spyro-3/spyro-3/build/x.cue)"
expect "a forced cache in the environment" "$CACHE" "$(OPENPETE_TERRAIN_CACHE_FORCE=1 price openpete --game spyro-3 --headless)"
expect "a Windows exe" none "$(price build/openpete.exe --headless --disc x.cue)"
expect "no game" none "$(price python3 tool.py --out x)"

echo "[mem-claim] unrelated"
harness a 'game a'
wait_any "$D/started.a"
expect "claims held by one launch" 1 "$(live)"
harness b 'game b'
after_wait b
expect "the second starts beside the first" no "$(is started b)"
expect "its wait line" 1 "$(grep -c "a game of $WALK MiB waits for memory: $WALK of [0-9]* MiB claimed (pid [0-9]* a $WALK)" "$D/err.b")"
touch "$D/end.a"
wait_any "$D/started.b"
expect "claim lines in the game's log" 0 "$(grep -c 'mem-claim' "$D/log.b")"
touch "$D/end.b"; wait
expect "claims left" 0 "$(live)"

echo "[mem-claim] nested"
# A corpus leg that runs a harness, after a gate has dropped every
# OPENPETE_* name that is not a harness's.
bash -c 'source scripts/corpus-jobs.sh; source scripts/presentation-game.sh
         leg() { bash -c "source scripts/lib/own_children.sh
                          op_own_run timeout 60 \"\$GAMEBIN\" leg --game spyro-1 --headless"; }
         pg_knob_screen --no-harness-rows check >/dev/null
         cj_run_mem "$1" leg; cj_wait' corpus "$WALK" 2>"$D/err.leg" >&2 &
after_wait leg
expect "a corpus leg's launch waits for its leg" no "$(grep -q 'waits for memory' "$D/err.leg" && echo yes || echo no)"
expect "claims held" 1 "$(live)"
touch "$D/end.leg"; wait
harness outer 'op_mem_claim '"$WALK"'; bash -c "source scripts/lib/own_children.sh
               op_own_run \"\$GAMEBIN\" outer --game spyro-1 --headless"; op_mem_release'
after_wait outer
expect "a harness's launch waits for its harness" no "$(grep -q 'waits for memory' "$D/err.outer" && echo yes || echo no)"
touch "$D/end.outer"; wait

echo "[mem-claim] group"
export CJ_MEMAVAIL_KIB; CJ_MEMAVAIL_KIB="$(mem $((WALK * 2)))"
harness pair 'op_mem_claim $((2 * '"$WALK"')) "a pair" || exit $?
              game p1 & game p2 & op_mem_release; wait'
wait_any "$D/started.p1"; wait_any "$D/started.p2"
expect "claims held by a pair" 1 "$(live)"
harness c 'game c'
after_wait c
expect "a third game beside the pair" no "$(is started c)"
touch "$D/end.p1"; sleep 1.5
expect "a third game beside half the pair" no "$(is started c)"
touch "$D/end.p2"
wait_any "$D/started.c"; touch "$D/end.c"; wait
CJ_MEMAVAIL_KIB="$(mem $((WALK * 3 / 2)))"

echo "[mem-claim] killed"
harness k 'echo $$ >"$D/harness.k"; game k'
wait_any "$D/started.k"
harness l 'game l'
after_wait l
kill -KILL "$(cat "$D/harness.k")"
sleep 1.5
expect "the launch behind a killed harness, its game alive" no "$(is started l)"
kill -KILL "$(cat "$D/pid.k")"
wait_any "$D/started.l" && echo "  ok   it starts once the game is gone"
touch "$D/end.l"; wait 2>/dev/null

echo "[mem-claim] window"
LOCK=scripts/bench/timing_lock.py
timing() {  # NAME CMD...: a timing job of CMD, holding the window
    local n="$1"; shift
    python3 "$LOCK" run --purpose "$n" -- "$@" >"$D/err.$n" 2>&1 &
}
timing t1 "$GAMEBIN" t1
wait_any "$D/started.t1"
harness w 'game w'
wait_line "$D/err.w" timing
expect "a launch in another's window" no "$(is started w)"
expect "claims held while it waits" 0 "$(live)"
touch "$D/end.t1"
wait_any "$D/started.w"
# The window opens for a job only once no launch holds it shut, so the claim
# that is in the timing job's way is one held without the gate.
touch "$D/end.w"; wait
bash -c 'source scripts/lib/corpus_jobs_default.sh; CORPUS_JOBS=1 CJ_BUDGET_MIB=1; cj_admit "$1"
         "$GAMEBIN" held & cj_admitted; wait' held "$WALK" 2>/dev/null &
wait_any "$D/started.held"
timing t2 bash -c 'source scripts/lib/own_children.sh; op_own_run "$GAMEBIN" t2 --game spyro-1 --headless'
wait_any "$D/started.t2" && echo "  ok   the timing job's launch does not wait for a claim"
expect "its claim is counted" 2 "$(live)"
touch "$D/end.t2"
harness m 'game m'
wait_line "$D/err.m" 'waits for memory'
timing t3 "$GAMEBIN" t3
wait_any "$D/started.t3" && echo "  ok   a launch waiting for memory lets a timing job have the window"
expect "the waiting launch" no "$(is started m)"
touch "$D/end.t3" "$D/end.held"
wait_any "$D/started.m"; touch "$D/end.m"; wait

echo "[mem-claim] small"
CJ_MEMAVAIL_KIB="$(mem 100)" CJ_ALONE_WAIT_S=2 harness s 'game s'
after_wait s
expect "it starts at once" no "$(is started s)"
wait_any "$D/started.s"
expect "it says that it waits" 1 "$(grep -c "waits for memory: 100 MiB free .* it starts anyway after 2 s" "$D/err.s")"
expect "it says that it starts" 1 "$(grep -c "a game of $WALK MiB starts after [2-9] s without the memory" "$D/err.s")"
touch "$D/end.s"; wait

echo "[mem-claim] python"
harness q 'game q'
wait_any "$D/started.q"
python3 - 2>"$D/err.py" <<'EOF' &
import os, subprocess, sys
sys.path.insert(0, "scripts/lib")
import hostenv
cmd = [os.environ["GAMEBIN"], "py", "--game", "spyro-1", "--headless"]
with hostenv.mem_claim(cmd):
    subprocess.run(cmd, timeout=60)
EOF
after_wait py
expect "a Python launch beside a shell's" no "$(is started py)"
touch "$D/end.q"
wait_any "$D/started.py"
harness r 'game r'
after_wait r
expect "a shell launch beside a Python one's" no "$(is started r)"
touch "$D/end.py"
wait_any "$D/started.r"; touch "$D/end.r"; wait
expect "claims left" 0 "$(live)"

(( fail )) && { echo "[mem-claim] FAIL"; exit 1; }
echo "[mem-claim] PASS"
