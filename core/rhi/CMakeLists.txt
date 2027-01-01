# core/rhi - game-agnostic Render Hardware Interface (thin) + Vulkan backend.
#
# The native renderer's foundation. Lives under core/ because it is both
# game-agnostic and platform-agnostic (windowing/surface via SDL, never a
# platform header).
#
# Vulkan is loaded dynamically via volk (third_party/volk): it dlopens
# libvulkan.so.1 / LoadLibrary("vulkan-1.dll") at runtime, so NO Vulkan
# loader import library is linked on any platform and the Windows
# cross-build needs no Vulkan SDK - only the vendored headers
# (third_party/vulkan-headers). The rhi.h seam keeps Metal/WebGPU additive.

set(VULKAN_HEADERS_INC ${CMAKE_SOURCE_DIR}/third_party/vulkan-headers/include)
set(VOLK_DIR           ${CMAKE_SOURCE_DIR}/third_party/volk)

# Shaders: GLSL -> SPIR-V via glslangValidator (a host build tool; .spv is
# portable, so this is identical for native and cross builds).
find_program(GLSLANG_VALIDATOR glslangValidator REQUIRED)
set(RHI_SHADER_SRC_DIR ${CMAKE_CURRENT_SOURCE_DIR}/shaders)
set(RHI_SHADER_OUT_DIR ${CMAKE_CURRENT_BINARY_DIR}/shaders)
file(MAKE_DIRECTORY ${RHI_SHADER_OUT_DIR})
set(RHI_SHADERS quad.vert quad.frag quad_key.frag psx_sample.vert psx_scene.vert psx_sample.frag psx_scene.frag psx_scene_key.frag psx_key_cutout.frag key_ident.frag blit.frag freeze_overlay.frag resolve.frag render_res.frag overlay_resolve.frag shadow_decal.frag shadow_decal_tex.vert shadow_decal_tex.frag prepass.vert terrain_key.vert occl_downsample.frag key_opaque_depth.frag hd_tex.frag hd_tex_cutout.frag postfx_fs.vert raster_quantize.frag psx_dither.frag moby_rank.vert moby_rank.frag moby_rank_cutout.frag moby_shell.frag moby_shell_intr.frag terrain.vert terrain.frag terrain_prepass.frag terrain_prepass_cutout.frag prepass_cutout.frag terrain_key_cache.frag terrain_faceid.frag terrain_readback.frag storage_pull.vert storage_pull_tex.vert tex_store.frag moby_rb.vert)
# Compute stages (rhi_create_compute_pipeline): the smoketest's compute case.
list(APPEND RHI_SHADERS rhi_smoke.comp)
# The launcher shape pass (core/renderer/launcher_shape_pass.c).
list(APPEND RHI_SHADERS launcher_shape.vert launcher_shape.frag)
# The launcher sky pass (core/renderer/launcher_sky_pass.c).
list(APPEND RHI_SHADERS launcher_sky.vert launcher_sky.frag)
# Shared .glsl includes (GL_GOOGLE_include_directive). Every shader DEPENDS
# on all of them: the set is tiny, and a per-shader dependency scan would be
# one more thing to keep in sync with the #include lines.
set(RHI_SHADER_INCLUDES ${RHI_SHADER_SRC_DIR}/psx_clut.glsl
                        ${RHI_SHADER_SRC_DIR}/openpete_filter_sharp_bilinear.glsl
                        ${RHI_SHADER_SRC_DIR}/openpete_filter_jinc2.glsl
                        ${RHI_SHADER_SRC_DIR}/openpete_filter_xbr.glsl
                        ${RHI_SHADER_SRC_DIR}/hd_bilinear.glsl
                        ${RHI_SHADER_SRC_DIR}/psx_texel.glsl
                        ${RHI_SHADER_SRC_DIR}/psx_hq_fog.glsl
                        ${RHI_SHADER_SRC_DIR}/psx_key_contest.glsl
                        ${RHI_SHADER_SRC_DIR}/psx_unorm8.glsl
                        ${RHI_SHADER_SRC_DIR}/psx_viewz.glsl
                        ${RHI_SHADER_SRC_DIR}/depth_slope.glsl
                        ${RHI_SHADER_SRC_DIR}/shadow_circle.glsl
                        ${RHI_SHADER_SRC_DIR}/portal_cover.glsl
                        ${RHI_SHADER_SRC_DIR}/portal_cover_scene.glsl
                        ${RHI_SHADER_SRC_DIR}/terrain_shade.glsl
                        ${RHI_SHADER_SRC_DIR}/terrain_cover.glsl
                        ${RHI_SHADER_SRC_DIR}/terrain_cover_census.glsl
                        ${RHI_SHADER_SRC_DIR}/terrain_variant.glsl
                        ${RHI_SHADER_SRC_DIR}/psx_filter.glsl
                        ${RHI_SHADER_SRC_DIR}/psx_filter_scene.glsl
                        ${RHI_SHADER_SRC_DIR}/psx_scene_census.glsl
                        ${RHI_SHADER_SRC_DIR}/prepass_pack.glsl
                        ${RHI_SHADER_SRC_DIR}/moby_shell.glsl
                        ${RHI_SHADER_SRC_DIR}/psx_moby_snap.glsl
                        ${RHI_SHADER_SRC_DIR}/psx_src_tint.glsl
                        ${RHI_SHADER_SRC_DIR}/moby_stage.glsl
                        ${RHI_SHADER_SRC_DIR}/launcher_sky.glsl)
# terrain.vert and its four variants are rewritten to SSA form after
# glslangValidator: every function-local variable whose loads and stores are
# whole-value is promoted to an SSA value (spirv-opt's local single-block and
# single-store elimination, then ssa-rewrite). glslangValidator -V emits each
# local as a Function-storage variable with explicit loads and stores. For
# the cell-record variant the NVIDIA driver compiled that memory form of this
# large stage into code whose output differs between executions of the
# same draw on the same inputs: a record's cells land at wrong positions or
# not at all for one present. The passes replace each load with the value
# last stored (a phi where control flow merges) and drop the stores; no
# arithmetic instruction is added, reordered or re-associated, and
# NoContraction stays on every arithmetic result, so the SSA form is the same
# computation, and the driver compiles it to a stage whose output is a
# function of its inputs. The moby stage (moby_stage.glsl, through its
# readback variant moby_rb.vert) and every compute stage (.comp) take the
# same passes.
find_program(SPIRV_OPT spirv-opt REQUIRED)
set(RHI_TERRAIN_SSA_ARGS --eliminate-local-single-block
                         --eliminate-local-single-store
                         --ssa-rewrite)
set(RHI_SHADER_SPV "")
foreach(s IN LISTS RHI_SHADERS)
    set(post "")
    if(s STREQUAL "terrain.vert" OR s STREQUAL "moby_rb.vert" OR s MATCHES "\\.comp$")
        set(post COMMAND ${SPIRV_OPT} ${RHI_TERRAIN_SSA_ARGS}
                         ${RHI_SHADER_OUT_DIR}/${s}.spv -o ${RHI_SHADER_OUT_DIR}/${s}.spv)
    endif()
    add_custom_command(
        OUTPUT ${RHI_SHADER_OUT_DIR}/${s}.spv
        COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR}
                ${RHI_SHADER_SRC_DIR}/${s}
                -o ${RHI_SHADER_OUT_DIR}/${s}.spv
        ${post}
        DEPENDS ${RHI_SHADER_SRC_DIR}/${s} ${RHI_SHADER_INCLUDES}
        COMMENT "glslangValidator ${s} -> ${s}.spv"
        VERBATIM)
    list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${s}.spv)
endforeach()
# <stage>_cover.frag: the fragment stage of every CPU-fed blended terrain
# pipeline (alpha, additive, subtractive and quarter-additive, untextured,
# textured and HD replacement) recompiled with the portal plane-cover discard
# (portal_cover_scene.glsl); their layout adds the cover planes' UBO at set 5.
foreach(s IN ITEMS quad_key psx_scene_key quad psx_scene hd_tex)
    add_custom_command(
        OUTPUT ${RHI_SHADER_OUT_DIR}/${s}_cover.frag.spv
        COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} --define-macro OP_PORTAL_COVER=1
                ${RHI_SHADER_SRC_DIR}/${s}.frag
                -o ${RHI_SHADER_OUT_DIR}/${s}_cover.frag.spv
        DEPENDS ${RHI_SHADER_SRC_DIR}/${s}.frag ${RHI_SHADER_INCLUDES}
        COMMENT "glslangValidator ${s}.frag (OP_PORTAL_COVER) -> ${s}_cover.frag.spv"
        VERBATIM)
    list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${s}_cover.frag.spv)
endforeach()
# terrain_nofold.frag, terrain_key_cache_nofold.frag: the retained terrain's
# colour and key fragment stages without the fold varyings and the fold test
# (TERRAIN_NOFOLD), for the draws that hold no folded drain quadrant
# (native_terrain_cache.c TC_FRAG_NOFOLD). Same layout and vertex stages.
foreach(s IN ITEMS terrain terrain_key_cache)
    add_custom_command(
        OUTPUT ${RHI_SHADER_OUT_DIR}/${s}_nofold.frag.spv
        COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} --define-macro TERRAIN_NOFOLD=1
                ${RHI_SHADER_SRC_DIR}/${s}.frag
                -o ${RHI_SHADER_OUT_DIR}/${s}_nofold.frag.spv
        DEPENDS ${RHI_SHADER_SRC_DIR}/${s}.frag ${RHI_SHADER_INCLUDES}
        COMMENT "glslangValidator ${s}.frag (TERRAIN_NOFOLD) -> ${s}_nofold.frag.spv"
        VERBATIM)
    list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${s}_nofold.frag.spv)
endforeach()
# terrain_texcensus[_ctl|_oob][_nofold].frag: terrain.frag (with and without
# the fold data) compiled with OP_TEX_CENSUS, the texel-filter carrier and
# tap census (terrain_shade.glsl ter_tex_census), with OP_TEX_CENSUS_CTL, its
# positive control, and with OP_TEX_CENSUS_OOB, the out-of-block detail. A
# harness variable selects them (OPENPETE_TERRAIN_TEXCENSUS,
# native_terrain_cache.c tc_pipe); no shipped configuration does.
foreach(v IN ITEMS texcensus texcensus_ctl texcensus_oob)
    foreach(f IN ITEMS fold nofold)
        set(defs --define-macro OP_TEX_CENSUS=1)
        set(name terrain_${v})
        if(v STREQUAL "texcensus_ctl")
            list(APPEND defs --define-macro OP_TEX_CENSUS_CTL=1)
        elseif(v STREQUAL "texcensus_oob")
            list(APPEND defs --define-macro OP_TEX_CENSUS_OOB=1)
        endif()
        if(f STREQUAL "nofold")
            list(APPEND defs --define-macro TERRAIN_NOFOLD=1)
            set(name ${name}_nofold)
        endif()
        add_custom_command(
            OUTPUT ${RHI_SHADER_OUT_DIR}/${name}.frag.spv
            COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} ${defs}
                    ${RHI_SHADER_SRC_DIR}/terrain.frag
                    -o ${RHI_SHADER_OUT_DIR}/${name}.frag.spv
            DEPENDS ${RHI_SHADER_SRC_DIR}/terrain.frag ${RHI_SHADER_INCLUDES}
            COMMENT "glslangValidator terrain.frag (${v}, ${f}) -> ${name}.frag.spv"
            VERBATIM)
        list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${name}.frag.spv)
    endforeach()
endforeach()
# terrain_cutview[_nofold].frag: the coverage view of the retained terrain's
# colour stage (texel class and blend class per pixel, blending off), with
# and without the fold data. Selected by OPENPETE_TERRAIN_TEXCENSUS=4
# (native_terrain_cache.c tc_pipe); no shipped configuration does.
foreach(f IN ITEMS fold nofold)
    set(defs "")
    set(name terrain_cutview)
    if(f STREQUAL "nofold")
        set(defs --define-macro TERRAIN_NOFOLD=1)
        set(name ${name}_nofold)
    endif()
    add_custom_command(
        OUTPUT ${RHI_SHADER_OUT_DIR}/${name}.frag.spv
        COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} ${defs}
                ${RHI_SHADER_SRC_DIR}/terrain_cutview.frag
                -o ${RHI_SHADER_OUT_DIR}/${name}.frag.spv
        DEPENDS ${RHI_SHADER_SRC_DIR}/terrain_cutview.frag ${RHI_SHADER_INCLUDES}
        COMMENT "glslangValidator terrain_cutview.frag (${f}) -> ${name}.frag.spv"
        VERBATIM)
    list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${name}.frag.spv)
endforeach()
# <stage>_rim.frag: the fragment stage of every CPU-fed opaque terrain
# pipeline (WORLD, its stencil-MARK twin, the HD cutouts and the LP hole-fill)
# recompiled with the portal inner-rim discard (portal_cover_scene.glsl,
# OP_PORTAL_RIM); the feed routes the faces it accepts as inner rim through
# them.
foreach(s IN ITEMS quad_key psx_scene_key hd_tex_cutout quad)
    add_custom_command(
        OUTPUT ${RHI_SHADER_OUT_DIR}/${s}_rim.frag.spv
        COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} --define-macro OP_PORTAL_COVER=1
                --define-macro OP_PORTAL_RIM=1
                ${RHI_SHADER_SRC_DIR}/${s}.frag
                -o ${RHI_SHADER_OUT_DIR}/${s}_rim.frag.spv
        DEPENDS ${RHI_SHADER_SRC_DIR}/${s}.frag ${RHI_SHADER_INCLUDES}
        COMMENT "glslangValidator ${s}.frag (OP_PORTAL_RIM) -> ${s}_rim.frag.spv"
        VERBATIM)
    list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${s}_rim.frag.spv)
endforeach()
# <stage>_actor.frag: the fragment stage of every opaque ACTOR pipeline
# (plain, stencil-MARK and HD cutout share these stages) recompiled with the
# tie-pull depth export (psx_key_contest.glsl op_actor_tie_depth,
# OP_ACTOR_TIE); same layout as the stock stage.
foreach(s IN ITEMS quad_key psx_scene_key hd_tex_cutout)
    add_custom_command(
        OUTPUT ${RHI_SHADER_OUT_DIR}/${s}_actor.frag.spv
        COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} --define-macro OP_ACTOR_TIE=1
                ${RHI_SHADER_SRC_DIR}/${s}.frag
                -o ${RHI_SHADER_OUT_DIR}/${s}_actor.frag.spv
        DEPENDS ${RHI_SHADER_SRC_DIR}/${s}.frag ${RHI_SHADER_INCLUDES}
        COMMENT "glslangValidator ${s}.frag (OP_ACTOR_TIE) -> ${s}_actor.frag.spv"
        VERBATIM)
    list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${s}_actor.frag.spv)
endforeach()
# <stage>_shell.frag: the _actor stage plus the front-shell depth export
# (moby_shell.glsl, OP_MOBY_SHELL); their layout adds the shell image pair at
# set 5.
foreach(s IN ITEMS quad_key psx_scene_key hd_tex_cutout)
    add_custom_command(
        OUTPUT ${RHI_SHADER_OUT_DIR}/${s}_shell.frag.spv
        COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} --define-macro OP_MOBY_SHELL=1
                --define-macro OP_ACTOR_TIE=1
                ${RHI_SHADER_SRC_DIR}/${s}.frag
                -o ${RHI_SHADER_OUT_DIR}/${s}_shell.frag.spv
        DEPENDS ${RHI_SHADER_SRC_DIR}/${s}.frag ${RHI_SHADER_INCLUDES}
        COMMENT "glslangValidator ${s}.frag (OP_MOBY_SHELL) -> ${s}_shell.frag.spv"
        VERBATIM)
    list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${s}_shell.frag.spv)
endforeach()
# <stage>_actor_snap.frag / <stage>_shell_snap.frag: the _actor and _shell
# stages plus the sunk-pickup depth snap (psx_moby_snap.glsl, OP_MOBY_SNAP);
# their layout adds the snap table's storage buffer at set 7. <stage>_snapb:
# the blended ACTOR twin, the _cover stage plus the snap's depth export
# (cover planes at set 5, snap table at set 7).
foreach(s IN ITEMS quad_key psx_scene_key hd_tex_cutout)
    foreach(v actor shell)
        set(defs --define-macro OP_ACTOR_TIE=1 --define-macro OP_MOBY_SNAP=1)
        if(v STREQUAL "shell")
            list(APPEND defs --define-macro OP_MOBY_SHELL=1)
        endif()
        add_custom_command(
            OUTPUT ${RHI_SHADER_OUT_DIR}/${s}_${v}_snap.frag.spv
            COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} ${defs}
                    ${RHI_SHADER_SRC_DIR}/${s}.frag
                    -o ${RHI_SHADER_OUT_DIR}/${s}_${v}_snap.frag.spv
            DEPENDS ${RHI_SHADER_SRC_DIR}/${s}.frag ${RHI_SHADER_INCLUDES}
            COMMENT "glslangValidator ${s}.frag (${v}, OP_MOBY_SNAP) -> ${s}_${v}_snap.frag.spv"
            VERBATIM)
        list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${s}_${v}_snap.frag.spv)
    endforeach()
endforeach()
foreach(s IN ITEMS quad_key psx_scene_key)
    add_custom_command(
        OUTPUT ${RHI_SHADER_OUT_DIR}/${s}_snapb.frag.spv
        COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} --define-macro OP_MOBY_SNAP=1
                --define-macro OP_PORTAL_COVER=1
                ${RHI_SHADER_SRC_DIR}/${s}.frag
                -o ${RHI_SHADER_OUT_DIR}/${s}_snapb.frag.spv
        DEPENDS ${RHI_SHADER_SRC_DIR}/${s}.frag ${RHI_SHADER_INCLUDES}
        COMMENT "glslangValidator ${s}.frag (OP_MOBY_SNAP, OP_PORTAL_COVER) -> ${s}_snapb.frag.spv"
        VERBATIM)
    list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${s}_snapb.frag.spv)
endforeach()
# <stage>_filt: the filtered twin of a scene stage or of the drop shadow's (OP_SCENE_FILT,
# psx_filter_scene.glsl), which a pipeline with rhi_pipeline_desc.filter_twin
# draws with under a texel filter that covers model faces; the stage itself
# holds no filter code. One for the vertex stage and one for every fragment
# variant above.
function(rhi_scene_filt stem ext src)
    set(out ${RHI_SHADER_OUT_DIR}/${stem}_filt.${ext}.spv)
    set(defs --define-macro OP_SCENE_FILT=1)
    foreach(d IN LISTS ARGN)
        list(APPEND defs --define-macro ${d}=1)
    endforeach()
    add_custom_command(
        OUTPUT ${out}
        COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} ${defs} ${RHI_SHADER_SRC_DIR}/${src} -o ${out}
        DEPENDS ${RHI_SHADER_SRC_DIR}/${src} ${RHI_SHADER_INCLUDES}
        COMMENT "glslangValidator ${src} (OP_SCENE_FILT) -> ${stem}_filt.${ext}.spv"
        VERBATIM)
    set(RHI_SHADER_SPV ${RHI_SHADER_SPV} ${out} PARENT_SCOPE)
endfunction()
rhi_scene_filt(psx_scene vert psx_scene.vert)
rhi_scene_filt(psx_scene frag psx_scene.frag)
rhi_scene_filt(psx_scene_cover frag psx_scene.frag OP_PORTAL_COVER)
rhi_scene_filt(psx_scene_key frag psx_scene_key.frag)
rhi_scene_filt(psx_scene_key_cover frag psx_scene_key.frag OP_PORTAL_COVER)
rhi_scene_filt(psx_scene_key_rim frag psx_scene_key.frag OP_PORTAL_COVER OP_PORTAL_RIM)
rhi_scene_filt(psx_scene_key_actor frag psx_scene_key.frag OP_ACTOR_TIE)
rhi_scene_filt(psx_scene_key_shell frag psx_scene_key.frag OP_ACTOR_TIE OP_MOBY_SHELL)
rhi_scene_filt(psx_scene_key_actor_snap frag psx_scene_key.frag OP_ACTOR_TIE OP_MOBY_SNAP)
rhi_scene_filt(psx_scene_key_shell_snap frag psx_scene_key.frag OP_ACTOR_TIE OP_MOBY_SNAP OP_MOBY_SHELL)
rhi_scene_filt(psx_scene_key_snapb frag psx_scene_key.frag OP_MOBY_SNAP OP_PORTAL_COVER)
rhi_scene_filt(shadow_decal_tex vert shadow_decal_tex.vert)
rhi_scene_filt(shadow_decal_tex frag shadow_decal_tex.frag)
# flt-<filter>-<stage>: every stage that a mod's texture filter is compiled into
# (core/mods/mod_filter_stages.c, whose defines stand here once more), with each
# of the filters the engine brings beside bilinear (core/mods/mod_filter_builtin.c,
# whose values are the OP_* ones here; test_builtin_filters.py compares both). A
# filter's text is included under the name psx_tap_form_text.glsl reads.
function(rhi_filter_stages name)
    set(text_dir ${RHI_SHADER_OUT_DIR}/filter-${name})
    string(REPLACE - _ file openpete_filter_${name}.glsl)
    file(GENERATE OUTPUT ${text_dir}/openpete_filter_text.glsl CONTENT "#include \"${file}\"\n")
    set(defs --define-macro OP_FILTER_FORM=1 --define-macro OP_FORM_STOCK=1)
    foreach(d IN LISTS ARGN ITEMS OP_FILTER_LIGHT=0 OP_FILTER_TURNED=0 OP_FORM_ALPHA_KEPT=0 OP_FORM_LOOPS=0)
        list(APPEND defs --define-macro ${d})
    endforeach()
    foreach(row IN LISTS RHI_FILTER_STAGES)
        separate_arguments(row)
        list(POP_FRONT row stem src)
        list(TRANSFORM row APPEND =1)
        list(TRANSFORM row PREPEND "--define-macro;")
        set(out ${RHI_SHADER_OUT_DIR}/flt-${name}-${stem}.frag.spv)
        add_custom_command(
            OUTPUT ${out}
            COMMAND ${GLSLANG_VALIDATOR} -V -I${text_dir} -I${RHI_SHADER_SRC_DIR} ${defs} ${row} ${RHI_SHADER_SRC_DIR}/${src} -o ${out}
            DEPENDS ${RHI_SHADER_SRC_DIR}/${src} ${RHI_SHADER_INCLUDES} ${text_dir}/openpete_filter_text.glsl
            COMMENT "glslangValidator ${src} (filter ${name}) -> flt-${name}-${stem}.frag.spv"
            VERBATIM)
        list(APPEND RHI_SHADER_SPV ${out})
    endforeach()
    set(RHI_SHADER_SPV ${RHI_SHADER_SPV} PARENT_SCOPE)
endfunction()
set(RHI_FILTER_STAGES
    "terrain terrain.frag"
    "terrain_nofold terrain.frag TERRAIN_NOFOLD"
    "psx_scene psx_scene.frag OP_SCENE_FILT"
    "psx_scene_cover psx_scene.frag OP_SCENE_FILT OP_PORTAL_COVER"
    "psx_scene_key psx_scene_key.frag OP_SCENE_FILT"
    "psx_scene_key_cover psx_scene_key.frag OP_SCENE_FILT OP_PORTAL_COVER"
    "psx_scene_key_rim psx_scene_key.frag OP_SCENE_FILT OP_PORTAL_COVER OP_PORTAL_RIM"
    "psx_scene_key_actor psx_scene_key.frag OP_SCENE_FILT OP_ACTOR_TIE"
    "psx_scene_key_shell psx_scene_key.frag OP_SCENE_FILT OP_ACTOR_TIE OP_MOBY_SHELL"
    "psx_scene_key_actor_snap psx_scene_key.frag OP_SCENE_FILT OP_ACTOR_TIE OP_MOBY_SNAP"
    "psx_scene_key_shell_snap psx_scene_key.frag OP_SCENE_FILT OP_ACTOR_TIE OP_MOBY_SNAP OP_MOBY_SHELL"
    "psx_scene_key_snapb psx_scene_key.frag OP_SCENE_FILT OP_MOBY_SNAP OP_PORTAL_COVER"
    "shadow_decal_tex shadow_decal_tex.frag OP_SCENE_FILT")
rhi_filter_stages(sharp-bilinear OP_FILTER_FOOTPRINT=0 OP_FILTER_SEES=0 OP_PICKS=4)
rhi_filter_stages(jinc2 OP_FILTER_FOOTPRINT=1 OP_FILTER_SEES=1 OP_PICKS=16 OP_FILTER_HOLD=0.800000012)
rhi_filter_stages(xbr OP_FILTER_FOOTPRINT=2 OP_FILTER_SEES=1 OP_PICKS=3)
# terrain_anim.vert: terrain.vert recompiled with the poly-anim vertex-lerp
# path (second vertex binding = previous-tick positions/corners).
add_custom_command(
    OUTPUT ${RHI_SHADER_OUT_DIR}/terrain_anim.vert.spv
    COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} --define-macro TERRAIN_ANIM=1
            ${RHI_SHADER_SRC_DIR}/terrain.vert
            -o ${RHI_SHADER_OUT_DIR}/terrain_anim.vert.spv
    COMMAND ${SPIRV_OPT} ${RHI_TERRAIN_SSA_ARGS}
            ${RHI_SHADER_OUT_DIR}/terrain_anim.vert.spv -o ${RHI_SHADER_OUT_DIR}/terrain_anim.vert.spv
    DEPENDS ${RHI_SHADER_SRC_DIR}/terrain.vert ${RHI_SHADER_INCLUDES}
    COMMENT "glslangValidator terrain.vert (TERRAIN_ANIM) -> terrain_anim.vert.spv"
    VERBATIM)
list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/terrain_anim.vert.spv)
# terrain_near.vert: terrain.vert recompiled with the near-plane clip-fan path
# (second vertex binding = the emitted triangle's other two members).
add_custom_command(
    OUTPUT ${RHI_SHADER_OUT_DIR}/terrain_near.vert.spv
    COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} --define-macro TERRAIN_NEAR=1
            ${RHI_SHADER_SRC_DIR}/terrain.vert
            -o ${RHI_SHADER_OUT_DIR}/terrain_near.vert.spv
    COMMAND ${SPIRV_OPT} ${RHI_TERRAIN_SSA_ARGS}
            ${RHI_SHADER_OUT_DIR}/terrain_near.vert.spv -o ${RHI_SHADER_OUT_DIR}/terrain_near.vert.spv
    DEPENDS ${RHI_SHADER_SRC_DIR}/terrain.vert ${RHI_SHADER_INCLUDES}
    COMMENT "glslangValidator terrain.vert (TERRAIN_NEAR) -> terrain_near.vert.spv"
    VERBATIM)
list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/terrain_near.vert.spv)
# terrain_cells_near.vert / terrain_cells_anim.vert: terrain.vert recompiled
# for the 4x4 near-cell records (one instance-rate binding; each cell vertex
# derived from its record), with the near clip-fan or the poly-anim lerp.
foreach(v near anim)
    string(TOUPPER ${v} V)
    add_custom_command(
        OUTPUT ${RHI_SHADER_OUT_DIR}/terrain_cells_${v}.vert.spv
        COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR}
                --define-macro TERRAIN_CELLS=1 --define-macro TERRAIN_${V}=1
                ${RHI_SHADER_SRC_DIR}/terrain.vert
                -o ${RHI_SHADER_OUT_DIR}/terrain_cells_${v}.vert.spv
        COMMAND ${SPIRV_OPT} ${RHI_TERRAIN_SSA_ARGS}
                ${RHI_SHADER_OUT_DIR}/terrain_cells_${v}.vert.spv
                -o ${RHI_SHADER_OUT_DIR}/terrain_cells_${v}.vert.spv
        DEPENDS ${RHI_SHADER_SRC_DIR}/terrain.vert ${RHI_SHADER_INCLUDES}
        COMMENT "glslangValidator terrain.vert (TERRAIN_CELLS, TERRAIN_${V}) -> terrain_cells_${v}.vert.spv"
        VERBATIM)
    list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/terrain_cells_${v}.vert.spv)
endforeach()
# <variant>_ctl.vert: the five terrain vertex stages above with
# TERRAIN_SECDELTA, the positive control of the shared-vertex readback and
# the hole census (OPENPETE_TERRAIN_SECDELTA=1): the camera operand is
# rounded per sector, so a vertex shared by two sectors can round apart.
# <variant>_rb.vert / <variant>_ctlrb.vert: the stock and control stages
# with TERRAIN_READBACK, the shared-vertex position readback
# (OPENPETE_TERRAIN_READBACK); diagnostic only, no shipped configuration
# selects them. <variant>_ffrb.vert: the readback stages with
# TERRAIN_FETCH_FIRST, the positive control of the store-read check
# (OPENPETE_TERRAIN_STORE_CHECK=2): the sector test runs after the fetches.
# <variant>_dspec.vert, _dspec_fill.vert, _dspec_key.vert: the stock stages
# with TERRAIN_DEPTH_SPEC, the depth convention from specialization constant
# 0 instead of the push constant, and TERRAIN_PASS, the one pass_sel the
# pipeline draws with (0, 1 and 2) instead of the push constant's; shipped as
# the stock pipelines' whole-create stages (rhi_pipeline_desc.vert_spv_whole),
# which the background optimized pipelines compile. A cell record draws no
# hole fill and has no _dspec_fill stage. <variant>_carrier.vert: the five
# stock stages with TERRAIN_TEX_CARRIER, which write the texel filter's tile
# word under every filter; the texel censuses (OPENPETE_TERRAIN_TEXCENSUS,
# native_terrain_cache.c tc_pipe) draw with them, since the stock stages
# write the word only under a filter. They are built and embedded only under
# OPENPETE_HARNESS_SHADERS, off in the distribution presets, where a census
# is refused. All go through the same SSA passes: the NVIDIA memory-form
# fault is a property of the stage's form.
option(OPENPETE_HARNESS_SHADERS "Embed the census stages (terrain_*_carrier.vert, psx_scene*_census*_filt.frag)" ON)
# <stage>_census[ctl]_filt.frag: the filtered fragment twins above compiled
# with OP_SCENE_CENSUS, the hole census (psx_scene_census.glsl), and with
# OP_SCENE_CENSUS_CTL as well, its control. OPENPETE_SCENE_HOLECENSUS draws with
# them in place of the twins (rhi_vulkan.c job_twin_stages).
if(OPENPETE_HARNESS_SHADERS)
    foreach(kind IN ITEMS census censusctl)
        set(on OP_SCENE_CENSUS)
        if(kind STREQUAL "censusctl")
            list(APPEND on OP_SCENE_CENSUS_CTL)
        endif()
        rhi_scene_filt(psx_scene_${kind} frag psx_scene.frag ${on})
        rhi_scene_filt(psx_scene_cover_${kind} frag psx_scene.frag ${on} OP_PORTAL_COVER)
        rhi_scene_filt(psx_scene_key_${kind} frag psx_scene_key.frag ${on})
        rhi_scene_filt(psx_scene_key_cover_${kind} frag psx_scene_key.frag ${on} OP_PORTAL_COVER)
        rhi_scene_filt(psx_scene_key_rim_${kind} frag psx_scene_key.frag ${on} OP_PORTAL_COVER OP_PORTAL_RIM)
        rhi_scene_filt(psx_scene_key_actor_${kind} frag psx_scene_key.frag ${on} OP_ACTOR_TIE)
        rhi_scene_filt(psx_scene_key_shell_${kind} frag psx_scene_key.frag ${on} OP_ACTOR_TIE OP_MOBY_SHELL)
        rhi_scene_filt(psx_scene_key_actor_snap_${kind} frag psx_scene_key.frag ${on} OP_ACTOR_TIE OP_MOBY_SNAP)
        rhi_scene_filt(psx_scene_key_shell_snap_${kind} frag psx_scene_key.frag ${on} OP_ACTOR_TIE OP_MOBY_SNAP OP_MOBY_SHELL)
        rhi_scene_filt(psx_scene_key_snapb_${kind} frag psx_scene_key.frag ${on} OP_MOBY_SNAP OP_PORTAL_COVER)
        rhi_scene_filt(shadow_decal_tex_${kind} frag shadow_decal_tex.frag ${on})
    endforeach()
endif()
# terrain_texcensus_nbr[_opq|_why|_rd][_nofold].frag: terrain.frag compiled with
# OP_TEX_CENSUS=5, the texel filter's neighbour census (terrain_shade.glsl
# op_nbr_census_word), selected by OPENPETE_TERRAIN_TEXCENSUS=5 with the
# census vertex stages; _opq with both at 6 (blended faces discarded), _why
# with both at 7 (the coverage word op_nbr_why_word), _rd with both at 8
# (fragments that read no neighbour discarded). terrain_cover_words and
# terrain_cover_layers[_nofold].frag: the coverage censuses 9 and 10
# (terrain_cover_census.glsl); terrain_cover_behind[_nofold].frag: the shipped
# colour stage with blended faces discarded (11). Harness only.
if(OPENPETE_HARNESS_SHADERS)
    foreach(kind IN ITEMS nbr nbr_opq nbr_why nbr_rd words layers behind)
        foreach(f IN ITEMS fold nofold)
            set(defs --define-macro OP_TEX_CENSUS=5)
            if(kind STREQUAL "nbr_opq")
                set(defs --define-macro OP_TEX_CENSUS=6)
            elseif(kind STREQUAL "nbr_why")
                set(defs --define-macro OP_TEX_CENSUS=7)
            elseif(kind STREQUAL "nbr_rd")
                set(defs --define-macro OP_TEX_CENSUS=8)
            elseif(kind STREQUAL "words")
                set(defs --define-macro OP_TEX_CENSUS=9)
            elseif(kind STREQUAL "layers")
                set(defs --define-macro OP_TEX_CENSUS=10)
            elseif(kind STREQUAL "behind")
                set(defs --define-macro OP_TER_NO_BLENDED=1)
            endif()
            set(name terrain_texcensus_${kind})
            if(NOT kind MATCHES "^nbr")
                set(name terrain_cover_${kind})
            endif()
            if(f STREQUAL "nofold")
                list(APPEND defs --define-macro TERRAIN_NOFOLD=1)
                set(name ${name}_nofold)
            endif()
            add_custom_command(
                OUTPUT ${RHI_SHADER_OUT_DIR}/${name}.frag.spv
                COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} ${defs}
                        ${RHI_SHADER_SRC_DIR}/terrain.frag
                        -o ${RHI_SHADER_OUT_DIR}/${name}.frag.spv
                DEPENDS ${RHI_SHADER_SRC_DIR}/terrain.frag ${RHI_SHADER_INCLUDES}
                COMMENT "glslangValidator terrain.frag (texcensus_${kind}, ${f}) -> ${name}.frag.spv"
                VERBATIM)
            list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${name}.frag.spv)
        endforeach()
    endforeach()
endif()
set(RHI_TERRAIN_VERT_FORMS
    plain:ctl anim:ctl near:ctl cells_near:ctl cells_anim:ctl
    plain:rb anim:rb near:rb cells_near:rb cells_anim:rb
    plain:ctl:rb anim:ctl:rb near:ctl:rb cells_near:ctl:rb cells_anim:ctl:rb
    anim:ff:rb near:ff:rb cells_near:ff:rb cells_anim:ff:rb
    plain:dspec anim:dspec near:dspec cells_near:dspec cells_anim:dspec
    plain:dspec_fill anim:dspec_fill near:dspec_fill
    plain:dspec_key anim:dspec_key near:dspec_key cells_near:dspec_key cells_anim:dspec_key)
if(OPENPETE_HARNESS_SHADERS)
    list(APPEND RHI_TERRAIN_VERT_FORMS
         plain:carrier anim:carrier near:carrier cells_near:carrier cells_anim:carrier)
endif()
foreach(vv IN LISTS RHI_TERRAIN_VERT_FORMS)
    string(REPLACE ":" ";" vp "${vv}")
    list(GET vp 0 v)
    set(defs "")
    set(sfx "")
    if(vv MATCHES ":ctl")
        list(APPEND defs --define-macro TERRAIN_SECDELTA=1)
        set(sfx ctl)
    endif()
    if(vv MATCHES ":ff")
        list(APPEND defs --define-macro TERRAIN_FETCH_FIRST=1)
        set(sfx ff)
    endif()
    if(vv MATCHES ":rb$")
        list(APPEND defs --define-macro TERRAIN_READBACK=1)
        set(sfx ${sfx}rb)
    endif()
    if(vv MATCHES ":carrier$")
        list(APPEND defs --define-macro TERRAIN_TEX_CARRIER=1)
        set(sfx carrier)
    endif()
    if(vv MATCHES ":(dspec.*)$")
        set(sfx ${CMAKE_MATCH_1})
        set(pass 0)
        if(sfx STREQUAL "dspec_fill")
            set(pass 1)
        elseif(sfx STREQUAL "dspec_key")
            set(pass 2)
        endif()
        list(APPEND defs --define-macro TERRAIN_DEPTH_SPEC=1 --define-macro TERRAIN_PASS=${pass})
    endif()
    if(v STREQUAL "plain")
        set(name terrain_${sfx})
    else()
        set(name terrain_${v}_${sfx})
        if(v MATCHES "^cells_")
            list(APPEND defs --define-macro TERRAIN_CELLS=1)
        endif()
        string(REGEX REPLACE "^cells_" "" base ${v})
        string(TOUPPER ${base} V)
        list(APPEND defs --define-macro TERRAIN_${V}=1)
    endif()
    add_custom_command(
        OUTPUT ${RHI_SHADER_OUT_DIR}/${name}.vert.spv
        COMMAND ${GLSLANG_VALIDATOR} -V -I${RHI_SHADER_SRC_DIR} ${defs}
                ${RHI_SHADER_SRC_DIR}/terrain.vert
                -o ${RHI_SHADER_OUT_DIR}/${name}.vert.spv
        COMMAND ${SPIRV_OPT} ${RHI_TERRAIN_SSA_ARGS}
                ${RHI_SHADER_OUT_DIR}/${name}.vert.spv -o ${RHI_SHADER_OUT_DIR}/${name}.vert.spv
        DEPENDS ${RHI_SHADER_SRC_DIR}/terrain.vert ${RHI_SHADER_INCLUDES}
        COMMENT "glslangValidator terrain.vert (${vv}) -> ${name}.vert.spv"
        VERBATIM)
    list(APPEND RHI_SHADER_SPV ${RHI_SHADER_OUT_DIR}/${name}.vert.spv)
endforeach()
# No shader carries fp64: no module declares the Float64 capability (the
# primary check, on the compiled output), and no source line spells an fp64
# type, literal or extension (the secondary check, naming the line). The
# embed depends on both stamps, so a violation fails the build that made it.
set(RHI_FP64_GUARD ${CMAKE_SOURCE_DIR}/scripts/fences/shader_fp64_guard.py)
file(GLOB RHI_SHADER_SOURCES CONFIGURE_DEPENDS
     ${RHI_SHADER_SRC_DIR}/*.vert ${RHI_SHADER_SRC_DIR}/*.frag ${RHI_SHADER_SRC_DIR}/*.comp
     ${RHI_SHADER_SRC_DIR}/*.glsl)
add_custom_command(
    OUTPUT ${RHI_SHADER_OUT_DIR}/fp64_capability.stamp
    COMMAND python3 ${RHI_FP64_GUARD} capability ${RHI_SHADER_OUT_DIR}/fp64_capability.stamp
            ${RHI_SHADER_SPV}
    DEPENDS ${RHI_SHADER_SPV} ${RHI_FP64_GUARD}
    COMMENT "shader fp64 fence: no Float64 capability in any shader"
    VERBATIM)
add_custom_command(
    OUTPUT ${RHI_SHADER_OUT_DIR}/fp64_source.stamp
    COMMAND python3 ${RHI_FP64_GUARD} source ${RHI_SHADER_SRC_DIR}
            ${RHI_SHADER_OUT_DIR}/fp64_source.stamp
    DEPENDS ${RHI_SHADER_SOURCES} ${RHI_FP64_GUARD}
    COMMENT "shader fp64 fence: no fp64 spelling in the shader sources"
    VERBATIM)
# The scene stages hold no part of the texel filter and their filtered twins
# hold all of it (scene_filter_guard.py), read from the compiled modules.
set(RHI_SCENE_FILTER_GUARD ${CMAKE_SOURCE_DIR}/scripts/fences/scene_filter_guard.py)
add_custom_command(
    OUTPUT ${RHI_SHADER_OUT_DIR}/scene_filter.stamp
    COMMAND python3 ${RHI_SCENE_FILTER_GUARD} ${RHI_SHADER_OUT_DIR}/scene_filter.stamp ${RHI_SHADER_SPV}
    DEPENDS ${RHI_SHADER_SPV} ${RHI_SCENE_FILTER_GUARD}
    COMMENT "scene filter fence: no filter part in a plain scene stage"
    VERBATIM)
# Embed the compiled .spv into the binary: a build-time step
# (embed_shaders.py) turns the SPIR-V into a generated C source (byte arrays
# + a name->blob table), which is compiled into the library. The renderer
# then loads shaders from memory - the binary is self-contained, no loose
# shaders/ dir ships. (A dev/modding file override via OPENPETE_SHADER_DIR
# still reads loose .spv from disk - e.g. this build's ${RHI_SHADER_OUT_DIR}
# - without a relink.)
set(RHI_EMBED_C ${CMAKE_CURRENT_BINARY_DIR}/rhi_shaders_embedded.c)
set(RHI_EMBED_PY ${CMAKE_CURRENT_SOURCE_DIR}/embed_shaders.py)
add_custom_command(
    OUTPUT ${RHI_EMBED_C}
    COMMAND python3 ${RHI_EMBED_PY} ${RHI_EMBED_C} ${RHI_SHADER_SPV}
    DEPENDS ${RHI_SHADER_SPV} ${RHI_EMBED_PY}
            ${RHI_SHADER_OUT_DIR}/fp64_capability.stamp ${RHI_SHADER_OUT_DIR}/fp64_source.stamp
            ${RHI_SHADER_OUT_DIR}/scene_filter.stamp
    COMMENT "Embedding SPIR-V shaders -> rhi_shaders_embedded.c"
    VERBATIM)

# The embedded shaders are tens of megabytes of C text and plain data once
# compiled: one object, which openpete_rhi and the tests that compile the RHI
# themselves link. No IPO, which would carry the data through every link.
add_library(openpete_rhi_shaders OBJECT ${RHI_EMBED_C})
target_include_directories(openpete_rhi_shaders PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
set_target_properties(openpete_rhi_shaders PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)

add_library(openpete_rhi STATIC
    rhi_vulkan.c
    rhi_memtype.c
    rhi_loss.c
    rhi_loss_read.c
    rhi_mip.c
    rhi_gpu_audit.c
    rhi_pipe_census.c
    rhi_pipe_forms.c
    rhi_pcache_file.c
    $<TARGET_OBJECTS:openpete_rhi_shaders>
    ${VOLK_DIR}/volk.c
)
target_include_directories(openpete_rhi
    PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}
    PRIVATE ${VULKAN_HEADERS_INC} ${VOLK_DIR}
)
target_compile_definitions(openpete_rhi
    PRIVATE VK_NO_PROTOTYPES)
# volk dlopens the loader; on Linux that needs libdl (CMAKE_DL_LIBS), on
# Windows it uses LoadLibrary (no extra lib).
target_link_libraries(openpete_rhi PUBLIC SDL3::SDL3-static ${CMAKE_DL_LIBS})
# C11: the pipeline compile path counts creates through <stdatomic.h>
# atomics, since a compile job may run on any thread.
set_target_properties(openpete_rhi PROPERTIES
    C_STANDARD 11
    C_STANDARD_REQUIRED ON
)
# The RHI's sources, for a test that compiles them under its own flags
# (tests/unit rhi_compile_stress_tsan, built with ThreadSanitizer); the
# embedded shaders among them as the object built above.
set_property(GLOBAL PROPERTY OPENPETE_RHI_SOURCES
    ${CMAKE_CURRENT_SOURCE_DIR}/rhi_vulkan.c
    ${CMAKE_CURRENT_SOURCE_DIR}/rhi_memtype.c
    ${CMAKE_CURRENT_SOURCE_DIR}/rhi_loss.c
    ${CMAKE_CURRENT_SOURCE_DIR}/rhi_loss_read.c
    ${CMAKE_CURRENT_SOURCE_DIR}/rhi_mip.c
    ${CMAKE_CURRENT_SOURCE_DIR}/rhi_gpu_audit.c
    ${CMAKE_CURRENT_SOURCE_DIR}/rhi_pipe_census.c
    ${CMAKE_CURRENT_SOURCE_DIR}/rhi_pipe_forms.c
    ${CMAKE_CURRENT_SOURCE_DIR}/rhi_pcache_file.c
    $<TARGET_OBJECTS:openpete_rhi_shaders>
    ${VOLK_DIR}/volk.c)
# The embedded-shader source (RHI_EMBED_C) carries its own dependency on the
# .spv via the custom command above, which in turn depends on the glslang
# outputs - so building openpete_rhi compiles shaders and regenerates the
# embed as needed. No explicit shader target/dependency required.

# RHI smoke test: a standalone Vulkan window that draws three quads sampled
# from a synthetic PSX VRAM pattern and a vertex-colored quad over a cycling
# clear color. Verifies the bringup without the rest of openpete. On by
# default; off via -DOPENPETE_BUILD_RHI_SMOKETEST=OFF.
option(OPENPETE_BUILD_RHI_SMOKETEST "Build the RHI smoke test exe" ON)
if(OPENPETE_BUILD_RHI_SMOKETEST)
    add_executable(rhi_smoketest smoketest.c)
    target_sources(rhi_smoketest PRIVATE ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
                                         ${CMAKE_SOURCE_DIR}/core/host/env_rows.c)
    target_include_directories(rhi_smoketest PRIVATE ${CMAKE_SOURCE_DIR}/core/include)
    target_link_libraries(rhi_smoketest PRIVATE openpete_rhi SDL3::SDL3-static)
endif()
