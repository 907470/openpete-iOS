#!/usr/bin/env bash
# scripts/lib/oracle_inputs.sh - what an oracle row may be given, for the gate
# (tests/harness/check_psx_oracle.sh) and for a run judged without it
# (scripts/lib/oracle_plain.sh). Sourced from the checkout's root; the caller
# defines `wrong TEXT`, which refuses the row and does not return. Nothing is
# started here; a Windows exe gets its variables from the gate
# (wslenv-guard: no-launch).

# The OPENPETE_* variables the caller's shell held when this file was sourced,
# before the row exports its own.
OP_INHERITED="$(compgen -e | grep '^OPENPETE_' | sort || true)"
# Declared escapes in force, and what the caller added to the row; the verdict
# line names both.
ALLOWED=()
WITH=()

# op_oracle_environment: hold the inherited variables. One that changes what is
# compared, what it is compared with, when the reference's timing applies, what
# the log says or which program runs is refused; OPENPETE_ORACLE_ALLOW_KNOBS=
# REASON admits it and alters the verdict. The harness's own are its business;
# any other is named in the verdict line.
op_oracle_environment() {
    local k reason
    # A line break in one could print a line that reads as the gate's own.
    for k in $OP_INHERITED; do
        [[ "${!k:-}" != *[[:cntrl:]]* ]] || wrong "$k holds a control character"
    done
    reason="${OPENPETE_ORACLE_ALLOW_KNOBS:-}"
    for k in $OP_INHERITED; do
        [[ -n "${!k:-}" ]] || continue
        case "$k" in
            OPENPETE_FRAME_LIMIT) wrong "$k=${!k} is set in the environment: a short run is asked for with --truncate VBLS" ;;
            # The log is what the verdict is read from, and the re-extract's
            # switch is the gate's own (OPENPETE_ORACLE_REEXTRACT).
            OPENPETE_LOG|OPENPETE_LOG_FILE|OPENPETE_HEADLESS_REEXTRACT)
                wrong "$k is set in the environment; it changes what the run logs or does" ;;
            OPENPETE_PSXTRACE_*|OPENPETE_GTE_*|OPENPETE_CONFIG|OPENPETE_LOAD_DELAY|OPENPETE_SCHED_BOOT_OWN|OPENPETE_RUN_RECOMP)
                [[ -n "$reason" ]] || wrong "$k is set in the environment; unset it or set OPENPETE_ORACLE_ALLOW_KNOBS=<reason>"
                echo "[psx-oracle] WARNING: $k=${!k} from the environment; allowed: $reason"
                ALLOWED+=("$k=${!k}: $reason") ;;
            OPENPETE_ORACLE_*|OPENPETE_BIN|OPENPETE_DISC|OPENPETE_BIOS|OPENPETE_SANDBOX*|OPENPETE_CARD_DIR|OPENPETE_CARD_GUARD|\
            OPENPETE_BACKGROUND|OPENPETE_VIBRATION|OPENPETE_OWN_TIMING_KEEP|OPENPETE_BENCH_DIR|OPENPETE_HARNESS_*|OPENPETE_TSAN_*|OPENPETE_THREAD_ROLE_*) ;;
            *) WITH+=("$k=${!k}") ;;
        esac
    done
}

# op_tolerated GAME REFERENCE TRACE: print the list of tolerated differences the row
# is held to: the golden's own, named after it with its reference before it, or
# `strict`, which holds none.
op_tolerated() {
    local list
    list="games/$1/manifest/tolerated/$2-$(basename "$3" .bin).toml"
    if [[ -f "$list" ]]; then printf '%s\n' "$list"; else echo strict; fi
}

# op_oracle_flags FLAG...: hold the flags a caller forwards. They come after
# the row's own and win, so one that names another golden, disc, module, end,
# log level or configuration would be judged as if it had not.
op_oracle_flags() {
    local a
    for a in "$@"; do
        [[ "$a" != *[[:cntrl:]]* ]] || wrong "an argument holds a control character"
        case "${a%%=*}" in
            --psxtrace*|--frame-limit|--max-runtime-seconds|--disc|--game|--config|--log-level|--log-file|--no-log-file|--log-format|\
            --recomp-module|--load-delay|--seed-ram|--seed-cpu|--test-recomp*|--state-*|--help|--version)
                wrong "$a cannot be forwarded: it changes what the run is judged by (the trace path, --truncate and OPENPETE_DISC say it to the gate)" ;;
        esac
        WITH+=("$a")
    done
}

# op_oracle_outputs INPUT...: refuse an output path of the caller's that is a
# file the row reads.
op_oracle_outputs() {
    local k input
    for k in OPENPETE_ORACLE_LOG OPENPETE_ORACLE_RESULT OPENPETE_ORACLE_CARD_OUT; do
        [[ -n "${!k:-}" ]] || continue
        for input in "$@"; do
            [[ -z "$input" || ! "${!k}" -ef "$input" ]] || wrong "$k=${!k} is an input of the row ($input)"
        done
    done
}

# op_golden_accepted GAME TRACE: whether the golden is the one that was
# captured, by its manifest: every file, the anchor, the capture's options and
# address lists, the disc and the BIOS, and whether that manifest is the committed
# one (PINS, baselines/oracle/goldens.sha256). Reads the recipe's variables and what
# op_reference left (REFERENCE, REF_ID).
op_golden_accepted() {
    local game="$1" trace="$2" lists=() bios dir f rc=0
    if [[ -n "${OPENPETE_BIOS:-}" && ! -f "$OPENPETE_BIOS" ]]; then
        echo "[psx-oracle] OPENPETE_BIOS=$OPENPETE_BIOS is not a file" >&2
        return 1
    fi
    bios="${OPENPETE_BIOS:-.tools/pcsx-redux/scph1001.bin}"
    [[ -f "$bios" ]] && bios=(--bios "$bios") || bios=()
    dir="$(mktemp -d "${TMPDIR:-/tmp}/psx-oracle-lists.XXXXXX")"
    if op_reference_lists "$game" "$dir" "${CAPTURE_ARGS[@]}"; then
        for f in "${REF_LISTS[@]}"; do lists+=(--list "$f"); done
        python3 tools/reference/golden_manifest.py verify "$trace" --reference "$REFERENCE" --id "$REF_ID" --game "$game" \
            --records "$FRAMES" --anchor-pc "$ANCHOR_PC" --pins "${PINS:-baselines/oracle/goldens.sha256}" "${lists[@]}" "${bios[@]}" --disc "$DISC" -- "${CAPTURE_ARGS[@]}" || rc=1
    else
        rc=1
    fi
    rm -rf "${dir:?}"
    return "$rc"
}

# op_recipe_golden GAME RECIPE: print the path of the recipe's golden, once it is
# accepted. Returns 64 when it is not there, 2 when it is not the one that was
# captured, or not with this checkout; stderr says which.
op_recipe_golden() (
    GOLDEN="" PINS="" DISC="" FRAMES="" ANCHOR_PC="" REFERENCE="" CAPTURE_ARGS=()
    # shellcheck disable=SC1090
    source "$2" >/dev/null || exit 2
    # shellcheck source=scripts/lib/reference.sh
    source scripts/lib/reference.sh
    op_reference "$REFERENCE" || exit 2
    DISC="${OPENPETE_DISC:-$DISC}"
    [[ -n "$GOLDEN" && -f "$GOLDEN" ]] || { echo "golden ${GOLDEN:-of $2} missing" >&2; exit 64; }
    op_golden_accepted "$1" "$GOLDEN" >&2 || { echo "golden $GOLDEN is not the one that was captured, or not with this checkout" >&2; exit 2; }
    printf '%s\n' "$GOLDEN"
)

# op_program_path PROGRAM PATH: PATH as PROGRAM reads it and prints it, the
# Windows spelling for a Windows exe.
op_program_path() {
    if [[ "$1" == *.exe ]]; then wslpath -w "$(realpath "$2")"; else printf '%s\n' "$2"; fi
}

# op_module_digests PROGRAM LOG: set MODULE to the digest of the recompiled
# module beside PROGRAM and MODULE_RAN to that of the one the run in LOG
# attached, each `-` when there is none.
op_module_digests() {
    local ran
    MODULE=- MODULE_RAN=-
    ran="$(grep -a 'shared recomp module attached: ' "$2" 2>/dev/null | tail -1 | tr -d '\r' | sed 's/.*shared recomp module attached: //' || true)"
    [[ "$ran" == [A-Za-z]:\\* || "$ran" == \\\\* ]] && ran="$(wslpath -u "$ran")"
    [[ -n "$ran" && -f "$ran" ]] || return 0
    MODULE_RAN="$(sha256sum < "$ran" | cut -c1-64)"
    [[ -f "$(dirname "$1")/$(basename "$ran")" ]] && MODULE="$(sha256sum < "$(dirname "$1")/$(basename "$ran")" | cut -c1-64)"
    return 0
}
