# shellcheck shell=bash
# mods_memory_rungs.sh - the memory section of check_mods.sh: the picture does
# not depend on where a moby or a model lies. SOURCED by
# tests/harness/check_mods.sh (helpers say/ok/bad, pg_capture, $WORK, $MODS_SRC,
# $PG_GAME, KEY0); every game, two runs one after the other.
#
# mods/arena-mobys lets the game draw the level's moby array, its mobys'
# models and the player's model from copies past 0x80800000 in mod memory,
# where a mod's blocks lie as soon as it, or the mods before it, took 1 MiB.
# One view a game with a moby's shadow and the player's in it; Spyro 3's lies
# over a reflecting floor. Pass: a tick's picture and one half a tick on, two
# VBLs later, equal the run's without the mod at every pixel. Engagement: the
# mod logs copies past the address, and in both runs the native walk of either
# kind of shadow builds triangles on every compared tick.

# mm_view: the game's movie and VBL.
mm_view() {
    case "$PG_GAME" in
        spyro-1) echo dark-hollow-shadow-2 1811 ;;
        spyro-2) echo crushs-dungeon 1839 ;;
        spyro-3) echo icy-peak-reflective-mirror 2463 ;;
    esac
}

# mm_run <tag> <mods dir> <movie> <vbl>: $WORK/mm/<tag>-<vbl>-vk.png, the half-tick one at vbl + 2, the log <tag>.log.
mm_run() {
    local -a PG_CAPTURE_ENV=(OPENPETE_TERRAIN_CACHE_FORCE=1 "OPENPETE_PIPELINE_LIBRARY=${OPENPETE_PIPELINE_LIBRARY:-0}"
                             OPENPETE_SHADOW_VERIFY=1 "OPENPETE_SHADOW_VERIFY_FRAME=$(($4 - 2 - KEY0))")
    local PG_CAPTURE_TIMEOUT=600 o="$WORK/mm/$1"
    pg_capture "$o.log" "$o-$4-vk.png,$o-$(($4 + 2))-vk.png" -- \
        --mute 1 --vibration 0 --no-card --aspect 16:9 --mods-dir "$2" --bk2 "$PG_BK2_DIR/$3.bk2" \
        --screenshot-native-only --screenshot-on-frame "$4" --screenshot-intermediate-on-frame $(($4 + 2)) \
        --screenshot-output "$o-{n}.png" --frame-limit $(($4 + 4))
}

# mm_shadows <tag> <kind>: the fewest triangles the walk built for that kind of shadow on a compared tick of the run.
mm_shadows() {
    sed -nE "s/^\[shadow-($2) f=[0-9]+\] .*native=([0-9]+) .*/\2/p" "$WORK/mm/$1.log" | sort -n | head -1
}

say "memory: mobys and models past 0x80800000 draw as their originals do on $PG_GAME"
read -r mm_movie mm_vbl <<< "$(mm_view)"
mkdir -p "$WORK/mm/none" "$WORK/mm/mods"
: > "$WORK/mm/none/enabled.txt"
# A copy without .build: an object left there would load as it is where the game finds no compiler.
cp -r "$MODS_SRC/arena-mobys" "$WORK/mm/mods/"
rm -rf "${WORK:?}/mm/mods/arena-mobys/.build"
echo arena-mobys > "$WORK/mm/mods/enabled.txt"
if ! mm_run stock "$WORK/mm/none" "$mm_movie" "$mm_vbl" || ! mm_run moved "$WORK/mm/mods" "$mm_movie" "$mm_vbl"; then
    bad "memory: a run failed"
    tail -n 3 "$WORK"/mm/*.log
else
    mm_at="$(sed -n 's/.*mod:arena-mobys: drawing from mod memory: //p' "$WORK/mm/moved.log" | head -1)"
    mm_low="$(printf '%s\n' "$mm_at" | grep -oE '[0-9A-F]{8}' | sort | head -1)"
    if [[ "$mm_low" > 807FFFFF ]]; then
        ok "memory: $mm_at"
    else
        bad "memory: the fixture left something below 0x80800000: ${mm_at:-no line}"
    fi
    for mm_t in stock moved; do
        mm_m="$(mm_shadows "$mm_t" moby)"
        mm_p="$(mm_shadows "$mm_t" 'player|spyro')"
        if [ "${mm_m:-0}" -gt 0 ] && [ "${mm_p:-0}" -gt 0 ]; then
            ok "memory: $mm_t: $mm_m triangles for the mobys' shadows, $mm_p for the player's"
        else
            bad "memory: $mm_t: ${mm_m:-no} triangles for the mobys' shadows, ${mm_p:-no} for the player's"
        fi
    done
    for mm_v in "$mm_vbl" $((mm_vbl + 2)); do
        mm_px="$(python3 - "$WORK/mm/stock-$mm_v-vk.png" "$WORK/mm/moved-$mm_v-vk.png" <<'PY'
import sys
import numpy as np
from PIL import Image
a, b = (np.asarray(Image.open(p).convert("RGB")).astype(int) for p in sys.argv[1:])
print(int((abs(a - b).max(2) > 0).sum()) if a.shape == b.shape else "all")
PY
)"
        if [ "$mm_px" = 0 ]; then
            ok "memory: VBL $mm_v: equal at every pixel"
        else
            bad "memory: VBL $mm_v: ${mm_px:-no} pixels differ from the run without the mod"
        fi
    done
fi
