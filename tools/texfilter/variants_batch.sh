#!/usr/bin/env bash
# variants_batch.sh <game> <pinset A|B> <picture-keys>
# One game's batch of full-scene captures, one capture.sh run per texel
# filter at the picture keys (VARS, default every OPENPETE_TEXFILTER name:
# 0 1t 3 3i 4i 4ib). Captures go to $TF_OUT/variants/pics-<game>-<pin>/
# (lib.sh) as v<variant>-<key>-vk.png. Run inside one `timing_lock.py
# shared` hold (steps.sh does); one game process at a time. Stops at the
# first failed run.
set -u
GAME="${1:?game}"; PIN="${2:?pinset}"; PK="${3:?picture keys}"
# shellcheck source=tools/texfilter/lib.sh
source "$(dirname "${BASH_SOURCE[0]}")/lib.sh"
OUT="$TF_OUT/variants/pics-$GAME-$PIN"
mkdir -p "$OUT"
for var in ${VARS:-0 1t 3 3i 4i 4ib}; do
    bash "$TF_DIR/capture.sh" "$GAME" "$OUT" "v$var" "$PK" "$var" "$PIN" || exit 1
done
echo "variants_batch $GAME $PIN done"
