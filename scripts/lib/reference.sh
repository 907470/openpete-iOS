# scripts/lib/reference.sh - sourced: the emulator a golden's recipe names, and the
# address lists its recorder reads.
#
# op_reference NAME sets REF_ID, the id the goldens of the reference NAME carry: for
# `ares`, the one this checkout builds, what tools/reference/reference_id.sh computes
# from it. It returns 1 with a message on stderr for any other name.
op_reference() {
    REF_ID=""
    [[ "$1" == ares ]] || { echo "[reference] this checkout builds no reference '$1'" >&2; return 1; }
    REF_ID="$(tools/reference/reference_id.sh)" && [[ "$REF_ID" =~ ^[0-9a-f]{40}$ ]]
}

# op_reference_lists GAME DIR CAPTURE_ARG... writes the address lists a
# recipe's `--vblpos` needs to DIR and sets REF_LISTS to them, the library
# spans first and the self-entries second; empty for a recipe without it.
op_reference_lists() {
    local game="$1" dir="$2" arg; shift 2
    REF_LISTS=()
    for arg in "$@"; do
        [[ "$arg" == --vblpos ]] || continue
        python3 tools/psxtrace_selfentry.py library "$game" --out "$dir/library.txt" || return 1
        python3 tools/psxtrace_selfentry.py scan "$game" --out "$dir/self.txt" || return 1
        REF_LISTS=("$dir/library.txt" "$dir/self.txt")
        return 0
    done
}
