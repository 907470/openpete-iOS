# scripts/lib/reference.sh - sourced: which emulator a golden's recipe names,
# and the address lists its recorder reads.
#
# op_reference NAME looks NAME up in tests/harness/references.tsv and sets
# REF_ID (the id its goldens carry) and REF_CAPTURE (yes or never). It returns
# 1 with a message on stderr for a name the table does not hold.
op_reference() {
    local name id capture rest
    REF_ID="" REF_CAPTURE=""
    while IFS=$'\t' read -r name id capture rest; do
        [[ "$name" == "$1" ]] || continue
        case "$id" in
            tree) id="$(tools/reference/reference_id.sh)" ;;
            head) id="$(tr -d ' \n' < tests/harness/reference-head.txt)" ;;
            *) id="" ;;
        esac
        if [[ ! "$id" =~ ^[0-9a-f]{40}$ || ( "$capture" != yes && "$capture" != never ) || -n "$rest" ]]; then
            echo "[reference] tests/harness/references.tsv: malformed row for '$1'" >&2
            return 1
        fi
        REF_ID="$id" REF_CAPTURE="$capture"
        return 0
    done < tests/harness/references.tsv
    echo "[reference] tests/harness/references.tsv names no reference '$1'" >&2
    return 1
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
