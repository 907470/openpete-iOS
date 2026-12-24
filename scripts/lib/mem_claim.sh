#!/usr/bin/env bash
#
# mem_claim.sh - a scripted game launch takes its share of the machine's
# memory before it starts. SOURCED by shell harnesses; EXECUTED for one
# command and by scripts/lib/hostenv.py.
#
# The claims are those of the corpus captures (scripts/lib/
# corpus_jobs_default.sh): one flock-held file per running game with its
# class price, in a directory every session, checkout and container of the
# machine shares. A launch waits while the claims and its own price exceed
# the budget. The game inherits the locked descriptor, so the claim ends with
# the game, however the game or its harness ends.
#
#   op_own_run CMD...          (own_children.sh, and pg_capture through it)
#                              claims for a CMD that is a game launch
#   op_mem_run CMD...          the same for a harness that starts CMD itself
#   op_mem_claim MIB [WHAT] || exit $?
#   CMD & pid=$!               for a launch whose pid the harness needs, or
#   op_mem_release             for several games that need each other: one
#                              claim of their summed price, taken before the
#                              first starts. Claimed one by one, two such
#                              harnesses can each hold half and wait forever.
#   scripts/lib/mem_claim.sh [--] CMD...       claim, then exec CMD
#   scripts/lib/mem_claim.sh --hold WAITED CMD...
#                              hostenv.mem_claim's half: one attempt, WAITED
#                              seconds after the first; prints `claimed` and
#                              the claim's file, and holds until stdin closes, or exits 75
#
# A game launch (op_mem_game) is a command naming --headless, --disc,
# --ingest or --bug-report-replay, and no .exe: a Windows process uses
# Windows' memory.
#
# No claim is taken, and nothing waits, below a live claim (CJ_CLAIM): a
# corpus leg's launch, and each game of a group claimed as above. A launch
# inside its own timing window claims without waiting, since a leg elsewhere
# can keep its claim while it waits for that window to close.
#
# While it waits a launch holds no claim, and passes op_timing_gate once a
# second, so a timing job that waits for this harness gets the window. It
# starts without the memory, and says so, after CJ_CLAIM_WAIT_S (default
# 1200) beside other claims, after CJ_ALONE_WAIT_S (default 120) when no
# other game runs, and at once when no claims file can be written.
# CJ_BUDGET_MIB replaces the budget.
#
# Messages go to the harness's stderr (OP_OWN_ERR, saved at source time as
# own_children.sh does), not to the game's log.

if [[ -z "${_OP_MEM_LIB:-}" ]]; then
_OP_MEM_LIB="$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)"
declare -F cj_admit >/dev/null || source "$_OP_MEM_LIB/corpus_jobs_default.sh"
declare -F op_timing_gate >/dev/null || source "$_OP_MEM_LIB/timing_gate.sh"

[[ -n "${OP_OWN_ERR:-}" ]] || exec {OP_OWN_ERR}>&2

# Claims taken by this shell and not released, nested ones included; whether
# the outermost holds a file; whether the wait of the claim being taken has
# been reported; the descriptor messages go to.
_op_mem_depth=0 _op_mem_taken=0 _op_mem_told=0 _op_mem_err=2

# _op_mem_stderr: set _op_mem_err to OP_OWN_ERR where it is open, else 2 (a
# child of op_own_run has it closed, an exec'd shell never had it).
_op_mem_stderr() {
    _op_mem_err=2
    if [[ -n "${OP_OWN_ERR:-}" ]] && { true >&"$OP_OWN_ERR"; } 2>/dev/null; then _op_mem_err=$OP_OWN_ERR; fi
}

_op_mem_say() { echo "[mem-claim] $*" >&"$_op_mem_err"; }

# op_mem_game CMD...: status 0 when CMD starts a game that uses this
# machine's memory.
op_mem_game() {
    local a game=1
    for a in "$@"; do
        case "$a" in
            *.exe) return 1 ;;
            --headless|--disc|--disc=*|--ingest|--bug-report-replay) game=0 ;;
        esac
    done
    return "$game"
}

# op_mem_price CMD...: print the class price of a game launch, MiB
# (cj_leg_mib). The game is --game's, else the one the disc's path or a
# per-game executable names, else PG_GAME.
op_mem_price() {
    local a prev="" game="" named=""
    for a in "$@"; do
        [[ "$prev" == --game ]] && named="$a"
        case "$a" in
            --game=*) named="${a#--game=}" ;;
            *spyro-[123]/*.cue) game="${a##*spyro-}"; game="spyro-${game%%/*}" ;;
            */openpete-spyro[123]) game="spyro-${a: -1}" ;;
        esac
        prev="$a"
    done
    cj_leg_mib "${named:-${game:-${PG_GAME:-unknown}}}" original "$*"
}

# _op_mem_covered: status 0 when this process runs under a live claim.
_op_mem_covered() {
    [[ -n "${CJ_CLAIM:-}" && -e "$CJ_CLAIM" ]] && ! flock -n "$CJ_CLAIM" true
}

# _op_mem_in_window: status 0 when this process belongs to the timing job
# that holds the window. The token alone does not say so: it outlives the
# window in the environment of a shell that exported it.
_op_mem_in_window() {
    [[ -n "${OPENPETE_TIMING_TOKEN:-}" ]] &&
        [[ "$(python3 "$_OP_MEM_LIB/../bench/timing_lock.py" status 2>/dev/null)" == *"this job)"* ]]
}

# _op_mem_try MIB WHAT WAITED: one attempt, WAITED seconds after the first.
# Status 0 when the launch may start, _op_mem_taken telling whether it holds
# a claim; 1 when it has to wait, which the first such attempt reports
# (_op_mem_told).
_op_mem_try() {
    local need="$1" what="$2" waited="$3" limit why
    _op_mem_taken=0
    if ! (_cj_lock_claims) 2>/dev/null; then
        _op_mem_say "no claims file under ${OPENPETE_BENCH_DIR:-$HOME/.local/share/openpete/bench}; $what starts unclaimed"
        return 0
    fi
    _cj_lock_claims
    _cj_read_claims
    _cj_read_budget
    _cj_budget="${CJ_BUDGET_MIB:-$_cj_budget}"
    limit="${CJ_CLAIM_WAIT_S:-1200}"
    why="$_cj_claimed of $_cj_budget MiB claimed ($_cj_claimants)"
    if (( _cj_claims == 0 )); then
        limit="${CJ_ALONE_WAIT_S:-120}"
        why="$_cj_budget MiB free beside the $CJ_RESERVE_MIB MiB reserve, and no other game holds a claim"
    fi
    if (( _cj_claimed + need > _cj_budget )) && ! _op_mem_in_window; then
        if (( waited < limit )); then
            _cj_unlock_claims
            (( _op_mem_told )) || _op_mem_say "$what of $need MiB waits for memory: $why; it starts anyway after $limit s"
            _op_mem_told=1
            return 1
        fi
        _op_mem_say "$what of $need MiB starts after $waited s without the memory: $why"
    fi
    if _cj_write_claim "$need"; then
        _op_mem_taken=1
    else
        _op_mem_say "cannot write a claim in $_cj_dir; $what starts unclaimed"
    fi
    _cj_unlock_claims
    return 0
}

# op_mem_claim MIB [WHAT]: wait until MIB fits and claim it for the processes
# this shell starts before op_mem_release. Status 75 when the timing gate
# gave up (OPENPETE_TIMING_GATE_TIMEOUT), nothing claimed; else 0.
op_mem_claim() {
    local t0=$SECONDS
    if (( _op_mem_depth )) || _op_mem_covered; then
        _op_mem_depth=$((_op_mem_depth + 1))
        return 0
    fi
    _op_mem_stderr
    _op_mem_told=0
    while :; do
        op_timing_gate >&"$_op_mem_err" 2>&1 || return 75
        if _op_mem_try "$1" "${2:-a launch}" "$((SECONDS - t0))"; then break; fi
        sleep 1
    done
    _op_mem_depth=1
    if (( _op_mem_taken )); then export CJ_CLAIM="$_cj_claim_file"; fi
    return 0
}

# op_mem_release: leave the claim to the processes started since op_mem_claim;
# it ends with the last of them. A nested call leaves the outer claim alone.
op_mem_release() {
    _op_mem_depth=$((_op_mem_depth - 1))
    if (( _op_mem_depth == 0 && _op_mem_taken )); then
        exec {_cj_claim_fd}>&-
        _op_mem_taken=0
        unset CJ_CLAIM
    fi
    return 0
}

# op_mem_run CMD...: run CMD, a program or a function, under a claim at its
# class price when it is a game launch, else as it is; returns its status.
op_mem_run() {
    local rc=0
    op_mem_game "$@" || { "$@"; return; }
    op_mem_claim "$(op_mem_price "$@")" "a game" || return
    "$@" {OP_OWN_ERR}>&- || rc=$?
    op_mem_release
    return "$rc"
}
fi

if [[ "${BASH_SOURCE[0]}" == "$0" ]]; then
    if [[ "${1:-}" == --hold ]]; then
        [[ $# -ge 3 ]] || { echo "usage: $0 --hold WAITED CMD..." >&2; exit 2; }
        waited="$2"; shift 2
        (( waited )) && _op_mem_told=1
        if op_mem_game "$@" && ! _op_mem_covered; then
            _op_mem_try "$(op_mem_price "$@")" "a game" "$waited" || exit 75
        fi
        if (( _op_mem_taken )); then echo "claimed $_cj_claim_file"; else echo "claimed ${CJ_CLAIM:-}"; fi
        cat >/dev/null
        exit 0
    fi
    [[ "${1:-}" == -- ]] && shift
    [[ $# -ge 1 ]] || { echo "usage: $0 [--] CMD..." >&2; exit 2; }
    CJ_CLAIMANT="pid $$ ${1##*/}"
    if op_mem_game "$@"; then op_mem_claim "$(op_mem_price "$@")" "a game" || exit; fi
    exec {OP_OWN_ERR}>&-
    exec "$@"
fi
