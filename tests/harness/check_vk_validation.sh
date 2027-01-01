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
#                the scene stages, programs no other leg creates; then, in the
#                same run, sharp-bilinear, jinc2 and xbr, each with a picture.
#   --leg=numbers the cache leg with a mod's texture filters that read numbers
#                from its settings: the uniform block beside the image at set 0,
#                at an offset of its own for each of two filters of one text,
#                and new values from picture to picture. A headless run composes
#                for its captures alone, so it takes eight.
#   --leg=bringup OPENPETE_VK_FAULT=vram-image fails the last required object
#                of the native renderer's bring-up, which then releases what it
#                created; the run then exits 3, as without a Vulkan device.
#                An object it forgets is an error at vkDestroyDevice. No level
#                is loaded and no picture is written.
#   --leg=live   a window on a private Xvfb display, one present per VBL on the
#                host loop, along Spyro 1's exit-level movie: the scene into the
#                window's image with a SCENE filter and two COMPOSITE filters
#                (live_present_mods.sh ab-filter-taps) and the dev overlay over
#                them, a pause whose frozen backdrop is made again when the
#                window is resized under it, the load of a second level, and
#                there the supersampled target, resized as well
#                (OPENPETE_RESIZE_AT_VBL).
#   --leg=eager  composed ahead of the present by the present thread, which
#                ends each picture in a stage image: direct, then supersampled.
#   --leg=record --resolution, then the supersampled target of one, under
#                --record, which reads each picture back and keeps composing
#                ahead off. A recording pins the extent of the window's image,
#                so a resize makes the image again at the size it had.
#
# The windowed legs (live, eager, record) add the layer's synchronization
# validation: a barrier that names the right layouts and a wrong stage or
# access is an error there and silent without it. They judge the use of the
# API and no pixel: a pass that clears a picture it should keep is valid and
# leaves them green, and the image rows of check_live_present_ab.sh refuse it.
# No windowed leg draws a mod's HUD text, and no filter in them reads the last
# present, though each keeps its copy of it. The layer reported nothing
# for an empty source scope in the barrier directly after a render pass, so no
# leg vouches for the source stage of such a barrier. What each leg does see is proven
# by faults that tests/harness/live_present_faults.py plants, one leg each:
#   barrier_missing: The window image is sampled by a filter without the transition to the sampled layout.
#   barrier_layout: The pass that resumes the window image names the sampled layout as the one it leaves.
#   barrier_stage: The transition a filter samples the window image after waits in the vertex stage, not the fragment stage that samples.
#   barrier_source: The barrier after a filter's picture is blitted into the window image waits for nothing, not for the blit.
#   resize_set_kept: After a resize a filter's input set still names the view of the window image that is gone.
#   resize_backdrop_busy: The backdrop a resize displaced is destroyed while the present before may still draw it.
#   stage_layout (eager): A stage image is left as the blit wrote it, not in the layout the present step reads it in.
#   record_layout (record): A recording copies the window image as if it lay in the sampled layout.
#
# Layer: VK_LAYER_PATH when the caller set it, else the pinned layer
# scripts/setup_vk_validation.sh installs, else the system's. The verdict line
# carries its version and which of the three it is. The cache, filter and numbers legs need a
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
#             (the headless legs but bringup).
#   sync=on   (windowed legs) the layer's own status message lists
#             synchronization validation among its enables.
#   arms      (windowed legs) presents through both compose arms the leg
#             names, off the `compose arms:` exit line.
#   recreates>=2 (windowed legs) the `swapchain census:` exit line, so
#             each resize made the window's image again.
#   the filters of ab-filter-taps armed, and the run reached its --frame-limit
#             (windowed legs).
#   backdrops>1 and levels>1 (live leg) the `[freeze-bd]` exit line and the
#             level overlays the game loaded.
#   staged>0  (eager leg) presents that ended in a stage image.
#   recorded>0 (record leg) the frames of the recording's `finalized` line.
#             An error the layer reported is a FAIL whether or not the leg
#             engaged in all of these.
#   the `RHI setup failed` line (bringup leg), so the bring-up created its
#             objects and took the failure branch.
#   bakes>0   (cache, filter and numbers legs) the `tercache: bakes=` exit line, so the cache baked
#             sectors for the level rather than leaving terrain to the walk.
#   filt_terrain>0 and filt_scene>0
#             (filter leg) the `pipe-create` lines whose fragment stage is a
#             terrain or a psx_scene stage with a nonzero texel filter
#             (specialization constant 31).
#   filters=2 and sets>6
#             (numbers leg) the filters that the device read numbers for, and
#             the different sets of numbers it read.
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
#   [vk-validation] game=<g> leg=<boot|cache|filter|numbers|bringup> level=<l> vbl=<n> layer=on|off
#                   layer_version=<v> layer_from=pinned|system|env msgs=<n>
#                   errors=<n> stale=<n> unconsumed=<n> paired=<n>
#                   findings=<n> [bakes=<n> libs=<n>]
#                   [filt_terrain=<n> filt_scene=<n>]
#                   [sync=on|off arms=<arm>:<n>,<arm>:<n> recreates=<n>
#                   staged=<n> recorded=<n> backdrops=<n> levels=<n>] verdict=PASS|FAIL|VACUOUS
#
# Usage: tests/harness/check_vk_validation.sh [--game SLUG]
#                        [--leg=boot|cache|filter|numbers|bringup|live|eager|record]
#                        [--build-dir=DIR]
# Exit 0 PASS, 1 FAIL, 3 VACUOUS, 64 SKIP (binary or disc missing, for the
# cache, filter and numbers legs a layer that knows pipeline libraries, for the windowed
# legs xvfb-run, or a game without the live leg's movie).
set -u
cd "$(dirname "$0")/../.."
# shellcheck source=scripts/lib/game.sh
source scripts/lib/game.sh
# shellcheck source=scripts/lib/tools_dir.sh
source scripts/lib/tools_dir.sh

LEG=boot CACHED=0 LIVE=0
pg_only "--game: --game= --build-dir= --leg=" "$@" || exit 2
for a in "$@"; do
    case "$a" in
        --build-dir=*) PG_BUILD_DIR="${a#--build-dir=}";;
        --leg=boot|--leg=cache|--leg=filter|--leg=numbers|--leg=bringup|--leg=live|--leg=eager|--leg=record) LEG="${a#--leg=}";;
        --leg*) echo "vk-validation: unknown leg '$a' (--leg=boot, cache, filter, numbers, bringup, live, eager or record)" >&2; exit 2;;
    esac
done

# The filter and numbers legs are the cache leg with a filter chosen.
[[ "$LEG" == cache || "$LEG" == filter || "$LEG" == numbers ]] && CACHED=1
case "$LEG" in live|eager|record) LIVE=1;; esac

GAME="$(pg_parse_game "$@")" || exit 2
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
FILTER=() SHOTS="$VBL"
if [[ "$LEG" == filter ]]; then
    # A headless run composes for its captures alone, so each filter has one. The
    # switch counts VBLs, the captures the movie's key, which is ahead of them.
    KEY0=573
    [[ "$GAME" != spyro-1 ]] || KEY0=0
    FILTER=(--texture-filter bilinear)
    SHOTS="$((VBL - 120)),$((VBL - 80)),$((VBL - 40)),$VBL"
    for v in ${SHOTS//,/ }; do rm -f "${OUT:?}/boot__$v-vk.png"; done
    PG_CAPTURE_ENV+=("OPENPETE_LIVE_SWITCH=$((VBL - 110 - KEY0)):texture_filter=sharp-bilinear,$((VBL - 70 - KEY0)):texture_filter=jinc2,$((VBL - 30 - KEY0)):texture_filter=xbr")
fi
if [[ "$LEG" == numbers ]]; then
    # A float, an int and a bool of each filter; the first filter's change every
    # 20 ticks up to a tick behind the last picture, whatever the level's load takes.
    rm -rf "${OUT:?}/mods"
    mkdir -p "$OUT/mods/vk-numbers"
    echo vk-numbers > "$OUT/mods/enabled.txt"
    {
        printf '[mod]\nid = "vk-numbers"\nname = "vk-numbers"\nversion = "1"\ngame = ["spyro-1", "spyro-2", "spyro-3"]\napi = 14\nstate = "none"\nrunahead = "pure"\nsim_mutative = false\n'
        for f in one two; do
            printf '\n[[config]]\nkey = "%s.soft"\ntype = "float"\ndefault = 0.5\nmin = 0.0\nmax = 1.0\n' "$f"
            printf '\n[[config]]\nkey = "%s.turns"\ntype = "int"\ndefault = 1\nmin = 1\nmax = 4\n' "$f"
            printf '\n[[config]]\nkey = "%s.across"\ntype = "bool"\ndefault = true\n' "$f"
            printf '\n[[filter]]\nname = "%s"\nshader = "numbers.glsl"\nfootprint = "2x2"\npicks = 4\nsees = "nothing"\n' "$f"
            printf 'params = { soft = "%s.soft", turns = "%s.turns", across = "%s.across" }\n' "$f" "$f" "$f"
        done
        printf '\n[texture_filter]\nlabel = "numbers"\n\n[texture_filter.channels]\nany = "one"\nmoby = "two"\n'
    } > "$OUT/mods/vk-numbers/mod.toml"
    cat > "$OUT/mods/vk-numbers/numbers.glsl" <<'GLSL'
void op_filter(vec2 f, vec2 px, inout ivec2 at[OP_PICKS], inout float w[OP_PICKS])
{
    vec2 g = f;
    for (int i = 0; i < turns; i++) g = mix(step(0.5, g), g, soft);
    if (!across) g.x = step(0.5, f.x);
    at[0] = ivec2(0, 0);  w[0] = (1.0 - g.x) * (1.0 - g.y);
    at[1] = ivec2(1, 0);  w[1] = g.x * (1.0 - g.y);
    at[2] = ivec2(0, 1);  w[2] = (1.0 - g.x) * g.y;
    at[3] = ivec2(1, 1);  w[3] = g.x * g.y;
}
GLSL
    steps="" SHOTS=""
    for ((v = VBL - 280; v <= VBL; v += 40)); do SHOTS+="${SHOTS:+,}$v"; done
    for ((t = 300; t < VBL; t += 60)); do
        steps+="$t:vk-numbers:one.soft=0.$((t / 60 % 9 + 1)):l,$((t + 20)):vk-numbers:one.turns=$((t / 60 % 4 + 1)):l,$((t + 40)):vk-numbers:one.across=$((t / 60 % 2)):l,"
    done
    PG_CAPTURE_ENV+=("OPENPETE_MODS_CFG_APPLY=${steps%,}" OPENPETE_LOG=mods:debug)
    FILTER=(--texture-filter mod:vk-numbers --mods-dir "$OUT/mods")
fi
rc=0
if ((LIVE)); then
    # shellcheck source=scripts/lib/xvfb.sh
    source scripts/lib/xvfb.sh
    # shellcheck source=scripts/lib/sandbox.sh
    source scripts/lib/sandbox.sh
    # shellcheck source=scripts/lib/live_leg.sh
    source scripts/lib/live_leg.sh
    # shellcheck source=tests/harness/live_present_mods.sh
    source tests/harness/live_present_mods.sh
    op_xvfb_prefix vk-validation 1600x1200
    # shellcheck source=scripts/lib/build_lock.sh
    source scripts/lib/build_lock.sh
    op_build_read_lock "$PG_BIN" vk-validation || exit 1
    LOG="$OUT/leg/run.log"
    # The layer's messages of severity info, where its status message lists
    # what it validates, reach only a log of its own.
    LAYER_LOG="$OUT/layer.log"
    rm -f "${LAYER_LOG:?}"
    rm -rf "${OUT:?}/mods"; mkdir -p "$OUT/mods"
    lp_write_mod ab-filter-taps "$OUT/mods" || exit 1
    ARMS=(direct ssaa) LIMIT=$((VBL + 140))
    SWITCHES="$((VBL + 60)):ssaa=1" RESIZES="$((VBL + 20)):800x600,$((VBL + 80)):640x448"
    case "$LEG" in
        live)
            # The movie pauses at VBL 1631 and leaves the level at 1689.
            MOVIE="games/$GAME/bk2/exit-level.bk2"
            [[ -f "$MOVIE" ]] || { echo "vk-validation: SKIP ($GAME has no $MOVIE)"; exit 64; }
            # The backdrop's size follows the widen, so the window gets wider.
            LEG_ARGS=(--render-fps 0 --bk2 "$MOVIE") LIMIT=2380
            SWITCHES="2300:ssaa=1" RESIZES="1644:960x540,2330:640x448";;
        eager)
            # A tenth of the tick rate, once the level is loaded, leaves a
            # software rasteriser under the layer the time in which scenes are
            # composed ahead of their present.
            LEG_ARGS=(--render-fps 120 --vsync 0) SWITCHES+=",$((VBL - 5)):tick_scale=0.1";;
        record)
            ARMS=(base base-ssaa)
            LEG_ARGS=(--render-fps 0 --resolution 480x224 --record "$OUT/leg/clip.mkv");;
    esac
    # The layer's switch for synchronization validation has two names, by version.
    # What a shader reads through its descriptors counts only under a switch of
    # its own: without it a wrong wait stage before a filter's read passes.
    LIVE_ENV=()
    for e in "${PG_CAPTURE_ENV[@]}" VK_LAYER_VALIDATE_SYNC=1 VK_LAYER_SYNCVAL_SHADER_ACCESSES_HEURISTIC=1 \
             VK_LAYER_ENABLES=VK_VALIDATION_FEATURE_ENABLE_SYNCHRONIZATION_VALIDATION_EXT \
             VK_LAYER_DEBUG_ACTION=VK_DBG_LAYER_ACTION_LOG_MSG VK_LAYER_REPORT_FLAGS=info \
             "VK_LAYER_LOG_FILENAME=$LAYER_LOG" OPENPETE_DEVUI_OPEN=1 \
             "OPENPETE_LIVE_SWITCH=$SWITCHES" "OPENPETE_RESIZE_AT_VBL=$RESIZES"; do
        LIVE_ENV+=(--env "$e")
    done
    op_leg "$OUT/leg" live "${LIVE_ENV[@]}" -- \
        --renderer vk --lod original --no-card --window 640x448 --skip-to-level "$LEVEL" \
        --mods-dir "$OUT/mods" --mods ab-filter-taps --frame-limit "$LIMIT" "${LEG_ARGS[@]}" || rc=$?
    rc="$(cat "$OUT/leg/rc" 2>/dev/null || echo "$rc")"
else
    # The bringup leg boots to no level, and no picture is owed: the screenshot
    # request only arms the native bring-up of a headless run.
    SKIP_TO=(--skip-to-level "$LEVEL") OWED="$SHOT"
    if [[ "$LEG" == bringup ]]; then
        PG_CAPTURE_ENV+=(OPENPETE_VK_FAULT=vram-image)
        SKIP_TO=() OWED=""
    fi
    pg_capture "$LOG" "$OWED" -- \
        --renderer vk --mute 1 --aspect 4:3 --lod original ${FILTER[@]+"${FILTER[@]}"} \
        ${SKIP_TO[@]+"${SKIP_TO[@]}"} --screenshot-native-only \
        --screenshot-on-frame "$SHOTS" --screenshot-output "$OUT/boot__{n}.png" \
        --frame-limit $((VBL + 10)) </dev/null || rc=$?
fi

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
#   psx_scene_filt.vert with (words), a scene stage with a mod's texture filter
#   built in, which has no file: as with the engine's own two stages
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
psx_scene_filt.vert.spv (words)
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
# Print "<count>x<id> ..." of the messages on stdin: the MessageID number
# where the text carries one, else the name.
id_counts() {
    sed -E 's/.*MessageID = (0x[0-9a-f]+).*/\1/; s/^\[rhi\/vk\] validation: [a-z]+ \[([^]]*)\].*/\1/' |
        sort | uniq -c | sort -rn | awk '{ printf "%s%sx%s", (NR > 1 ? " " : ""), $1, $2 }'
}
ids="$(grep '^\[rhi/vk\] validation: ' "$LOG" | id_counts)"

bakes=""
((CACHED)) && bakes="$(sed -nE 's/^tercache: bakes=([0-9]+).*/\1/p' "$LOG" | tail -1)"
head="[vk-validation] game=$GAME leg=$LEG level=$LEVEL vbl=$VBL layer=$layer layer_version=$LAYER_VERSION layer_from=$LAYER_FROM msgs=$msgs errors=$errors stale=$stale unconsumed=$unconsumed paired=$paired findings=$findings"
if ((CACHED)); then
    libs="$(sed -nE 's/^\[rhi\/vk\] pipeline libraries: ([0-9]+) parts.*/\1/p' "$LOG" | tail -1)"
    head+=" bakes=${bakes:-none} libs=${libs:-0}"
fi
filt_terrain=0 filt_scene=0
if [[ "$LEG" == filter ]]; then
    # The filter is specialization constant 31 of the fragment stage.
    filt_terrain=$(grep -aE '^\[rhi/vk\] pipe-create #' "$LOG" | grep -cE ' fs=terrain[^ ]* fs\.spec=([0-9:,]*,)?31:[1-9]')
    filt_scene=$(grep -aE '^\[rhi/vk\] pipe-create #' "$LOG" | grep -cE ' fs=psx_scene[^ ]* fs\.spec=([0-9:,]*,)?31:[1-9]')
    # The engine's own filters that were drawn, by the change to each.
    builtin=0
    drawn="$(grep -aoE 'native: texture-filter -> mod filter [0-9a-f]{8}' "$LOG" | sed 's/.* //' | paste -sd' ')"
    wanted="$(sed -nE 's/.*\.key = "([0-9a-f]{8}).*/\1/p' core/mods/mod_filter_builtin.c | paste -sd' ')"
    [[ "$drawn" != "$wanted" ]] || for v in ${SHOTS//,/ }; do [[ "$v" == "${SHOTS%%,*}" || ! -s "$OUT/boot__$v-vk.png" ]] || builtin=$((builtin + 1)); done
    head+=" filt_terrain=$filt_terrain filt_scene=$filt_scene builtin=$builtin"
fi
# How many filters read numbers, and how many sets of them the picture had.
own=0 sets=0
if [[ "$LEG" == numbers ]]; then
    own=$(grep -aoE 'texture filter [0-9a-f]{16} draws with the numbers' "$LOG" | sort -u | wc -l)
    sets=$(grep -aoE 'texture filter [0-9a-f]{16} draws with the numbers .*' "$LOG" | sort -u | wc -l)
    head+=" filters=$own sets=$sets"
fi

if ((LIVE)); then
    sync=off
    grep -aq 'Current Enables:.*SYNCHRONIZATION_VALIDATION' "$LAYER_LOG" 2>/dev/null && sync=on
    arm_line="$(grep -a 'compose arms: ' "$LOG" | tail -1)"
    arm_n=()
    for arm in "${ARMS[@]}"; do arm_n+=("$(sed -nE "s/.* $arm=([0-9]+).*/\1/p" <<<"$arm_line")"); done
    staged="$(sed -nE 's/.*ends: stage=([0-9]+).*/\1/p' <<<"$arm_line")"
    recreates="$(sed -nE 's/^\[rhi\/vk\] swapchain census: ([0-9]+) recreates.*/\1/p' "$LOG" | tail -1)"
    recorded="$(sed -nE 's/.* finalized .*: ([0-9]+) frame\(s\) captured.*/\1/p' "$LOG" | tail -1)"
    backdrops="$(sed -nE 's/^\[freeze-bd\] rendered=([0-9]+).*/\1/p' "$LOG" | tail -1)"
    levels="$(grep -aoE 'active overlay: .* -> level_[0-9]+' "$LOG" | sed 's/.*-> //' | sort -u | wc -l)"
    head+=" sync=$sync arms=${ARMS[0]}:${arm_n[0]:-none},${ARMS[1]}:${arm_n[1]:-none} recreates=${recreates:-none} staged=${staged:-none} recorded=${recorded:-none} backdrops=${backdrops:-none} levels=$levels"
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
elif ((LIVE && !(errors + findings))); then
    why=""
    [[ "$sync" == on ]] || why="the layer did not report synchronization validation enabled"
    ((${arm_n[0]:-0} && ${arm_n[1]:-0})) || why="no present through one of the arms ${ARMS[*]}"
    ((${recreates:-0} >= 2)) || why="the resizes made the window's image again ${recreates:-0} time(s), not twice"
    grep -q 'ab-filter-taps: 3 passes armed' "$LOG" || why="the filters of ab-filter-taps did not arm"
    [[ "$LEG" != live ]] || ((${backdrops:-0} > 1 && levels > 1)) || why="the frozen backdrop was not made again by the resize, or no second level was loaded"
    [[ "$LEG" != eager ]] || ((${staged:-0})) || why="no present ended in a stage image"
    [[ "$LEG" != record ]] || ((${recorded:-0})) || why="no present was recorded"
    grep -q '^openpete-exit: reason=frame-limit ' "$LOG" || why="the run ended before its frame limit"
    # A time limit stops the run with 124 or 137, which says nothing of the build.
    if ((rc)) && [[ "$rc" != 124 && "$rc" != 137 ]]; then
        echo "$head verdict=FAIL: the run exited $rc; see $LOG"
        exit 1
    fi
    if [[ -n "$why" ]]; then
        echo "$head verdict=VACUOUS: $why (rc=$rc); see $LOG"
        exit 3
    fi
elif ((!LIVE)) && [[ ! -f "$SHOT" ]]; then
    echo "$head verdict=VACUOUS: no screenshot at VBL $VBL, so the native render path did not run (rc=$rc); see $LOG"
    exit 3
fi
if ((CACHED)) && ! ((${bakes:-0})); then
    echo "$head verdict=VACUOUS: the terrain cache baked nothing, so no cache pipeline drew; see $LOG"
    exit 3
fi
if [[ "$LEG" == filter ]] && ((builtin != 3)); then
    echo "$head verdict=VACUOUS: wanted are the three filters of mod_filter_builtin.c in turn (${wanted:-none}), with a picture each; drawn: ${drawn:-none}; see $LOG"
    exit 3
fi
if [[ "$LEG" == filter ]] && ! ((filt_terrain && filt_scene)); then
    echo "$head verdict=VACUOUS: no filtered terrain or no filtered scene pipeline was created; see $LOG"
    exit 3
fi
if [[ "$LEG" == numbers ]] && ! ((own == 2 && sets > 6)); then
    echo "$head verdict=VACUOUS: wanted are two filters that read numbers, and more than 6 sets of them; see $LOG"
    exit 3
fi

# A run cut off by its limit, or one pg_capture refused, says nothing of what
# it had still to do: the shutdown, whose errors this check is there for. The
# bringup leg's run ends with 3, every other with 0.
ENDS=0
[[ "$LEG" == bringup ]] && ENDS=3
if ((rc != ENDS && errors + findings == 0)); then
    echo "$head verdict=FAIL: the run ended with $rc, not $ENDS; see $LOG"
    exit 1
fi

echo "$head verdict=$( ((errors + findings)) && echo FAIL || echo PASS)"
echo "[vk-validation]   ids: ${ids:-none}"
((stale)) && echo "[vk-validation]   stale=$stale: the installed layer predates an extension the renderer chains (unknown VkStructureType)"
((errors)) && echo "[vk-validation]   error ids: $(id_counts <"$ERR_LINES")"
((errors)) && head -3 "$ERR_LINES" | cut -c1-600 | sed 's/^/[vk-validation]   /'
((findings)) && head -3 "$FIND_LINES" | cut -c1-600 | sed 's/^/[vk-validation]   finding: /'
if ((errors + findings)); then
    echo "[vk-validation]   full log: $LOG"
    exit 1
fi
exit 0
