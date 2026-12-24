#!/usr/bin/env bash
#
# corpus_jobs_default.sh - the corpus captures' default job count, the
# per-leg memory prices and the admission that sums them, with no side
# effects. SOURCED, not executed.
#
# scripts/corpus-jobs.sh takes CORPUS_JOBS from here when the caller sets
# none and admits each leg against cj_mem_budget_mib; a harness that must run
# at the count the corpus itself picks (tests/harness/check_contention.sh)
# reads it here without sourcing corpus-jobs.sh, which starts a sandbox and
# installs an EXIT trap; scripts/golden-fleet.py drops a host whose
# MemAvailable fits no leg of the dearest class (cj_mem_jobs).
#
# Two limits, applied at different places:
#   cores:  CORPUS_JOBS, default 3/8 of nproc (cj_default_jobs): the most
#           legs running at once.
#   memory: per leg, in scripts/corpus-jobs.sh. A leg is admitted only while
#           the summed class peaks of the legs running on the machine, those
#           of every corpus run, plus its own stay within the budget
#           (MemAvailable read once, minus CJ_RESERVE_MIB); a leg is always
#           admitted when none runs. The reserve covers growth of the
#           processes outside the corpus.
#
# Claims. cj_admit records each admitted leg as a file claim.* holding its
# price, in $OPENPETE_BENCH_DIR/corpus-mem (default
# ~/.local/share/openpete/bench/corpus-mem, which a capture container mounts).
# The leg's process holds a flock on the file, so the claim ends with the leg
# however it ends. The file `lock` serialises reading the claims and adding
# one: two runs cannot both take the same memory. The file `budget` holds the
# budget read when no leg ran; a run that starts beside running legs takes it
# (cj_shared_budget_mib), since those legs are partly in MemAvailable already.
# A run with no leg of its own waits CJ_CLAIM_WAIT_S for other runs' claims and
# then starts one leg regardless: a leg can keep its claim while it waits for
# a timing job that this run's hold on the timing window keeps waiting.
#
# CJ_CLAIM names the claim a process runs under: cj_admit exports it to the
# job, and scripts/lib/mem_claim.sh, which takes a claim for every launch
# outside the corpus runs, takes none below a live one. The name is no
# OPENPETE_* one, so a gate's knob screen keeps it.
#
# Leg classes (cj_leg_mib). A leg is one game process; its class is read from
# its launch fields, never from its row name: the game, the LOD mode it runs
# (the leg's --lod, overridden by a later --lod or --no-lod among the run's
# and the row's launch tokens) and whether the terrain cache is forced on (the
# last OPENPETE_TERRAIN_CACHE_FORCE among the environment and the row's
# tokens; set, non-empty and not starting with 0 forces it, as the binary
# reads it). The price is the class's peak resident set (VmHWM) on llvmpipe
# in the capture image, rounded up. Measured on ptah and steam-machine, one
# presentation row per game and path, both LOD modes (MiB, larger host):
#
#                   walk orig  walk ext  cache orig  cache ext
#   spyro-1               773       846        3226       3060
#   spyro-2               778       828        3293       3141
#   spyro-3               824       905        3215       3199
#
# A forced-cache leg grows with the terrain it bakes, and the rows above are
# short ones; whole-golden runs on the local host saw legs up to ~3.6 GiB,
# so the cache classes keep 4 GiB. A leg of an unknown game is priced at its
# class's dearest game; a leg of an unknown LOD mode at CJ_LEG_PEAK_MIB. A
# hardware Vulkan device draws through the cache on every leg, so it would
# need the cache price on unforced legs; the corpus captures run on llvmpipe.
#
# OPENPETE_PIPELINE_LIBRARY=0 takes about a quarter off a forced-cache leg's
# peak and nothing off a walk leg's; the picture is the same (MiB; one level
# at original LOD, cold pipeline cache, one leg at a time):
#
#                   library on  library off
#   spyro-1 cache         3297         2565
#   spyro-2 cache         3385         2575
#
# The captures keep the library: without it these legs took about 1.6 times as
# long, on a loaded host, and hardware devices draw through the libraries by
# default, so the captures have to. A caller that turns it off pays the same
# price.
#
# Environment:
#   CJ_CLAIM_WAIT_S  the wait above, seconds (default 1200).
#   CJ_CLAIMS_DIR    the claims directory, in place of the shared one (a test
#                    whose legs are stand-ins that hold no memory).
#   CJ_MEMAVAIL_KIB  MemAvailable in KiB, used in place of /proc/meminfo
#                    (tests; the fleet passes a remote host's probed value).
#
# Usage:
#   source scripts/lib/corpus_jobs_default.sh
#   jobs="$(cj_default_jobs)"                 # the core cap on stdout, its terms on stderr
#   mib="$(cj_leg_mib GAME LOD [TOKENS])"     # a leg's class price
#   budget="$(cj_mem_budget_mib)"             # MemAvailable minus the reserve, MiB
#   budget="$(cj_shared_budget_mib)"          # MiB all runs' running legs may sum to
#   fit="$(cj_mem_jobs [KIB])"                # legs of the dearest class KIB fits, may be 0
#   cj_admit MIB; cmd & cj_admitted           # admission (CORPUS_JOBS, CJ_BUDGET_MIB set)

# Peak resident set per leg class, MiB, keyed GAME:LOD:walk|cache.
declare -gA CJ_PEAK_MIB=(
    [spyro-1:original:walk]=1024 [spyro-1:extended:walk]=1024
    [spyro-1:original:cache]=4096 [spyro-1:extended:cache]=4096
    [spyro-2:original:walk]=1024 [spyro-2:extended:walk]=1024
    [spyro-2:original:cache]=4096 [spyro-2:extended:cache]=4096
    [spyro-3:original:walk]=1024 [spyro-3:extended:walk]=1024
    [spyro-3:original:cache]=4096 [spyro-3:extended:cache]=4096
)
# The dearest class: the price of a leg whose class is unknown.
CJ_LEG_PEAK_MIB=0
for _cj_k in "${!CJ_PEAK_MIB[@]}"; do
    (( CJ_PEAK_MIB[$_cj_k] > CJ_LEG_PEAK_MIB )) && CJ_LEG_PEAK_MIB=${CJ_PEAK_MIB[$_cj_k]}
done
unset _cj_k
CJ_RESERVE_MIB=2048

# cj_memavail_kib: print MemAvailable in KiB, CJ_MEMAVAIL_KIB when set.
cj_memavail_kib() {
    if [[ -n "${CJ_MEMAVAIL_KIB:-}" ]]; then
        echo "$CJ_MEMAVAIL_KIB"
    else
        awk '/^MemAvailable:/{print $2; exit}' /proc/meminfo
    fi
}

# cj_mem_budget_mib [KIB]: print the MiB the running legs' class prices may
# sum to, MemAvailable (default: cj_memavail_kib) minus CJ_RESERVE_MIB,
# floored at 0.
cj_mem_budget_mib() {
    local n=$(( ${1:-$(cj_memavail_kib)} / 1024 - CJ_RESERVE_MIB ))
    (( n < 0 )) && n=0
    echo "$n"
}

# cj_mem_jobs [KIB]: print how many legs of the dearest class fit KIB of
# MemAvailable (default: cj_memavail_kib), cj_mem_budget_mib /
# CJ_LEG_PEAK_MIB.
cj_mem_jobs() {
    echo $(( $(cj_mem_budget_mib "${1:-}") / CJ_LEG_PEAK_MIB ))
}

# cj_leg_mib GAME LOD [TOKENS]: print the class price in MiB of a GAME leg
# launched with --lod LOD followed by TOKENS (one whitespace-separated string
# of CLI arguments and KEY=VALUE environment entries, in launch order).
cj_leg_mib() {
    local game="$1" lod="$2" force="${OPENPETE_TERRAIN_CACHE_FORCE:-}" prev="" t k best=0
    local -a toks=()
    read -ra toks <<<"${3:-}"
    for t in "${toks[@]}"; do
        if [[ "$prev" == --lod ]]; then lod="$t"; fi
        case "$t" in
            OPENPETE_TERRAIN_CACHE_FORCE=*) force="${t#*=}";;
            --no-lod) lod=extended;;
            --lod=*) lod="${t#--lod=}";;
        esac
        prev="$t"
    done
    local path=walk
    [[ -n "$force" && "$force" != 0* ]] && path=cache
    if [[ -n "${CJ_PEAK_MIB[$game:$lod:$path]:-}" ]]; then
        echo "${CJ_PEAK_MIB[$game:$lod:$path]}"; return
    fi
    for k in "${!CJ_PEAK_MIB[@]}"; do
        [[ "$k" == *":$lod:$path" ]] && (( CJ_PEAK_MIB[$k] > best )) && best=${CJ_PEAK_MIB[$k]}
    done
    (( best > 0 )) || best=$CJ_LEG_PEAK_MIB
    echo "$best"
}

# cj_default_jobs: print 3/8 of nproc, at least 1, and write the count, its
# terms and the memory budget legs are admitted against to stderr on one line.
cj_default_jobs() {
    local cores
    cores="$(nproc)"
    local n=$(( cores * 3 / 8 ))
    (( n < 1 )) && n=1
    local avail_kib
    avail_kib="$(cj_memavail_kib)"
    echo "[corpus-jobs] jobs=$n: cores $cores x 3/8;" \
         "legs admitted while their class peaks sum within" \
         "$(cj_mem_budget_mib "$avail_kib") MiB ($(( avail_kib / 1024 )) MiB" \
         "available - $CJ_RESERVE_MIB reserve)" >&2
    echo "$n"
}

# The starts memory held back; the largest sum of prices admitted beside
# another job; the claims found by _cj_read_claims and their sum; the
# descriptors of the claims lock and of the claim cj_admit has just taken.
_cj_held=0 _cj_peak_sum=0 _cj_claims=0 _cj_claimed=0 _cj_claimants=""
_cj_lock_fd="" _cj_claim_fd="" _cj_claim_file="" _cj_outer="" _cj_budget=0

# _cj_lock_claims: enter the claims directory's critical section, making the
# directory; sets _cj_dir. _cj_unlock_claims leaves it.
_cj_lock_claims() {
    _cj_dir="${CJ_CLAIMS_DIR:-${OPENPETE_BENCH_DIR:-$HOME/.local/share/openpete/bench}/corpus-mem}"
    mkdir -p "$_cj_dir" && exec {_cj_lock_fd}>>"$_cj_dir/lock" && flock "$_cj_lock_fd" || {
        echo "[corpus-jobs] cannot lock $_cj_dir/lock" >&2
        exit 1
    }
}
_cj_unlock_claims() { exec {_cj_lock_fd}>&-; }

# _cj_read_claims: with the lock held, set _cj_claims, _cj_claimed (MiB) and
# _cj_claimants from the claims whose leg still runs, and remove the others.
# The claim this process runs under (CJ_CLAIM) is left out: its holder waits
# for this process, so waiting for it would never end.
_cj_read_claims() {
    local f mib who
    _cj_claims=0 _cj_claimed=0 _cj_claimants=""
    for f in "$_cj_dir"/claim.*; do
        [[ -e "$f" ]] || continue
        if flock -n "$f" true; then rm -f "${f:?}"; continue; fi
        [[ "$f" == "${CJ_CLAIM:-}" ]] && continue
        read -r mib who <"$f"
        _cj_claims=$((_cj_claims + 1)) _cj_claimed=$((_cj_claimed + mib))
        _cj_claimants+="${_cj_claimants:+, }$who $mib"
    done
}

# _cj_read_budget: with the lock held and the claims read, set _cj_budget:
# cj_mem_budget_mib when no leg runs on the machine, else the budget read
# when none did, capped at what is left now plus the running legs' claims.
# What is left now is a lower bound whatever part of the claims is in use, so
# memory freed since the first reading counts.
_cj_read_budget() {
    local now first
    now="$(cj_mem_budget_mib)"
    _cj_budget=$now
    if (( _cj_claims )) && read -r first 2>/dev/null <"$_cj_dir/budget"; then
        (( first > now )) && _cj_budget=$first
        (( _cj_budget > now + _cj_claimed )) && _cj_budget=$(( now + _cj_claimed ))
    else
        echo "$now" >"$_cj_dir/budget"
    fi
    return 0
}

# cj_shared_budget_mib: print the budget this run admits against
# (_cj_read_budget).
cj_shared_budget_mib() {
    _cj_lock_claims
    _cj_read_claims
    _cj_read_budget
    _cj_unlock_claims
    echo "$_cj_budget"
}

# _cj_write_claim MIB: with the lock held, claim MIB: a locked claim file on
# _cj_claim_fd, named by _cj_claim_file, naming its claimant (CJ_CLAIMANT,
# default this script and its pid). Returns 1 when it cannot be written.
_cj_write_claim() {
    _cj_claim_file="$(mktemp "$_cj_dir/claim.XXXXXX")" && exec {_cj_claim_fd}>"$_cj_claim_file" &&
        flock -n "$_cj_claim_fd" && echo "$1 ${CJ_CLAIMANT:-pid $$ ${0##*/}}" >&"$_cj_claim_fd"
}

# _cj_pause JOBS: block until a refused admission is worth another try, JOBS
# being this shell's running jobs. While other runs hold claims it is a poll,
# since `wait -n` sees only this shell's children. A shell with no job of its
# own passes the timing gate meanwhile: its hold on the window would
# otherwise block a timing job that the claiming leg waits behind.
_cj_pause() {
    if (( _cj_claims > $1 )); then
        if (( $1 == 0 )) && declare -F op_timing_gate >/dev/null; then op_timing_gate; fi
        sleep 1
    else
        wait -n 2>/dev/null
    fi
}

# cj_admit MIB: block until fewer than CORPUS_JOBS of this shell's jobs run
# and a job priced at MIB fits CJ_BUDGET_MIB beside the claims of the legs
# running on the machine (or none runs, or this shell has run none for
# CJ_CLAIM_WAIT_S), then claim MIB. The caller starts
# the job, which inherits the claim, and calls cj_admitted.
cj_admit() {
    local need="$1" n held=0 told=0 idle_since=$SECONDS
    while :; do
        n=0 _cj_claims=0
        for _ in $(jobs -rp 2>/dev/null); do n=$((n + 1)); done
        (( n )) && idle_since=$SECONDS
        if (( n < CORPUS_JOBS )); then
            _cj_lock_claims
            _cj_read_claims
            if (( _cj_claims == 0 || _cj_claimed + need <= CJ_BUDGET_MIB ||
                  (n == 0 && SECONDS - idle_since >= ${CJ_CLAIM_WAIT_S:-1200}) )); then
                _cj_write_claim "$need" || {
                    echo "[corpus-jobs] cannot write a claim in $_cj_dir" >&2
                    exit 1
                }
                _cj_unlock_claims
                (( _cj_claims > 0 && _cj_claimed + need > _cj_peak_sum )) &&
                    _cj_peak_sum=$((_cj_claimed + need))
                _cj_outer="${CJ_CLAIM:-}"
                export CJ_CLAIM="$_cj_claim_file"
                return 0
            fi
            _cj_unlock_claims
            (( held )) || { held=1; _cj_held=$((_cj_held + 1)); }
            if (( _cj_claims > n && ! told )); then
                told=1
                echo "[corpus-jobs] a leg of $need MiB waits for memory: $_cj_claimed of" \
                     "$CJ_BUDGET_MIB MiB claimed ($_cj_claimants)" >&2
            fi
        fi
        _cj_pause "$n"
    done
}

# cj_admitted: leave the claim cj_admit took to the job just started.
cj_admitted() {
    exec {_cj_claim_fd}>&-
    if [[ -n "$_cj_outer" ]]; then export CJ_CLAIM="$_cj_outer"; else unset CJ_CLAIM; fi
}

# cj_admission_note: print how many starts memory held back and the largest
# shared running price sum, when it held any.
cj_admission_note() {
    (( _cj_held )) || return 0
    echo "[corpus-jobs] memory admission held $_cj_held start(s);" \
         "shared running prices peaked at $_cj_peak_sum of $CJ_BUDGET_MIB MiB"
}
