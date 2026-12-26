#!/usr/bin/env bash
# check_vk_validation.sh - Vulkan validation errors on the boot-to-level path
# and in the retained terrain cache's pipelines.
#
# The Vulkan validation layer reports API misuse the driver is free to tolerate:
# a fragment shader reading a varying its vertex stage never wrote, an object
# still alive at vkDestroyDevice, a barrier naming the wrong layout. None of it
# changes a pixel on the driver this runs against, so no image golden and no
# gameplay oracle can see it, and a defect of the class survives every other
# gate in the tree.
#
# One headless run per game and leg under --renderer vk with the layer loaded,
# from boot through a level load to a native screenshot. The screenshot is the
# capture request that makes the native renderer draw a real level headless:
# pipelines the terrain, moby and 2D feeders create only after a level load are
# built, used and destroyed inside the run, so the shutdown path is measured
# with them alive. Objects created only by a path no leg takes (mod
# pipelines) need their own row.
#
#   --leg=boot   (default) the game's first level as a software rasteriser
#                draws it: terrain through the walked path, no cache pipeline.
#   --leg=cache  OPENPETE_TERRAIN_CACHE_FORCE=1, which waives the cache's
#                hardware-GPU requirement: the terrain-cache pipelines, their
#                pipeline libraries (VK_EXT_graphics_pipeline_library), the
#                fast and the optimized links, and a level drawn from the
#                baked meshes.
#   --leg=filter the cache leg with --texture-filter bilinear: the filtered
#                specializations of the terrain stages and the _filt twins of
#                the scene stages, programs no other leg creates.
#   --leg=bringup OPENPETE_VK_FAULT=vram-image fails the last required object
#                of the native renderer's bring-up, which then releases what it
#                created; the run then exits 3, as without a Vulkan device.
#                An object it forgets is an error at vkDestroyDevice. No level
#                is loaded and no picture is written.
#
# Layer: VK_LAYER_PATH when the caller set it, else the pinned layer
# scripts/setup_vk_validation.sh installs, else the system's. The verdict line
# carries its version and which of the three it is. The cache and filter legs need a
# layer that knows VK_EXT_graphics_pipeline_library, read off the extension
# name in the layer's library: one that predates it reads state pointers a
# library part legally leaves NULL and faults inside the pipeline create, so
# with such a layer they are a SKIP (64) naming the setup script.
#
# Engagement, all required, else VACUOUS exit 3:
#   layer=on  the engine printed `validation layer enabled`, so the layer is
#             loaded into the instance and its messages reach the log. Without
#             it every run reads zero errors and every build passes.
#   the screenshot exists, so the native render path ran to a present
#             (every leg but bringup).
#   the `RHI setup failed` line (bringup leg), so the bring-up created its
#             objects and took the failure branch.
#   bakes>0   (cache and filter legs) the `tercache: bakes=` exit line, so the cache baked
#             sectors for the level rather than leaving terrain to the walk.
#   filt_terrain>0 and filt_scene>0
#             (filter leg) the `pipe-create` lines whose fragment stage is a
#             terrain or a psx_scene stage with a nonzero texel filter
#             (specialization constant 10).
# libs= counts the pipeline-library parts created; it is reported, not
# required, since a driver without the extension creates every pipeline whole.
# msgs= counts the layer's messages of every severity, warnings included, and
# is reported rather than bounded: a run may legitimately draw no warning. The
# layer drops a message id after its duplicate limit (10 by default on layers
# from SDK 1.3.2xx on); VK_LAYER_DUPLICATE_MESSAGE_LIMIT is set to INT32_MAX,
# a value every layer version accepts (its setting has a minimum of 1 and no
# maximum), so every count is the true count. The per-id counts follow the
# verdict line as `ids: <count>x<id> ...`.
#
# Unconsumed interface (Shader-OutputNotConsumed; id 0x609a13b on layers
# before SDK 1.3.2xx; the wording differs between layer versions): the engine
# ends each message raised inside a pipeline create with `[pipe-create #<n>]`
# (debug_cb), and the `pipe-create #<n>` line names that create's vertex and
# fragment stages. A vertex attribute the vertex stage does not declare is
# always a finding: pipe_state_fill leaves such attributes out of the list. A
# vertex output the fragment stage does not read is accepted only for a
# (vs, fs) pair in OUTPUT_PAIRS below, each a vertex stage shared with richer
# fragment stages; any other such message is a finding. findings= counts
# them; a finding is a FAIL, with the first three quoted.
#
# Criterion: error-severity messages = 0. The engine's messenger logs each
# message as `[rhi/vk] validation: <error|warning> [<id>] <text>` (debug_cb in
# core/rhi/rhi_vulkan.c); the severity word is read, never the text, which
# names the severity only on layers before SDK 1.3.2xx. Any error is a FAIL,
# with the first three quoted.
#
# Stale layer: an error whose text is `unknown VkStructureType (N)`, where N
# is a structure type the renderer defines itself because its pinned Vulkan
# headers predate the extension (the RHI_ST_* defines in
# core/rhi/rhi_vulkan.c), says only that the installed layer predates that
# extension too: a layer that knows the type checks the structure instead.
# Such an error is counted as stale= and reported, not as an error; every
# other error, an unknown type outside that list included, still fails.
#
# Verdict line per game:
#   [vk-validation] game=<g> leg=<boot|cache|filter|bringup> level=<l> vbl=<n> layer=on|off
#                   layer_version=<v> layer_from=pinned|system|env msgs=<n>
#                   errors=<n> stale=<n> unconsumed=<n> paired=<n>
#                   findings=<n> [bakes=<n> libs=<n>]
#                   [filt_terrain=<n> filt_scene=<n>] verdict=PASS|FAIL|VACUOUS
#
# Usage: tests/harness/check_vk_validation.sh [--game SLUG]
#                        [--leg=boot|cache|filter|bringup]
#                        [--build-dir=DIR]
# Exit 0 PASS, 1 FAIL, 3 VACUOUS, 64 SKIP (binary, disc, or for the cache
# and filter legs a layer that knows pipeline libraries, missing).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/tools_dir.sh
source scripts/lib/tools_dir.sh

LEG=boot CACHED=0
for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        --leg=boot|--leg=cache|--leg=filter|--leg=bringup) LEG="${a#--leg=}";;
        --leg*) echo "vk-validation: unknown leg '$a' (--leg=boot, --leg=cache, --leg=filter or --leg=bringup)" >&2; exit 2;;
    esac
done

# The filter leg is the cache leg with a filter chosen.
[[ "$LEG" == cache || "$LEG" == filter ]] && CACHED=1

GAME="$(pg_parse_game "$@")" || exit 64
pg_resolve "$GAME"

# The level each game loads and the VBL the screenshot is taken at. The boot
# leg's level is the game's first, the one every other row of the presentation
# corpus reaches through; the VBL is the freecam corpus's post-load default, by
# which --skip-to-level has finished loading and the level is drawing.
case "$GAME:$LEG" in
    *:bringup)     LEVEL=none;           VBL=60;;
    spyro-1:boot)  LEVEL=artisans;       VBL=1900;;
    spyro-1:*)     LEVEL=stone_hill;     VBL=1900;;
    spyro-2:*)     LEVEL=summer_forest;  VBL=2473;;
    spyro-3:*)     LEVEL=sunrise_spring; VBL=2473;;
    *) echo "vk-validation: SKIP ($GAME has no level row)"; exit 64;;
esac

[[ -x "$PG_BIN" && -f "$PG_DISC" ]] ||
    { echo "vk-validation: SKIP (binary or disc missing)"; exit 64; }

# vk_layer_describe MANIFEST: print "<api_version> <gpl|nogpl> <library>" for
# the validation layer MANIFEST describes, gpl when its library names
# VK_EXT_graphics_pipeline_library; fails when MANIFEST is not that layer's or
# the library is not found. A bare library name is looked up in the dynamic
# linker's cache, as the loader's dlopen resolves it.
vk_layer_describe() {
    local ver lib gpl=nogpl
    read -r ver lib < <(python3 -I - "$1" <<'PY'
import json, os, sys
try:
    layer = json.load(open(sys.argv[1]))["layer"]
except (OSError, ValueError, KeyError, TypeError):
    sys.exit(1)
if layer.get("name") == "VK_LAYER_KHRONOS_validation":
    lib = layer["library_path"]
    if "/" in lib:
        lib = os.path.join(os.path.dirname(os.path.abspath(sys.argv[1])), lib)
    print(layer["api_version"], lib)
PY
    )
    [[ -n "${lib:-}" ]] || return 1
    [[ "$lib" == */* ]] || lib="$(ldconfig -p | awk -v l="$lib" '$1 == l && !n++ { print $NF }')"
    [[ -f "$lib" ]] || return 1
    grep -qa VK_EXT_graphics_pipeline_library "$lib" && gpl=gpl
    echo "$ver $gpl $lib"
}

# The layer the run loads: LAYER_FROM, LAYER_VERSION, LAYER_GPL. LAYER_PATH is
# set for the pinned layer only and becomes the run's VK_LAYER_PATH, which
# replaces the loader's own search, so layer=on then proves the pinned layer.
LAYER_FROM=system LAYER_VERSION=none LAYER_GPL=nogpl LAYER_PATH=""
PINNED="$(openpete_tools_dir .)/vulkan-validation/explicit_layer.d"
LAYER_DIRS=("${XDG_CONFIG_HOME:-$HOME/.config}/vulkan/explicit_layer.d" /etc/vulkan/explicit_layer.d
            "${XDG_DATA_HOME:-$HOME/.local/share}/vulkan/explicit_layer.d"
            /usr/local/share/vulkan/explicit_layer.d /usr/share/vulkan/explicit_layer.d)
if [[ -n "${VK_LAYER_PATH:-}" ]]; then
    LAYER_FROM=env
    IFS=: read -ra LAYER_DIRS <<<"$VK_LAYER_PATH"
elif vk_layer_describe "$PINNED/VkLayer_khronos_validation.json" >/dev/null; then
    LAYER_FROM=pinned LAYER_PATH="$PINNED"
    LAYER_DIRS=("$PINNED")
fi
for d in "${LAYER_DIRS[@]}"; do
    for m in "$d"/*.json; do
        [[ -f "$m" ]] || continue
        desc="$(vk_layer_describe "$m")" || continue
        read -r LAYER_VERSION LAYER_GPL _ <<<"$desc"
        break 2
    done
done

if ((CACHED)) && [[ "$LAYER_GPL" != gpl ]]; then
    echo "[vk-validation] game=$GAME leg=$LEG level=$LEVEL layer_version=$LAYER_VERSION layer_from=$LAYER_FROM verdict=SKIP: this validation layer does not know VK_EXT_graphics_pipeline_library, which the terrain cache's pipelines use; run scripts/setup_vk_validation.sh"
    exit 64
fi

OUT="${PG_BUILD_DIR:-build/linux-release}/vk-validation/$GAME"
[[ "$LEG" == boot ]] || OUT="$OUT-$LEG"
mkdir -p "$OUT"
LOG="$OUT/$GAME.log"
SHOT="$OUT/boot__$VBL-vk.png"
rm -f "${OUT:?}/errors.txt"

# pg_capture deletes the log and the named output before the run and asserts
# the output after it, so a stale screenshot cannot stand in for this run's
#.
PG_CAPTURE_TIMEOUT=600
# The engine loads the layer only on request (want_validation_layer in
# core/rhi/rhi_vulkan.c); without this every run reads layer=off.
PG_CAPTURE_ENV=(OPENPETE_VK_VALIDATION=1 VK_LAYER_DUPLICATE_MESSAGE_LIMIT=2147483647)
[[ -z "$LAYER_PATH" ]] || PG_CAPTURE_ENV+=("VK_LAYER_PATH=$LAYER_PATH")
((CACHED)) && PG_CAPTURE_ENV+=(OPENPETE_TERRAIN_CACHE_FORCE=1)
FILTER=()
[[ "$LEG" == filter ]] && FILTER=(--texture-filter bilinear)
# The bringup leg boots to no level, and no picture is owed: the screenshot
# request only arms the native bring-up of a headless run.
SKIP_TO=(--skip-to-level "$LEVEL") OWED="$SHOT"
if [[ "$LEG" == bringup ]]; then
    PG_CAPTURE_ENV+=(OPENPETE_VK_FAULT=vram-image)
    SKIP_TO=() OWED=""
fi
rc=0
pg_capture "$LOG" "$OWED" -- \
    --renderer vk --mute 1 --aspect 4:3 --lod original ${FILTER[@]+"${FILTER[@]}"} \
    ${SKIP_TO[@]+"${SKIP_TO[@]}"} --screenshot-native-only \
    --screenshot-on-frame "$VBL" --screenshot-output "$OUT/boot__{n}.png" \
    --frame-limit $((VBL + 10)) </dev/null || rc=$?

if [[ ! -s "$LOG" ]]; then
    echo "[vk-validation] game=$GAME leg=$LEG level=$LEVEL vbl=$VBL verdict=VACUOUS: the run wrote no log (rc=$rc)"
    exit 3
fi

layer=off
grep -q '^\[rhi/vk\] validation layer enabled' "$LOG" && layer=on
msgs=$(grep -c '^\[rhi/vk\] validation: ' "$LOG")
ERR_LINES="$OUT/errors.txt"
grep '^\[rhi/vk\] validation: error ' "$LOG" >"$ERR_LINES"
own_types="$(sed -nE 's/^#define RHI_ST_[A-Z0-9_]+ +\(\(VkStructureType\)([0-9]+)\).*/\1/p' \
    core/rhi/rhi_vulkan.c | paste -sd'|')"
stale=0
if [[ -n "$own_types" ]]; then
    stale=$(grep -cE "unknown VkStructureType \(($own_types)\)" "$ERR_LINES")
    grep -vE "unknown VkStructureType \(($own_types)\)" "$ERR_LINES" >"$ERR_LINES.tmp"
    mv "$ERR_LINES.tmp" "$ERR_LINES"
fi
errors=$(wc -l <"$ERR_LINES")

# Vertex outputs a fragment stage may leave unread: the vertex stage serves
# other fragment stages that read them. One "<vs> <fs>" per line, .spv names;
# a *_cover / *_rim stage is its base fragment stage built with a portal
# define. The readers of the outputs each pair leaves unread:
#   psx_scene.vert   psx_scene_key.frag, hd_tex_cutout.frag
#   quad.vert        quad_key.frag, shadow_decal.frag
#   moby_rank.vert   moby_rank_cutout.frag
#   prepass.vert     prepass_cutout.frag (vUV, vQ)
#   terrain_key.vert psx_key_cutout.frag (vUV, vQ, vDrain)
#   terrain.vert, terrain_anim.vert, terrain_near.vert
#                    terrain.frag, terrain_nofold.frag,
#                    terrain_prepass_cutout.frag (vKoff, vKcls, vHd, vRim,
#                    vTexBlock, vQ)
#   terrain_cells_anim.vert, terrain_cells_near.vert
#                    terrain_nofold.frag, terrain_prepass_cutout.frag (vHd,
#                    vRim, vTexBlock)
#   terrain_dspec_fill.vert, terrain_anim_dspec_fill.vert,
#   terrain_near_dspec_fill.vert
#                    terrain.frag (vKoff, vKcls, vHd, vRim, vTexBlock, vQ)
#   terrain.vert, terrain_anim.vert, terrain_near.vert,
#   terrain_cells_anim.vert, terrain_cells_near.vert and the _dspec form of
#   each, against terrain_prepass_cutout.frag
#                    terrain.frag, terrain_nofold.frag (vNbr, read by the
#                    texel filter, which the coverage stage compiles out)
OUTPUT_PAIRS='
psx_scene.vert.spv psx_scene.frag.spv
psx_scene.vert.spv psx_scene_cover.frag.spv
psx_scene.vert.spv moby_shell.frag.spv
psx_scene.vert.spv moby_shell_intr.frag.spv
psx_scene.vert.spv hd_tex.frag.spv
psx_scene.vert.spv hd_tex_cover.frag.spv
psx_scene_filt.vert.spv psx_scene_filt.frag.spv
psx_scene_filt.vert.spv psx_scene_cover_filt.frag.spv
quad.vert.spv quad.frag.spv
quad.vert.spv quad_cover.frag.spv
quad.vert.spv quad_rim.frag.spv
quad.vert.spv quad_key.frag.spv
quad.vert.spv shadow_decal.frag.spv
moby_rank.vert.spv moby_rank.frag.spv
prepass.vert.spv terrain_prepass.frag.spv
terrain_key.vert.spv key_ident.frag.spv
terrain.vert.spv terrain_prepass.frag.spv
terrain.vert.spv terrain_key_cache.frag.spv
terrain.vert.spv terrain_key_cache_nofold.frag.spv
terrain_anim.vert.spv terrain_prepass.frag.spv
terrain_anim.vert.spv terrain_key_cache.frag.spv
terrain_near.vert.spv terrain_prepass.frag.spv
terrain_near.vert.spv terrain_key_cache.frag.spv
terrain_cells_anim.vert.spv terrain_key_cache_nofold.frag.spv
terrain_cells_near.vert.spv terrain_key_cache_nofold.frag.spv
terrain_dspec_fill.vert.spv terrain_prepass.frag.spv
terrain_anim_dspec_fill.vert.spv terrain_prepass.frag.spv
terrain_near_dspec_fill.vert.spv terrain_prepass.frag.spv
terrain.vert.spv terrain_prepass_cutout.frag.spv
terrain_anim.vert.spv terrain_prepass_cutout.frag.spv
terrain_near.vert.spv terrain_prepass_cutout.frag.spv
terrain_cells_anim.vert.spv terrain_prepass_cutout.frag.spv
terrain_cells_near.vert.spv terrain_prepass_cutout.frag.spv
terrain_dspec.vert.spv terrain_prepass_cutout.frag.spv
terrain_anim_dspec.vert.spv terrain_prepass_cutout.frag.spv
terrain_near_dspec.vert.spv terrain_prepass_cutout.frag.spv
terrain_cells_anim_dspec.vert.spv terrain_prepass_cutout.frag.spv
terrain_cells_near_dspec.vert.spv terrain_prepass_cutout.frag.spv
'
FIND_LINES="$OUT/findings.txt"
rm -f "$FIND_LINES"
# Prints "<unconsumed> <paired>" and writes each finding to FIND_LINES.
read -r unconsumed paired < <(awk -v pairs="$OUTPUT_PAIRS" -v find="$FIND_LINES" '
    BEGIN { np = split(pairs, pl, "\n"); for (i = 1; i <= np; i++) if (pl[i] != "") ok[pl[i]] = 1
            printf "" >find }
    /^\[rhi\/vk\] pipe-create #/ {
        n = $3; sub(/^#/, "", n); vs[n] = ""; fs[n] = ""
        for (i = 4; i <= NF; i++) {
            if ($i ~ /^vs=/) { v = substr($i, 4); sub(/\/.*/, "", v); vs[n] = v }
            if ($i ~ /^fs=/) { f = substr($i, 4); sub(/\/.*/, "", f); fs[n] = f }
        }
        next
    }
    /^\[rhi\/vk\] validation: / && /Shader-OutputNotConsumed|0x0*609a13b/ { msg[++m] = $0 }
    END {
        p = 0
        for (k = 1; k <= m; k++) {
            n = ""
            if (match(msg[k], /\[pipe-create #[0-9]+\]$/)) n = substr(msg[k], RSTART + 14, RLENGTH - 15)
            out = msg[k] ~ /not consumed by fragment shader/ ||
                  msg[k] ~ /output location [0-9]+ .*not an Input declared by VK_SHADER_STAGE_FRAGMENT_BIT/
            if (out && n != "" && (vs[n] " " fs[n]) in ok) { p++; continue }
            print msg[k] " (vs=" vs[n] " fs=" fs[n] ")" >>find
        }
        print m, p
    }' "$LOG")
findings=$(wc -l <"$FIND_LINES")
# Per-id counts: the MessageID number where the text carries one, else the name.
ids="$(grep '^\[rhi/vk\] validation: ' "$LOG" |
    sed -E 's/.*MessageID = (0x[0-9a-f]+).*/\1/; s/^\[rhi\/vk\] validation: [a-z]+ \[([^]]*)\].*/\1/' |
    sort | uniq -c | sort -rn | awk '{ printf "%s%sx%s", (NR > 1 ? " " : ""), $1, $2 }')"

bakes=""
((CACHED)) && bakes="$(sed -nE 's/^tercache: bakes=([0-9]+).*/\1/p' "$LOG" | tail -1)"
head="[vk-validation] game=$GAME leg=$LEG level=$LEVEL vbl=$VBL layer=$layer layer_version=$LAYER_VERSION layer_from=$LAYER_FROM msgs=$msgs errors=$errors stale=$stale unconsumed=$unconsumed paired=$paired findings=$findings"
if ((CACHED)); then
    libs="$(sed -nE 's/^\[rhi\/vk\] pipeline libraries: ([0-9]+) parts.*/\1/p' "$LOG" | tail -1)"
    head+=" bakes=${bakes:-none} libs=${libs:-0}"
fi
filt_terrain=0 filt_scene=0
if [[ "$LEG" == filter ]]; then
    # The filter is specialization constant 10 of the fragment stage.
    filt_terrain=$(grep -aE '^\[rhi/vk\] pipe-create #' "$LOG" | grep -cE ' fs=terrain[^ ]* fs\.spec=([0-9:,]*,)?10:[1-9]')
    filt_scene=$(grep -aE '^\[rhi/vk\] pipe-create #' "$LOG" | grep -cE ' fs=psx_scene[^ ]* fs\.spec=([0-9:,]*,)?10:[1-9]')
    head+=" filt_terrain=$filt_terrain filt_scene=$filt_scene"
fi

if [[ "$layer" != on ]]; then
    echo "$head verdict=VACUOUS: the validation layer did not load, so no build can fail this check"
    echo "[vk-validation]   scripts/setup_vk_validation.sh installs a pinned one for this project"
    exit 3
fi
if [[ "$LEG" == bringup ]]; then
    if ! grep -q 'RHI setup failed; continuing without native renderer' "$LOG"; then
        echo "$head verdict=VACUOUS: the injected fault did not fail the bring-up (rc=$rc); see $LOG"
        exit 3
    fi
elif [[ ! -f "$SHOT" ]]; then
    echo "$head verdict=VACUOUS: no screenshot at VBL $VBL, so the native render path did not run (rc=$rc); see $LOG"
    exit 3
fi
if ((CACHED)) && ! ((${bakes:-0})); then
    echo "$head verdict=VACUOUS: the terrain cache baked nothing, so no cache pipeline drew; see $LOG"
    exit 3
fi
if [[ "$LEG" == filter ]] && ! ((filt_terrain && filt_scene)); then
    echo "$head verdict=VACUOUS: no filtered terrain or no filtered scene pipeline was created; see $LOG"
    exit 3
fi

echo "$head verdict=$( ((errors + findings)) && echo FAIL || echo PASS)"
echo "[vk-validation]   ids: ${ids:-none}"
((stale)) && echo "[vk-validation]   stale=$stale: the installed layer predates an extension the renderer chains (unknown VkStructureType)"
((errors)) && head -3 "$ERR_LINES" | cut -c1-600 | sed 's/^/[vk-validation]   /'
((findings)) && head -3 "$FIND_LINES" | cut -c1-600 | sed 's/^/[vk-validation]   finding: /'
if ((errors + findings)); then
    echo "[vk-validation]   full log: $LOG"
    exit 1
fi
exit 0
