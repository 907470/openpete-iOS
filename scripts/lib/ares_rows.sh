# ares_rows.sh - the recipes that put a card or a movie before the attract
# demo's recorders. SOURCED by games/<game>/*.conf after the
# game's oracle.conf there, which sets GOLDEN, CAPTURE_ARGS, CARD_ACTIVE,
# CONSUME_PC and RCNT2_PC.

# op_ares_row NAME FRAMES [CARD [MOVIE]]: the set psxtrace-NAME.bin of FRAMES
# records, beside the demo's.
#   CARD   what slot 1 holds at the boot; slot 2 is empty. The reference
#          imports it, openpete runs on a scratch copy of it. "-" is no card. A
#          name without a slash is a file of the demo's folder: the card
#          another set's capture left, or one this set's recipe makes.
#          The card each side leaves is compared (CARD1_END), every card
#          command is recorded, and with a movie the game's reads of root
#          counter 2 are recorded and answered from the recording.
#   MOVIE  a .bk2, played by both sides row j of group E, E the entries of the
#          game's pad reader (CONSUME_PC).
op_ares_row() {
    local folder arg; local -a args=()
    folder="$(dirname "$GOLDEN")"
    GOLDEN="$folder/psxtrace-$1.bin" FRAMES="$2" DEMO_VBLS=""   # the demo's alone
    [[ "${3:--}" == - ]] || {
        CARD1_FIXTURE="$3"
        [[ "$3" == */* ]] || CARD1_FIXTURE="$folder/$3"
        CARD1_END="$GOLDEN.card1-end.mcd"
        for arg in "${CAPTURE_ARGS[@]}"; do [[ "$arg" == --no-card ]] || args+=("$arg"); done
        CAPTURE_ARGS=("${args[@]}" --card-active "$CARD_ACTIVE" --card-import "$CARD1_FIXTURE" --card-export-end --card-window)
        RUN_ARGS=(--no-card2)
    }
    [[ -z "${4:-}" ]] || {
        MOVIE="$4"
        CAPTURE_ARGS+=(--bk2 "$MOVIE" --bk2-consume-pc "$CONSUME_PC")
        [[ "${3:--}" == - ]] || CAPTURE_ARGS+=(--rcnt2-pc "$RCNT2_PC")
        RUN_ARGS+=(--bk2 "$MOVIE")
    }
}

# op_ares_session GAME NAME RECORDS [FOLDER]: a recorded play session, a row of
# games/GAME/bk2/soak/sessions.txt, in FOLDER, by default one of its own beside
# the demo. Its card is made from the row where it is missing. One level's play leaves regions
# constant and starts few streams, so the demo's bounds on both do not hold.
op_ares_session() {
    GOLDEN="${4:-$(dirname "$GOLDEN")/soak/$2}/_"
    op_ares_row "$2" "$3" "card.mcd" "games/$1/bk2/soak/$2.bk2"
    SOAK_GAME="$1" SOAK_SESSION="$2"
    # The gate and scripts/capture_golden.sh read these.
    # shellcheck disable=SC2034
    MODE_RT_CLEARED_MIN=0 READS_RT_CLEAR_MAX=0 CONSTANT_REGIONS_REASON="a play session in one level"
    card1_fixture_make() { python3 scripts/soak_session.py card "$SOAK_GAME" "$SOAK_SESSION" "$1"; }
}
