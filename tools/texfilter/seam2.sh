#!/usr/bin/env bash
# seam2.sh: the seam-energy recapture on savestate windows (seam2-windows.tsv).
#   seam2.sh chain <game> <seg>     savestate chain, nearest under pin set A:
#       seg 1 boots, captures window 1's first two keys (the from-boot copy
#       the load check compares) and saves w1's state; seg j (2..4) loads
#       w(j-1) and saves wj. One game process.
#   seam2.sh run <game> <pin> <variant> <window>...
#       per window: load its state at feed key 2 and capture its keys, scored
#       paths only (--render-paths terrain,cyclorama). One process at a time.
#   seam2.sh boot <game> <window>
#       save the window's state from a run that boots (Spyro 1: a run that
#       loaded a state never leaves the title again).
# Captures: $S/<game>-<pin>/<window>/v<variant>-<key>-vk.png, S =
# $TF_OUT/seam2 (lib.sh); states under $S/states, cards under $S/cards.
# score2.py scores 0 (nearest), u (untextured mask) and its --vars variants.
set -u
# shellcheck source=tools/texfilter/lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
S="$TF_OUT/seam2"
WIN="$TF_DIR/seam2-windows.tsv"
CAPW="$TF_DIR/capture.sh"
RP=(--render-paths terrain,cyclorama)
row() { awk -v g="$1" -v w="$2" '$1==g && $2==w' "$WIN"; }
st() { echo "$S/states/$1-$2.state"; }
mkdir -p "$S/states"
# Spyro 1's states hold its card: every run of a game uses one card
# directory, restored from the copy taken after chain segment 1.
[[ "${2:-}" == spyro-1 ]] && export STATE_LOAD_AT=4200
export CARD_DIR="$S/cards/${2:-none}" CARD_SEED="$S/cards/${2:-none}.seed"
case "${1:?chain|run}" in
chain)
    g="${2:?game}"; seg="${3:?seg}"
    if [[ "$seg" == 1 ]]; then
        read -r _ _ at keys <<<"$(row "$g" w1)"
        k2="$(cut -d, -f1-2 <<<"$keys")"
        STATE_OUT="$(st "$g" w1)" STATE_AT="$at" \
            CARD_SEED= bash "$CAPW" "$g" "$S/$g-A/boot" v0 "$k2" 0 A -- "${RP[@]}" || exit 1
        mkdir -p "$CARD_SEED"
        if compgen -G "$CARD_DIR/*" >/dev/null; then cp -f "$CARD_DIR"/* "$CARD_SEED"/; fi
    else
        p=$((seg - 1))
        read -r _ _ at _ <<<"$(row "$g" "w$seg")"
        STATE_IN="$(st "$g" "w$p")" STATE_OUT="$(st "$g" "w$seg")" STATE_AT="$at" \
            bash "$CAPW" "$g" "$S/$g-A/chain$seg" v0 "$at" 0 A -- "${RP[@]}"
    fi ;;
run)
    g="${2:?game}"; pin="${3:?pin}"; var="${4:?variant}"; shift 4
    for w in "$@"; do
        read -r _ _ _ keys <<<"$(row "$g" "$w")"
        [[ -n "$keys" ]] || { echo "seam2: no window $g $w" >&2; exit 64; }
        read -r _ _ at _ <<<"$(row "$g" "$w")"
        sin="$(st "$g" "$w")"; [[ "$at" == - ]] && sin=
        STATE_IN="$sin" \
            bash "$CAPW" "$g" "$S/$g-$pin/$w" "v$var" "$keys" "$var" "$pin" -- "${RP[@]}" || exit 1
    done ;;
boot)
    g="${2:?game}"; w="${3:?window}"
    read -r _ _ at _ <<<"$(row "$g" "$w")"
    STATE_OUT="$(st "$g" "$w")" STATE_AT="$at" \
        bash "$CAPW" "$g" "$S/$g-A/boot-$w" v0 "$at" 0 A -- "${RP[@]}" ;;
*) echo "seam2: chain|run|boot" >&2; exit 64 ;;
esac
