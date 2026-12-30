#!/usr/bin/env bash
# tests/harness/soak_oracle.sh - a recorded play session, random input in one
# level, compared record by record with the reference.
#
# A session is a row of games/<game>/bk2/soak/sessions.txt (scripts/soak_session.py
# reads it): a movie that loads a save standing in the level and plays there, and
# the card with that save. Spyro 2 and 3.
#
#   check  tests/harness/check_psx_oracle.sh on the recipe soak_session.py
#          writes for the session, on the recorded clock, with
#          OPENPETE_GUEST_COVER and OPENPETE_SOAK_LEVEL_ROWS; then
#          scripts/soak_oracle_row.py prints the verdict row, whose pass
#          criterion it states: the gate's PASS, and 1000 records in the level.
#          A session whose recording ends inside a disc read is compared up to
#          the record that begins the read (the row's `ends`): the gate runs with
#          --truncate to the VBLANK before that record, demands exactly the
#          records before it, and says TRUNCATED, which is owed here.
#   movie  makes the input of a new session: openpete runs freely with a scratch
#          copy of the card, random input (scripts/soak_random_input.py gen
#          --prefix load) and OPENPETE_SOAK_MENU_EXIT as
#          tests/harness/soak_random_input.sh sets it, and records what the
#          game consumes (--bk2-record) to games/<game>/bk2/soak/<name>.bk2, until
#          OPENPETE_SOAK_STOP ends it --span VBLs after the game's live predicate
#          first holds on the level (another level there is refused, exit 2). It
#          prints the row to add to the list: its records are the anchor's
#          entries less 50. scripts/soak_session.py says how it is recorded.
#
# Usage: tests/harness/soak_oracle.sh check --game G --session NAME
#        tests/harness/soak_oracle.sh check --game G --all [--part I/N]
#        tests/harness/soak_oracle.sh movie --game G --level NAME [--seed N] [--span VBLS]
#   --all: every session of the list, one run each; the exit is the worst of the
#   rows' (1, then 2, 3, 64, 0). --part: every N-th of them from the I-th on.
#   --level: a name of the --skip-to-level table. --seed (default 0), --span
#   (default 2500).
# Env: OPENPETE_BIN (default build/linux-release/openpete),
#   OPENPETE_SOAK_ORACLE_OUT (default build/soak-oracle/<game>): <dir>/<name>/ holds
#   the recipe, the gate's output, its log and verdict, the level rows, the cover
#   and the row of the last check.
# Exit: 0 PASS; 2 a difference or a refused session; 3 VACUOUS; 64 SKIP
#   (binary, disc or the recording missing); 1 a step failed.
set -uo pipefail
export OPENPETE_VIBRATION=0
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/sandbox.sh
source scripts/lib/sandbox.sh

MODE="${1:-}"; shift || true
GAME=""; NAME=""; LEVEL_ARG=""; SEED=0; SPAN=2500; ALL=0; PART=1/1
while [[ $# -gt 0 ]]; do
    case "$1" in
        --game) GAME="$2"; shift 2 ;;
        --session) NAME="$2"; shift 2 ;;
        --level) LEVEL_ARG="$2"; shift 2 ;;
        --seed) SEED="$2"; shift 2 ;;
        --span) SPAN="$2"; shift 2 ;;
        --all) ALL=1; shift ;;
        --part) PART="$2"; shift 2 ;;
        -h|--help) sed -n '2,/^set -uo/s/^# \{0,1\}//p' "$0" | sed '$d'; exit 0 ;;
        *) echo "[soak-oracle] unknown argument: $1" >&2; exit 64 ;;
    esac
done
case "$GAME" in
    spyro-2) DISC=games/spyro-2/spyro-2/build/SCUS-94425.cue; LEVEL_WORD=0x80066F90 ;;
    spyro-3) DISC=games/spyro-3/spyro-3/build/SCUS-94467.cue; LEVEL_WORD=0x8006C5BC ;;
    *) echo "[soak-oracle] --game spyro-2|spyro-3" >&2; exit 64 ;;
esac
[[ "$MODE" == check && -n "$NAME$( ((ALL)) && echo all)" || "$MODE" == movie && -n "$LEVEL_ARG" ]] \
    || { echo "[soak-oracle] usage: check --game G --session NAME | --all; movie --game G --level NAME" >&2; exit 64; }
[[ "$PART" =~ ^([1-9][0-9]*)/([1-9][0-9]*)$ ]] || { echo "[soak-oracle] --part I/N" >&2; exit 64; }
FIRST="${BASH_REMATCH[1]}" EACH="${BASH_REMATCH[2]}"
if [[ $ALL -eq 1 ]]; then
    list="$(python3 -c 'import sys; sys.path.insert(0, "scripts"); import soak_session; print("\n".join(soak_session.sessions(sys.argv[1])))' "$GAME")" \
        && [[ -n "$list" ]] || { echo "[soak-oracle] $GAME has no list of sessions" >&2; exit 64; }
    worst=0; n=0
    while read -r one; do
        n=$((n + 1))
        (( n >= FIRST && (n - FIRST) % EACH == 0 )) || continue
        "$0" check --game "$GAME" --session "$one" < /dev/null
        rc=$?
        echo "[soak-oracle] $GAME $one: check rc=$rc"
        # A code of no meaning here (a signal, a missing program, a busy build)
        # is a session that was not judged: a failure like any other.
        case $rc in 0|1|2|3|64) ;; *) rc=1 ;; esac
        for c in 1 2 3 64; do
            [[ $rc -eq $c || $worst -eq $c ]] && { worst=$c; break; }
        done
    done <<< "$list"
    exit "$worst"
fi
BIN="${OPENPETE_BIN:-build/linux-release/openpete}"
OUT="${OPENPETE_SOAK_ORACLE_OUT:-build/soak-oracle/$GAME}"
[[ -x "$BIN" ]] || { echo "[soak-oracle] SKIP: binary missing: $BIN" >&2; exit 64; }
[[ -f "$DISC" ]] || { echo "[soak-oracle] SKIP: disc missing: $DISC" >&2; exit 64; }
if [[ "$MODE" == check ]]; then
    read -r LEVEL_ARG RECORDS COMPARED < <(python3 - "$GAME" "$NAME" <<'EOF'
import sys
sys.path.insert(0, "scripts")
import soak_session
session = soak_session.sessions(sys.argv[1]).get(sys.argv[2])
if session:
    print(session.level, session.records, soak_session.ends(session))
EOF
    ) || { echo "[soak-oracle] $GAME has no session $NAME" >&2; exit 64; }
fi

read -r LEVEL_NAME LEVEL < <(python3 - "$BIN" "$GAME" "$LEVEL_ARG" <<'EOF'
import sys
sys.path.insert(0, "scripts/lib")
import level_table
try:
    print(*level_table.resolve(level_table.levels(sys.argv[1], sys.argv[2]), sys.argv[3]))
except (KeyError, RuntimeError) as e:
    sys.exit(str(e))
EOF
) || { echo "[soak-oracle] unknown level $LEVEL_ARG" >&2; exit 64; }

check() {
    local t0=$SECONDS D="$OUT/$NAME" rc short=() GOLDEN="" CARD1_FIXTURE="" VBL_OFFSET=""
    rm -rf "${D:?}"
    mkdir -p "$D"
    python3 scripts/soak_session.py recipe "$GAME" "$NAME" "$D/recipe.conf" || return 1
    { read -r GOLDEN; read -r CARD1_FIXTURE; read -r VBL_OFFSET; } < <(bash -c 'source "$1" >/dev/null; printf "%s\n" "$GOLDEN" "$CARD1_FIXTURE" "$VBL_OFFSET"' _ "$D/recipe.conf")
    [[ -f "$GOLDEN" ]] || { echo "[soak-oracle] SKIP: $GAME $NAME is not recorded ($GOLDEN)" >&2; return 64; }
    # The list may shorten a session by the read that is open at its recording's end, and by nothing else.
    rc="$(awk '$NF == "pending" { print $2; exit }' "$GOLDEN.loads")"
    [[ "$COMPARED" == "${rc:-$RECORDS}" ]] || {
        echo "[soak-oracle] row: game=$GAME session=$NAME verdict=FAIL: the list compares $COMPARED records, the recording asks for ${rc:-$RECORDS} of $RECORDS"; return 2; }
    if (( COMPARED < RECORDS )); then
        rc="$(python3 -m tools.psxtrace_format vblank "$GOLDEN" "$COMPARED")" || return 1
        short=(--truncate "$((rc - VBL_OFFSET - 1))")
        # It ends there each time: the gate asks for the numbers stored for that length, and for no others.
        echo 'ENDS_THERE=1' >> "$D/recipe.conf"
    fi
    env -u OPENPETE_SOAK_MENU_EXIT -u OPENPETE_SOAK_STOP OPENPETE_ORACLE_LOG="$D/verify.log" OPENPETE_ORACLE_RESULT="$D/verdict.json" \
        OPENPETE_GUEST_COVER="$D/check.cov" OPENPETE_SOAK_LEVEL_ROWS="${LEVEL_WORD#0x}:$D/level.rows" OPENPETE_BIN="$BIN" \
        tests/harness/check_psx_oracle.sh --game "$GAME" --recipe "$D/recipe.conf" "${short[@]}" > "$D/check.out" 2>&1
    rc=$?
    [[ $rc -eq 64 ]] && { tail -3 "$D/check.out" >&2; echo "[soak-oracle] SKIP: the gate skipped" >&2; return 64; }
    python3 scripts/soak_oracle_row.py --game "$GAME" --session "$NAME" --level "$LEVEL" --dir "$D" --card "$CARD1_FIXTURE" \
        --movie "games/$GAME/bk2/soak/$NAME.bk2" --records "$RECORDS" --compared "$COMPARED" --gate-exit "$rc" | tee "$D/row.txt"
    rc=${PIPESTATUS[0]}
    echo "[soak-oracle] $GAME $NAME: $((SECONDS - t0)) s ($D/check.out)"
    return "$rc"
}

movie() {
    local name="$LEVEL_NAME-s$SEED" start vbls menu rc stop records D
    local to="games/$GAME/bk2/soak/$name.bk2"
    [[ ! -e "$to" ]] || { echo "[soak-oracle] $to stands already" >&2; return 64; }
    D="$OUT/movie-$name"
    rm -rf "${D:?}"
    mkdir -p "$D"
    local maker=scripts/make_s2_progress_card.py
    [[ "$GAME" == spyro-3 ]] && maker=scripts/make_s3_level_card.py
    python3 "$maker" --bin "$BIN" --level "$LEVEL" --out "$D/card.mcd" > "$D/card.txt" 2>&1 || {
        echo "[soak-oracle] $name: no card; see $D/card.txt" >&2; return 1; }
    start="$(python3 -c 'import sys; sys.path.insert(0, "scripts"); import soak_random_input as s; print(s.LOAD_START[sys.argv[1]])' "$GAME")"
    vbls=$((start + SPAN + 1200))
    python3 scripts/soak_random_input.py gen --game "$GAME" --level "$LEVEL_NAME" --seed "$SEED" \
        --vbls "$vbls" --prefix load --out "$D/soak.bk2" > "$D/gen.txt" || {
        echo "[soak-oracle] $name: movie generation failed" >&2; return 1; }
    menu="$(python3 scripts/soak_random_input.py menu-exit --game "$GAME")"
    OPENPETE_SANDBOX="$(op_sandbox_run_root)" OPENPETE_SOAK_MENU_EXIT="$menu" OPENPETE_SOAK_STOP="${LEVEL_WORD#0x}:$LEVEL:$SPAN" \
        op_mem_run timeout -k 10 900 "$BIN" --game "$GAME" --headless --no-config --disc "$DISC" --disc-cache 0 \
        --mute 1 --input-lock --vibration 0 --card1 "$D/card.mcd" --no-card2 \
        --bk2 "$D/soak.bk2" --bk2-record "$D/rec.bk2" --frame-limit "$vbls" > "$D/rec.log" 2>&1
    rc=$?
    if grep -q 'soak-stop: REFUSED' "$D/rec.log"; then
        echo "[soak-oracle] $name: $(grep -o 'soak-stop: REFUSED.*' "$D/rec.log")" >&2
        return 2
    fi
    stop="$(grep -o 'soak-stop: stop .*' "$D/rec.log" | head -1)"
    [[ $rc -eq 0 && -n "$stop" && -s "$D/rec.bk2" ]] || {
        echo "[soak-oracle] $name: the run (rc=$rc) did not reach its stop; see $D/rec.log" >&2; return 1; }
    records="$(sed -n 's/.* anchor_ticks=\([0-9]*\).*/\1/p' <<<"$stop")"
    cp "$D/rec.bk2" "$to"
    echo "[soak-oracle] $to; its row: $name $LEVEL_NAME $SEED $((records - 50)) - - -"
}

"$MODE"
