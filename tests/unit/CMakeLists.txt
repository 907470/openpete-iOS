# tests/unit/CMakeLists.txt - host-side unit tests.
#
# These don't boot the PSX runtime; they exercise pure functions
# (parsers, decoders) that we'd rather catch regressions in without a full
# game build. Hooked into ctest via enable_testing() in the root list.
#
# Every test defined in this directory carries the `unit` label: the landing
# runs `ctest -L unit -LE slow`, so a new test here joins that set unasked.
cmake_language(DEFER CALL openpete_label_directory_tests unit)

# bk2_movie depends on miniz (zip read) + the log macros. Compile those
# sources directly into the test target instead of linking openpete_core,
# whose link interface carries SDL3, OpenAL and every other runtime
# dependency into a console test that uses none of them.
add_executable(bk2_movie_test
    bk2_movie_test.c
    ${CMAKE_SOURCE_DIR}/core/record/bk2_movie.c
    ${CMAKE_SOURCE_DIR}/core/record/bk2_record.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c
    ${CMAKE_SOURCE_DIR}/third_party/miniz/miniz.c)
target_include_directories(bk2_movie_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/third_party/SDL/include
    ${CMAKE_SOURCE_DIR}/third_party/miniz)
set_target_properties(bk2_movie_test PROPERTIES C_STANDARD 99)
add_test(NAME bk2_movie_test COMMAND bk2_movie_test)

# reference_movie_test - the oracle's reference recorder (tools/reference/movie.hpp)
# and openpete's reader answer every poll of a movie alike.
add_executable(reference_movie_test
    reference_movie_test.cpp
    ${CMAKE_SOURCE_DIR}/core/record/bk2_movie.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c
    ${CMAKE_SOURCE_DIR}/third_party/miniz/miniz.c)
target_include_directories(reference_movie_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/third_party/miniz)
set_target_properties(reference_movie_test PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
add_test(NAME reference_movie_test COMMAND reference_movie_test
    ${CMAKE_SOURCE_DIR}/games/spyro-2/bk2/s2-create-save.bk2
    ${CMAKE_SOURCE_DIR}/games/spyro-2/bk2/s2-format-card.bk2
    ${CMAKE_SOURCE_DIR}/games/spyro-2/bk2/s2-cutscene-intro.bk2
    ${CMAKE_SOURCE_DIR}/games/spyro-3/bk2/s3-create-save.bk2
    ${CMAKE_SOURCE_DIR}/games/spyro-3/bk2/s3-load-save.bk2)

# bk2_movie_bounds_test - the .bk2 readers against crafted entries: a lone
# '|' ending the Input Log at a guard page, group and LoadDelay counts past
# INT_MAX or ending the entry with no newline. POSIX only: mmap and fork.
if(NOT WIN32)
    add_executable(bk2_movie_bounds_test
        bk2_movie_bounds_test.c
        ${CMAKE_SOURCE_DIR}/core/record/bk2_movie.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c
        ${CMAKE_SOURCE_DIR}/third_party/miniz/miniz.c)
    target_include_directories(bk2_movie_bounds_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/third_party/miniz)
    set_target_properties(bk2_movie_bounds_test PROPERTIES C_STANDARD 11)
    add_test(NAME bk2_movie_bounds_test COMMAND bk2_movie_bounds_test)
endif()

# fnv1a64_test - header-only, no openpete deps. Verifies the FNV1a-64
# implementation underpinning the determinism harness's per-frame
# gameplay-state hash.
add_executable(fnv1a64_test fnv1a64_test.c)
target_include_directories(fnv1a64_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
set_target_properties(fnv1a64_test PROPERTIES C_STANDARD 99)
add_test(NAME fnv1a64_test COMMAND fnv1a64_test)

# state_hash_test - the gameplay-state region hashes. Pins the FNV-1a-64 and
# XXH3-64 values on a table of every region kind, then flips bytes of every
# region of each game's table. The tables are generated here from the
# manifests, so the test needs no game to be configured.
set(_state_hash_tables)
foreach(_g spyro-1 spyro-2 spyro-3)
    set(_h ${CMAKE_CURRENT_BINARY_DIR}/state_hash/${_g}/gameplay_state_regions.gen.h)
    set(_m ${CMAKE_SOURCE_DIR}/games/${_g}/manifest/gameplay_state_regions.toml)
    add_custom_command(
        OUTPUT  ${_h}
        COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/state_hash/${_g}
        COMMAND python3 ${CMAKE_SOURCE_DIR}/tools/gen_state_regions.py --manifest ${_m} --out ${_h}
        DEPENDS ${_m} ${CMAKE_SOURCE_DIR}/tools/gen_state_regions.py
        COMMENT "Generating ${_g}'s region table for state_hash_test")
    list(APPEND _state_hash_tables ${_h})
endforeach()
# A dependency scan of the test (the ratchets) reads the tables before any
# target that compiles it is built.
add_custom_target(state_hash_test_tables DEPENDS ${_state_hash_tables})
add_dependencies(openpete_generated_headers state_hash_test_tables)
add_executable(state_hash_test
    state_hash_test.c
    ${_state_hash_tables}
    ${CMAKE_SOURCE_DIR}/core/runtime/state_hash.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(state_hash_test PRIVATE
    ${CMAKE_CURRENT_BINARY_DIR}/state_hash
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/third_party/xxhash)
target_link_libraries(state_hash_test PRIVATE SDL3::SDL3-static)
set_target_properties(state_hash_test PROPERTIES C_STANDARD 11)
add_dependencies(state_hash_test state_hash_test_tables)
add_test(NAME state_hash_test COMMAND state_hash_test)

# op_appendf_test - header-only. op_appendf keeps its length at the bytes
# the buffer holds when the text overflows it.
add_executable(op_appendf_test op_appendf_test.c)
target_include_directories(op_appendf_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
set_target_properties(op_appendf_test PROPERTIES C_STANDARD 99)
add_test(NAME op_appendf_test COMMAND op_appendf_test)

# portal_cover_slot_test - header-only. The feed-plane to published
# cover-plane slot map an inner-rim face names its accepting plane by.
add_executable(portal_cover_slot_test portal_cover_slot_test.c)
target_include_directories(portal_cover_slot_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
set_target_properties(portal_cover_slot_test PROPERTIES C_STANDARD 99)
add_test(NAME portal_cover_slot_test COMMAND portal_cover_slot_test)

# eager_ladder_test - header-only. The eager producer's sum pricing and
# decimation ladder on synthetic spans and on recorded plan lines, with the
# previous pricing and ladder as the negative control.
add_executable(eager_ladder_test eager_ladder_test.c)
target_include_directories(eager_ladder_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
if(NOT WIN32)
    target_link_libraries(eager_ladder_test PRIVATE m)
endif()
set_target_properties(eager_ladder_test PROPERTIES C_STANDARD 99)
add_test(NAME eager_ladder_test COMMAND eager_ladder_test)

# present_grace_test - header-only. The inline presenter's pre-acquire
# grace: the present limit from the pacer's deadlines, the post-grace cost
# estimate, the grace and its fallbacks and clamps, over tables of cases.
add_executable(present_grace_test present_grace_test.c)
target_include_directories(present_grace_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
set_target_properties(present_grace_test PROPERTIES C_STANDARD 99)
add_test(NAME present_grace_test COMMAND present_grace_test)

# rhi_loss_read_test - rhi_loss_read.c alone. The buffers and images a GPU
# fault address is named by (inside, freed, a wrapped 32-bit offset, nearest),
# and which marks and timestamps of a recording landed.
add_executable(rhi_loss_read_test rhi_loss_read_test.c
    ${CMAKE_SOURCE_DIR}/core/rhi/rhi_loss_read.c)
target_include_directories(rhi_loss_read_test PRIVATE ${CMAKE_SOURCE_DIR}/core/rhi)
set_target_properties(rhi_loss_read_test PROPERTIES C_STANDARD 11)
add_test(NAME rhi_loss_read_test COMMAND rhi_loss_read_test)

# moby_snap_rule_test - header-only. The sunk-pickup snap's side term and
# depth rule on synthetic floors and walls: a double-sided floor keeps the
# upper side from beneath, so the tip hides and the body is not pulled.
add_executable(moby_snap_rule_test moby_snap_rule_test.c)
target_include_directories(moby_snap_rule_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
if(NOT WIN32)
    target_link_libraries(moby_snap_rule_test PRIVATE m)
endif()
set_target_properties(moby_snap_rule_test PROPERTIES C_STANDARD 99)
add_test(NAME moby_snap_rule_test COMMAND moby_snap_rule_test)

# moby_ot_test - compiles moby_ot.c over a synthetic RAM: the packets a pass
# linked are found across the stale words a clipped triangle leaves behind it,
# where a walk by tag length reads those words as a packet.
add_executable(moby_ot_test moby_ot_test.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/moby_ot.c)
target_include_directories(moby_ot_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/games/common
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(moby_ot_test PROPERTIES C_STANDARD 11)
add_test(NAME moby_ot_test COMMAND moby_ot_test)

# input_stage_test - header-only (openpete_input_log.h). The verdict on slot
# 0's pad buffer after a tick: the game's own rest pad over the delivered
# bytes is told apart from every real disagreement.
add_executable(input_stage_test input_stage_test.c)
target_include_directories(input_stage_test PRIVATE ${CMAKE_SOURCE_DIR}/core/include)
set_target_properties(input_stage_test PROPERTIES C_STANDARD 11)
add_test(NAME input_stage_test COMMAND input_stage_test)


# scene_bound_test - scene_bound.c alone. Which edges of a model's faces the
# texture continues across, how far a filter may go past them, and the store
# that keeps the bounds per model. Allocations are wrapped to make one fail.
add_executable(scene_bound_test scene_bound_test.c
    ${CMAKE_SOURCE_DIR}/core/renderer/scene_bound.c)
target_include_directories(scene_bound_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/rhi)
if(NOT WIN32)
    target_link_libraries(scene_bound_test PRIVATE m)
    target_link_options(scene_bound_test PRIVATE -Wl,--wrap=malloc,--wrap=calloc)
endif()
set_target_properties(scene_bound_test PROPERTIES C_STANDARD 11)
add_test(NAME scene_bound_test COMMAND scene_bound_test)

# moby_patch_list_test - header-only. The keyframe patch-list walk under
# each game's copy loop: a count-0 entry copies one word where the loop runs
# its body first (Spyro 2/3) and none where it tests first (Spyro 1).
add_executable(moby_patch_list_test moby_patch_list_test.c)
target_include_directories(moby_patch_list_test PRIVATE
    ${CMAKE_SOURCE_DIR}/games/common/renderer)
set_target_properties(moby_patch_list_test PROPERTIES C_STANDARD 99)
add_test(NAME moby_patch_list_test COMMAND moby_patch_list_test)

# moby_pose_hold_test - moby.c included whole, the parts the test does not reach
# dropped at the link (--gc-sections): the held-pose table across level loads.
if(NOT WIN32)
    add_executable(moby_pose_hold_test moby_pose_hold_test.c
        ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
    target_include_directories(moby_pose_hold_test PRIVATE
        $<TARGET_PROPERTY:openpete_game_common,INCLUDE_DIRECTORIES>)
    target_compile_definitions(moby_pose_hold_test PRIVATE
        $<TARGET_PROPERTY:openpete_game_common,COMPILE_DEFINITIONS>)
    target_compile_options(moby_pose_hold_test PRIVATE
        -O0 -ffunction-sections -fdata-sections -Wno-unused-function -Wno-unused-variable)
    target_link_options(moby_pose_hold_test PRIVATE -Wl,--gc-sections)
    target_link_libraries(moby_pose_hold_test PRIVATE m)
    # Off: under LTO the link resolves the dropped parts' symbols first.
    set_target_properties(moby_pose_hold_test PROPERTIES C_STANDARD 99 INTERPROCEDURAL_OPTIMIZATION OFF)
    add_test(NAME moby_pose_hold_test COMMAND moby_pose_hold_test)
endif()

# view_rect_test - header-only. The native view scissor equals the pixel set
# the view's quads cover over a window-size grid; the separately rounded
# origin-and-size arithmetic is the negative control.
add_executable(view_rect_test view_rect_test.c)
target_include_directories(view_rect_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
if(NOT WIN32)
    target_link_libraries(view_rect_test PRIVATE m)
endif()
set_target_properties(view_rect_test PROPERTIES C_STANDARD 99)
add_test(NAME view_rect_test COMMAND view_rect_test)

# moby_occl_bounds_test - moby.c included whole, the parts the test does not
# reach dropped at the link (--gc-sections): the occlusion bounds rebuilt around
# a hidden moby, one program per cull kind (TR_FINAL).
if(NOT WIN32)
foreach(final 0 1)
    set(test moby_occl_bounds_test_${final})
    add_executable(${test} moby_occl_bounds_test.c
        ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
        ${CMAKE_SOURCE_DIR}/games/common/renderer/native_gte.c)
    target_include_directories(${test} PRIVATE
        $<TARGET_PROPERTY:openpete_game_common,INCLUDE_DIRECTORIES>)
    target_compile_definitions(${test} PRIVATE
        $<TARGET_PROPERTY:openpete_game_common,COMPILE_DEFINITIONS> TR_FINAL=${final})
    target_compile_options(${test} PRIVATE
        -O0 -ffunction-sections -fdata-sections -Wno-unused-function -Wno-unused-variable)
    target_link_options(${test} PRIVATE -Wl,--gc-sections)
    target_link_libraries(${test} PRIVATE m)
    set_target_properties(${test} PROPERTIES C_STANDARD 99 INTERPROCEDURAL_OPTIMIZATION OFF)
    add_test(NAME ${test} COMMAND ${test})
endforeach()
endif()

# line_quad_test - ngte_line_quad's quad, rasterized at 1x by pixel centres,
# draws the pixels psx_gpu_line_pixels draws, ties excepted, over every line
# within 64 px of a start pixel; the perpendicular 1 px quad is the negative
# control. Compiles native_gte.c with link stubs for the renderer
# entry points it references.
add_executable(line_quad_test
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    line_quad_test.c
    psx_gpu_line.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/native_gte.c)
target_include_directories(line_quad_test PRIVATE
    $<TARGET_PROPERTY:openpete_game_common,INCLUDE_DIRECTORIES>)
target_compile_definitions(line_quad_test PRIVATE
    $<TARGET_PROPERTY:openpete_game_common,COMPILE_DEFINITIONS>)
if(NOT WIN32)
    target_link_libraries(line_quad_test PRIVATE m)
endif()
set_target_properties(line_quad_test PROPERTIES C_STANDARD 99)
add_test(NAME line_quad_test COMMAND line_quad_test)

# gpu_line_table_test - psx_gpu_line_pixels against the measured table of the
# pixels the PSX GPU draws for every line within 64 px of a start pixel,
# data/gpu-line/line.pixels.
add_executable(gpu_line_table_test gpu_line_table_test.c psx_gpu_line.c)
set_target_properties(gpu_line_table_test PROPERTIES C_STANDARD 99)
add_test(NAME gpu_line_table_test COMMAND gpu_line_table_test
         ${CMAKE_CURRENT_SOURCE_DIR}/data/gpu-line/line.pixels)

# gpu_uv_table_test - psx_uv_plane_setup against the measured table of the
# texel the PSX GPU reads at each pixel of a textured triangle or sprite,
# data/gpu-uv/uv.texels.
add_executable(gpu_uv_table_test gpu_uv_table_test.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/psx_uv.c)
target_include_directories(gpu_uv_table_test PRIVATE ${CMAKE_SOURCE_DIR}/games/common)
if(NOT WIN32)
    target_link_libraries(gpu_uv_table_test PRIVATE m)
endif()
set_target_properties(gpu_uv_table_test PROPERTIES C_STANDARD 99)
add_test(NAME gpu_uv_table_test COMMAND gpu_uv_table_test
         ${CMAKE_CURRENT_SOURCE_DIR}/data/gpu-uv/uv.texels)

# live_latch_test - header-only. A setting latched once per present reads one
# value through the present while another thread keeps setting it; the
# pre-latch read pattern is the negative control. POSIX threads, so not
# built for Windows.
if(NOT WIN32)
    find_package(Threads REQUIRED)
    add_executable(live_latch_test live_latch_test.c)
    target_include_directories(live_latch_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include)
    set_target_properties(live_latch_test PROPERTIES C_STANDARD 11)
    target_link_libraries(live_latch_test PRIVATE Threads::Threads)
    add_test(NAME live_latch_test COMMAND live_latch_test)
endif()

# host_pacer_test - the pacer on a clock the test advances: which present rates
# interpolate between ticks, and a held rewind's end. Headers only from SDL.
add_executable(host_pacer_test host_pacer_test.c
    ${CMAKE_SOURCE_DIR}/core/runtime/host_pacer.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(host_pacer_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/runtime
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/third_party/SDL/include)
set_target_properties(host_pacer_test PROPERTIES C_STANDARD 11)
if(NOT WIN32)
    target_link_libraries(host_pacer_test PRIVATE m)
endif()
add_test(NAME host_pacer_test COMMAND host_pacer_test)

# runahead_arm_test - the requested runahead depth outlives the mod that holds
# runahead off. The linker drops runahead.c's per-tick half, whose symbols the
# test does not define; not built for Windows, whose linker resolves symbols
# before it drops sections.
if(NOT WIN32)
    add_executable(runahead_arm_test runahead_arm_test.c
        ${CMAKE_SOURCE_DIR}/core/runtime/runahead.c
        ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(runahead_arm_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/runtime
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt
        ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include)
    target_compile_options(runahead_arm_test PRIVATE -ffunction-sections -fdata-sections)
    target_compile_definitions(runahead_arm_test PRIVATE OPENPETE_HAS_PSYCROSS=1)
    target_link_options(runahead_arm_test PRIVATE -Wl,--gc-sections)
    target_link_libraries(runahead_arm_test PRIVATE SDL3::SDL3-static m)
    set_target_properties(runahead_arm_test PROPERTIES C_STANDARD 11)
    add_test(NAME runahead_arm_test COMMAND runahead_arm_test)
endif()

# rewind_ring_test - the keyframe cadence and the write slot of the rewind ring
# across a held rewind, with snapshots and the arena page store stubbed.
add_executable(rewind_ring_test rewind_ring_test.c
    ${CMAKE_SOURCE_DIR}/core/record/rewind.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(rewind_ring_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
target_link_libraries(rewind_ring_test PRIVATE SDL3::SDL3-static)
set_target_properties(rewind_ring_test PROPERTIES C_STANDARD 11)
add_test(NAME rewind_ring_test COMMAND rewind_ring_test)

# render_res_test - the --resolution grammar and the base-image arithmetic
# (render_res.c): strict parser, pack round trip, the N width rule, the bound
# steps and the per-axis filter choice. Pure C, no device.
add_executable(render_res_test render_res_test.c
    ${CMAKE_SOURCE_DIR}/core/renderer/render_res.c)
target_include_directories(render_res_test PRIVATE ${CMAKE_SOURCE_DIR}/core/include)
set_target_properties(render_res_test PROPERTIES C_STANDARD 11)
if(NOT WIN32)
    target_link_libraries(render_res_test PRIVATE m)
endif()
add_test(NAME render_res_test COMMAND render_res_test)

# openpete_time_test - verifies the high-resolution monotonic clock +
# hybrid sleep+spin waiter.
# Compiles openpete_time.c directly to stay SDL-free. The Win32 path
# needs winmm; Linux is link-clean.
add_executable(openpete_time_test
    openpete_time_test.c
    ${CMAKE_SOURCE_DIR}/core/runtime/openpete_time.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
target_include_directories(openpete_time_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
set_target_properties(openpete_time_test PROPERTIES C_STANDARD 99)
if(WIN32)
    target_link_libraries(openpete_time_test PRIVATE winmm)
endif()
add_test(NAME openpete_time_test COMMAND openpete_time_test)

# keymap_test - the [keys] action registry, token parser, layered store
# and conflict scan. keymap.c reaches SDL only through the lookup/input
# seams, so this installs fakes for both: the link line stays SDL-free
# like every other console test here, and the fake input state is what
# lets the edge latch and the keyboard-suspend rule be exercised at all.
# log.c comes along for OPL_WARN_F.
add_executable(keymap_test
    keymap_test.c
    ${CMAKE_SOURCE_DIR}/core/input/keymap.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(keymap_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
set_target_properties(keymap_test PROPERTIES C_STANDARD 11)
add_test(NAME keymap_test COMMAND keymap_test)

# log_snapshot_test - the logger's level filter, spec read-back and format
# (the `semantics` mode), and the same state reconfigured on one thread
# while others log and read the spec back (the `race` mode). The race runs
# twice, under AddressSanitizer (a rule list freed under a reader) and
# ThreadSanitizer (any unsynchronized access to the logger's state).
# sanitizer_run.sh exits 64 (skipped) where the sanitizer runtime does not
# start; a compiler that cannot build the sanitizer registers the same skip.
# The harness uses POSIX threads, pread and setenv, so it is not built for
# Windows.
# log_line_integrity_test - with stdout and stderr redirected to one file
# and the stderr file sink up, logger threads (plain, then JSON) and stdout
# threads write distinct records concurrently; every line of the shared file
# and of the sink log must be exactly one whole record, each record once.
# POSIX threads and dup2, so not built for Windows.
if(NOT WIN32)
    find_package(Threads REQUIRED)
    add_executable(log_line_integrity_test
        log_line_integrity_test.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c
        ${CMAKE_SOURCE_DIR}/core/diag/log_file.c
        ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
    target_include_directories(log_line_integrity_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include)
    target_link_libraries(log_line_integrity_test PRIVATE SDL3::SDL3-static Threads::Threads)
    set_target_properties(log_line_integrity_test PROPERTIES C_STANDARD 11)
    add_test(NAME log_line_integrity_test COMMAND log_line_integrity_test)
    set_tests_properties(log_line_integrity_test PROPERTIES TIMEOUT 60)
endif()

if(NOT WIN32)
    find_package(Threads REQUIRED)
    add_executable(log_snapshot_test
        log_snapshot_test.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(log_snapshot_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include)
    set_target_properties(log_snapshot_test PROPERTIES C_STANDARD 11)
    target_link_libraries(log_snapshot_test PRIVATE Threads::Threads)
    add_test(NAME log_snapshot_semantics COMMAND log_snapshot_test semantics)
    set_tests_properties(log_snapshot_semantics PROPERTIES LABELS "log")
    include(CheckCSourceCompiles)
    foreach(san address thread)
        set(CMAKE_REQUIRED_FLAGS "-fsanitize=${san}")
        set(CMAKE_REQUIRED_LINK_OPTIONS "-fsanitize=${san}")
        check_c_source_compiles("int main(void) { return 0; }"
            OPENPETE_HAVE_FSANITIZE_${san})
        unset(CMAKE_REQUIRED_FLAGS)
        unset(CMAKE_REQUIRED_LINK_OPTIONS)
        set(test_name log_snapshot_race_${san})
        if(OPENPETE_HAVE_FSANITIZE_${san})
            set(target log_snapshot_test_${san})
            add_executable(${target}
                log_snapshot_test.c
                ${CMAKE_SOURCE_DIR}/core/diag/log.c)
            target_include_directories(${target} PRIVATE
                ${CMAKE_SOURCE_DIR}/core/include)
            set_target_properties(${target} PROPERTIES C_STANDARD 11)
            target_compile_options(${target} PRIVATE
                -fsanitize=${san} -fno-omit-frame-pointer -g -O1)
            target_link_options(${target} PRIVATE -fsanitize=${san})
            target_link_libraries(${target} PRIVATE Threads::Threads)
            add_test(NAME ${test_name}
                COMMAND sh ${CMAKE_CURRENT_SOURCE_DIR}/sanitizer_run.sh
                        $<TARGET_FILE:${target}> race 2 3 200000)
        else()
            add_test(NAME ${test_name} COMMAND sh -c
                "echo '-fsanitize=${san} does not build here; skipped'; exit 64")
        endif()
        set_tests_properties(${test_name} PROPERTIES
            LABELS "log;sanitizer" SKIP_RETURN_CODE 64 TIMEOUT 120)
    endforeach()
endif()

# psx_region_test - verifies the PSX RAM virtualization region table
# (registration / lookup / overlap-rejection). Compiles psx_region.c
# directly so openpete_core's SDL3 and OpenAL dependencies stay out of a
# console test binary.
add_executable(psx_region_test
    psx_region_test.c
    ${CMAKE_SOURCE_DIR}/core/psx/psx_region.c)
target_include_directories(psx_region_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(psx_region_test PROPERTIES C_STANDARD 99)
add_test(NAME psx_region_test COMMAND psx_region_test)

# psxtrace_schedule_test - the oracle schedule's account of a CdRead or
# waited VSync its sidecars have no row left for: counted past the trace's
# last record, a failure inside the records; a bitmap or card sidecar row
# outside its bound fails that load; a synchronous read's charge ends at
# the first VSync call after its completion past record 0; an in-work
# VBLANK whose first entry is the anchor is due at the anchor; a
# synchronous read's charge stops before the first in-work VBLANK after
# its completion outside the read's spin, and a covered in-work row does
# not hold back a later row's gate. One process
# per case, since
# the schedule keeps its state in file statics. Compiles
# psxtrace_schedule.c and log.c directly; the test defines the anchor
# counters and the root counter 2 hook the schedule links against.
add_executable(psxtrace_schedule_test
    psxtrace_schedule_test.c
    ${CMAKE_SOURCE_DIR}/core/diag/psxtrace_schedule.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(psxtrace_schedule_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(psxtrace_schedule_test PROPERTIES C_STANDARD 11)
add_test(NAME psxtrace_schedule_card_abort COMMAND psxtrace_schedule_test card-abort)
add_test(NAME psxtrace_schedule_card_abort_other COMMAND psxtrace_schedule_test card-abort-other)
add_test(NAME psxtrace_schedule_card_abort_refused COMMAND psxtrace_schedule_test card-abort-refused)
add_test(NAME psxtrace_schedule_past_end COMMAND psxtrace_schedule_test past-end)
add_test(NAME psxtrace_schedule_beyond_inside COMMAND psxtrace_schedule_test inside)
add_test(NAME psxtrace_schedule_bounds COMMAND psxtrace_schedule_test bounds)
add_test(NAME psxtrace_schedule_bounds_ok COMMAND psxtrace_schedule_test bounds-ok)
add_test(NAME psxtrace_schedule_sync_sample COMMAND psxtrace_schedule_test sync-sample)
add_test(NAME psxtrace_schedule_sync_sample_boot COMMAND psxtrace_schedule_test sync-sample-boot)
add_test(NAME psxtrace_schedule_vblpos_anchor COMMAND psxtrace_schedule_test vblpos-anchor)
add_test(NAME psxtrace_schedule_sync_spin COMMAND psxtrace_schedule_test sync-spin)
add_test(NAME psxtrace_schedule_vblpos_covered COMMAND psxtrace_schedule_test vblpos-covered)
add_test(NAME psxtrace_schedule_vblpos_store COMMAND psxtrace_schedule_test vblpos-store)
add_test(NAME psxtrace_schedule_vblpos_store_old COMMAND psxtrace_schedule_test vblpos-store-old)
# The digest of VBLANK 15 at the second store to 0x8006E484, called from 0x80001234; a version 2 file's replay prints none.
set_tests_properties(psxtrace_schedule_vblpos_store PROPERTIES PASS_REGULAR_EXPRESSION
    "at loads 0x0+, at stores 0x653ed3278439d83d.*vblpos-store: PASS" FAIL_REGULAR_EXPRESSION "FAIL")
set_tests_properties(psxtrace_schedule_vblpos_store_old PROPERTIES FAIL_REGULAR_EXPRESSION "FAIL;digest of the deliveries")
foreach(_case RANGE 8)
    add_test(NAME psxtrace_schedule_vblpos_columns_${_case} COMMAND psxtrace_schedule_test vblpos-columns-${_case})
endforeach()
add_test(NAME psxtrace_schedule_vblpos_missed COMMAND psxtrace_schedule_test vblpos-missed)
set_tests_properties(psxtrace_schedule_vblpos_missed PROPERTIES PASS_REGULAR_EXPRESSION
    "before the wait: 3 of 5.*vblpos-missed: PASS" FAIL_REGULAR_EXPRESSION "FAIL")
add_test(NAME psxtrace_schedule_cdsync_owed COMMAND psxtrace_schedule_test cdsync-owed)
set_tests_properties(psxtrace_schedule_cdsync_owed PROPERTIES PASS_REGULAR_EXPRESSION
    "CdSync polls: 6 answered from the reference's rows, 9 of the reference's unmade.*cdsync-owed: PASS" FAIL_REGULAR_EXPRESSION "FAIL")
add_test(NAME psxtrace_schedule_cdsync_own COMMAND psxtrace_schedule_test cdsync-own)
set_tests_properties(psxtrace_schedule_cdsync_own PROPERTIES PASS_REGULAR_EXPRESSION
    "by openpete: 3 of 6, digest 0x45cc1591e5ef5c02.*cdsync-own: PASS" FAIL_REGULAR_EXPRESSION "FAIL")
add_test(NAME psxtrace_schedule_cdsync_own_other COMMAND psxtrace_schedule_test cdsync-own-other)
set_tests_properties(psxtrace_schedule_cdsync_own_other PROPERTIES PASS_REGULAR_EXPRESSION
    "by openpete: 3 of 6, digest 0x18da9e3aa3f807e6.*cdsync-own: PASS" FAIL_REGULAR_EXPRESSION "FAIL")
add_test(NAME psxtrace_schedule_read_polled COMMAND psxtrace_schedule_test read-polled)
foreach(_case explained behind ahead boot)
    add_test(NAME psxtrace_schedule_read_slip_${_case} COMMAND psxtrace_schedule_test read-slip-${_case})
endforeach()
set_tests_properties(psxtrace_schedule_read_slip_explained PROPERTIES PASS_REGULAR_EXPRESSION
    "VBLANK: 0 of 2 in the boot, 1 behind by.*read-slip-explained: PASS" FAIL_REGULAR_EXPRESSION "FAIL")
set_tests_properties(psxtrace_schedule_read_slip_boot PROPERTIES PASS_REGULAR_EXPRESSION
    "VBLANK: 1 of 2 in the boot, 0 behind by.*read-slip-boot: PASS" FAIL_REGULAR_EXPRESSION "FAIL")
add_test(NAME psxtrace_schedule_spu_transfer COMMAND psxtrace_schedule_test spu-transfer)
set_tests_properties(psxtrace_schedule_spu_transfer PROPERTIES PASS_REGULAR_EXPRESSION
    "SPU transfer polls answered otherwise by openpete: 2 of 13, digest 0x8dcdbf16ef208d0f.*spu-transfer: PASS" FAIL_REGULAR_EXPRESSION "FAIL:|: FAIL")
add_test(NAME psxtrace_schedule_spu_transfer_outlasts COMMAND psxtrace_schedule_test spu-transfer-outlasts)
add_test(NAME psxtrace_schedule_own_vsync COMMAND psxtrace_schedule_test own-vsync)
set_tests_properties(psxtrace_schedule_own_vsync PROPERTIES TIMEOUT 30)
add_test(NAME psxtrace_schedule_spu_transfer_run COMMAND psxtrace_schedule_test spu-transfer-run)
add_test(NAME psxtrace_schedule_spu_transfer_run_none COMMAND psxtrace_schedule_test spu-transfer-run-none)
add_test(NAME psxtrace_schedule_spu_transfer_run_wide COMMAND psxtrace_schedule_test spu-transfer-run-wide)
set_tests_properties(psxtrace_schedule_spu_transfer psxtrace_schedule_spu_transfer_outlasts psxtrace_schedule_spu_transfer_run
    psxtrace_schedule_spu_transfer_run_none psxtrace_schedule_spu_transfer_run_wide
    PROPERTIES TIMEOUT 30)
set_tests_properties(psxtrace_schedule_bounds PROPERTIES TIMEOUT 30)

# guest_regs_test - a callback run for an interrupt keeps its frame on the
# interrupt stack and gives the interrupted code its registers back.
add_executable(guest_regs_test guest_regs_test.c)
target_include_directories(guest_regs_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(guest_regs_test PROPERTIES C_STANDARD 11)
add_test(NAME guest_regs_test COMMAND guest_regs_test)

# psxtrace_events_test - which words a run takes from the reference's event
# table, and the tables it refuses. Compiles psxtrace_events.c directly.
add_executable(psxtrace_events_test
    psxtrace_events_test.c
    ${CMAKE_SOURCE_DIR}/core/diag/psxtrace_events.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c
    ${CMAKE_SOURCE_DIR}/core/psx/psx_bios_kernel_seed.c)
target_include_directories(psxtrace_events_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/psx)
set_target_properties(psxtrace_events_test PROPERTIES C_STANDARD 11)
add_test(NAME psxtrace_events_test
         COMMAND psxtrace_events_test ${CMAKE_CURRENT_BINARY_DIR}/psxtrace_events_test.bin)
# What was taken is logged, for the numbers the oracle gate stores.
add_test(NAME psxtrace_events_count
         COMMAND psxtrace_events_test ${CMAKE_CURRENT_BINARY_DIR}/psxtrace_events_count.bin)
set_tests_properties(psxtrace_events_count PROPERTIES PASS_REGULAR_EXPRESSION
    "event table: 0 words taken from 0 free entries of 17, 5 entries in use equal.*event table: 3 words taken from 3 free entries of 17, 5 entries in use equal")

# cdrom_replay_test - which recorded drive command answers a command of
# libcd's, with a second try of libcd's own between two reads.
add_executable(cdrom_replay_test
    cdrom_replay_test.c
    ${CMAKE_SOURCE_DIR}/core/psx/cdrom_mmio.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(cdrom_replay_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(cdrom_replay_test PROPERTIES C_STANDARD 11)
add_test(NAME cdrom_replay_test
         COMMAND cdrom_replay_test ${CMAKE_CURRENT_BINARY_DIR}/cdrom_replay_test.bin)
set_tests_properties(cdrom_replay_test PROPERTIES PASS_REGULAR_EXPRESSION
    "library queries: 15 answered from the reference's responses, 7 of the reference's unmade, 1 left at the end.*controller streams: 2 CdlReadS compared .*, 1 with none recorded.*cdrom_replay_test: PASS"
    FAIL_REGULAR_EXPRESSION "FAIL")
add_test(NAME cdrom_replay_end
         COMMAND cdrom_replay_test ${CMAKE_CURRENT_BINARY_DIR}/cdrom_replay_end.bin end)
set_tests_properties(cdrom_replay_end PROPERTIES PASS_REGULAR_EXPRESSION
    "0 CdlReadS compared .*, 5 with none recorded.*the recording ends before: sector 164468, filter 1 7,.*cdrom_replay_test: PASS"
    FAIL_REGULAR_EXPRESSION "FAIL")

# cd_spin_poll_test - header-only (cd_spin_poll.h). Which spins on a deferred
# read got their time from a recorded poll.
add_executable(cd_spin_poll_test cd_spin_poll_test.c)
target_include_directories(cd_spin_poll_test PRIVATE ${CMAKE_SOURCE_DIR}/games/common/psyq)
set_target_properties(cd_spin_poll_test PROPERTIES C_STANDARD 11)
add_test(NAME cd_spin_poll_test COMMAND cd_spin_poll_test)

# psxtrace_memory_test - which bytes of RAM a golden's `.mem` rows compare, and
# the sidecars that are refused. Compiles psxtrace_memory.c directly.
add_executable(psxtrace_memory_test
    psxtrace_memory_test.c
    ${CMAKE_SOURCE_DIR}/core/diag/psxtrace_memory.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(psxtrace_memory_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(psxtrace_memory_test PROPERTIES C_STANDARD 11)
add_test(NAME psxtrace_memory_test
         COMMAND psxtrace_memory_test ${CMAKE_CURRENT_BINARY_DIR}/psxtrace_memory_test.bin)

# psxtrace_loads_test - the windows a golden's own reads give a region to
# differ in: a read's length from its sectors and speed, the first and last
# record inside, a long read outlasting a later short one, and the sidecars
# that are refused. Compiles psxtrace_loads.c directly.
add_executable(psxtrace_loads_test
    psxtrace_loads_test.c
    ${CMAKE_SOURCE_DIR}/core/diag/psxtrace_loads.c)
target_include_directories(psxtrace_loads_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(psxtrace_loads_test PROPERTIES C_STANDARD 11)
add_test(NAME psxtrace_loads_test
         COMMAND psxtrace_loads_test ${CMAKE_CURRENT_BINARY_DIR}/psxtrace_loads_test.bin)

# psxtrace_ratchet_test - the oracle's event ratchet: a row's listed GTE
# events, VBL events and gameplay bursts pass, an unlisted one is new, a
# listed one the run never produced is stale; and the carry, VBL-event and
# load-span rules on synthetic record sequences. Compiles
# psxtrace_ratchet.c, log.c and tomlc99 directly.
add_executable(psxtrace_ratchet_test
    psxtrace_ratchet_test.c
    ${CMAKE_SOURCE_DIR}/core/diag/psxtrace_ratchet.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c
    ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
target_include_directories(psxtrace_ratchet_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(psxtrace_ratchet_test PROPERTIES C_STANDARD 11)
add_test(NAME psxtrace_ratchet_test
         COMMAND psxtrace_ratchet_test ${CMAKE_CURRENT_BINARY_DIR}/psxtrace_ratchet_test.toml)

# psx_runtime_layout_test - static assertions that CPUState in
# core/include/psxrt/psx_runtime.h has the offset, size and type of every
# field of the recompiler runner's CPUState, which savestates and mods built
# against an earlier SDK depend on. The only target that reads the runner
# header.
add_executable(psx_runtime_layout_test psx_runtime_layout_test.c)
target_include_directories(psx_runtime_layout_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(psx_runtime_layout_test PROPERTIES C_STANDARD 11)
add_test(NAME psx_runtime_layout_test COMMAND psx_runtime_layout_test)

# psx_span_test - the span form of the guest-pointer resolver and the
# width-checked bus accessors at the ends of main RAM, the scratchpad and a
# registered region. Compiles cpu.c and psx_region.c with local stubs for
# the CD-ROM register model, the BIOS ROM window and the logger.
add_executable(psx_span_test
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    psx_span_test.c
    ${CMAKE_SOURCE_DIR}/core/psx/cpu.c
    ${CMAKE_SOURCE_DIR}/core/psx/psx_region.c)
target_include_directories(psx_span_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(psx_span_test PROPERTIES C_STANDARD 11)
add_test(NAME psx_span_test COMMAND psx_span_test)

# psx_span_test_nomirror - the same checks over a bus built with the RAM
# mirror removed (OPENPETE_PSX_RAM_MIRROR_END = 2 MB): the mirror checks
# must fail, so the test is expected to fail.
add_executable(psx_span_test_nomirror
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    psx_span_test.c
    ${CMAKE_SOURCE_DIR}/core/psx/cpu.c
    ${CMAKE_SOURCE_DIR}/core/psx/psx_region.c)
target_include_directories(psx_span_test_nomirror PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
target_compile_definitions(psx_span_test_nomirror PRIVATE OPENPETE_PSX_RAM_MIRROR_END=0x00200000u)
set_target_properties(psx_span_test_nomirror PROPERTIES C_STANDARD 11)
add_test(NAME psx_span_test_nomirror COMMAND psx_span_test_nomirror)
set_tests_properties(psx_span_test_nomirror PROPERTIES WILL_FAIL TRUE)
set_tests_properties(psx_span_test psx_span_test_nomirror PROPERTIES LABELS "mirror")

# present_ram_assert_test - the present-thread write refusal
# (OPENPETE_PRESENT_RAM_ASSERT, core/psx/cpu.c): a thread bound to `present`
# reads guest RAM through the resolvers, and a store through its pointer
# aborts a forked child with the named message (the negative control).
# Linux only: the refusal maps a memfd twice.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    find_package(Threads REQUIRED)
    add_executable(present_ram_assert_test
        ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
        present_ram_assert_test.c
        ${CMAKE_SOURCE_DIR}/core/psx/cpu.c
        ${CMAKE_SOURCE_DIR}/core/psx/psx_region.c)
    target_include_directories(present_ram_assert_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    target_link_libraries(present_ram_assert_test PRIVATE Threads::Threads)
    set_target_properties(present_ram_assert_test PROPERTIES C_STANDARD 11)
    add_test(NAME present_ram_assert_test COMMAND present_ram_assert_test)
    set_tests_properties(present_ram_assert_test PROPERTIES LABELS "thread-roles" TIMEOUT 30)
endif()

# s2_grid_relink_test - Spyro 2's moby grid relink (func_80041538), its
# recompiled body copied verbatim from the generated C, run on the bus of
# psx_span_test against a RAM image holding only the grid pointer, the
# grid and one moby moved to a negative X with flag 2: the moby must end in
# bucket 159. The _nomirror build (mirror removed as above) passes only when
# the unlink walk at 0x80041634 runs to the poll cap, proving the first
# build's pass rests on the mirror. Needs Spyro 2's generated C.
set(_s2_generated ${CMAKE_SOURCE_DIR}/games/spyro-2/generated/PSX.EXE_full.c)
if("spyro-2" IN_LIST OPENPETE_GAMES AND EXISTS ${_s2_generated})
    set(_s2_relink_c ${CMAKE_CURRENT_BINARY_DIR}/s2_func_80041538.gen.c)
    add_custom_command(
        OUTPUT  ${_s2_relink_c}
        COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/extract_recomp_function.py
                ${_s2_generated} func_80041538 ${_s2_relink_c}
        DEPENDS ${_s2_generated} ${CMAKE_CURRENT_SOURCE_DIR}/extract_recomp_function.py
        COMMENT "Copying Spyro 2 func_80041538 out of the generated C")
    foreach(_variant s2_grid_relink_test s2_grid_relink_test_nomirror)
        add_executable(${_variant}
            ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
            s2_grid_relink_test.c
            ${_s2_relink_c}
            ${CMAKE_SOURCE_DIR}/core/psx/cpu.c
            ${CMAKE_SOURCE_DIR}/core/psx/psx_region.c)
        target_include_directories(${_variant} PRIVATE
            ${CMAKE_SOURCE_DIR}/core/include
            ${CMAKE_SOURCE_DIR}/core/include/psxrt)
        set_target_properties(${_variant} PROPERTIES C_STANDARD 11)
        add_test(NAME ${_variant} COMMAND ${_variant})
        set_tests_properties(${_variant} PROPERTIES LABELS "mirror" TIMEOUT 30)
    endforeach()
    target_compile_definitions(s2_grid_relink_test_nomirror PRIVATE OPENPETE_PSX_RAM_MIRROR_END=0x00200000u)
endif()

# s2_boss_intro_test - Spyro 2's warp to a boss skips another boss's intro by
# the guest's words alone, so also in a process that loaded a state saved
# during the warp.
if("spyro-2" IN_LIST OPENPETE_GAMES)
    add_executable(s2_boss_intro_test
        s2_boss_intro_test.c
        ${CMAKE_SOURCE_DIR}/games/spyro-2/features/levelwarp.c)
    target_include_directories(s2_boss_intro_test PRIVATE
        ${CMAKE_SOURCE_DIR}/games/common
        ${CMAKE_SOURCE_DIR}/games
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    target_link_libraries(s2_boss_intro_test PRIVATE SDL3::Headers)
    set_target_properties(s2_boss_intro_test PROPERTIES C_STANDARD 11)
    add_test(NAME s2_boss_intro_test COMMAND s2_boss_intro_test)
    set_tests_properties(s2_boss_intro_test PROPERTIES TIMEOUT 30)
endif()

# div_semantics_test_<game> - the first div and divu statement of each
# game's generated PSX.EXE_full.c, copied verbatim, run on R3000 results:
# x/0 and 0x80000000 / -1 never trap and leave the hardware's LO and HI.
# A recompiler that emits a bare C division for the overflow pair ends the
# test with SIGFPE.
foreach(_game IN LISTS OPENPETE_GAMES)
    set(_gen ${CMAKE_SOURCE_DIR}/games/${_game}/generated/PSX.EXE_full.c)
    if(NOT EXISTS ${_gen})
        continue()
    endif()
    set(_sites_c ${CMAKE_CURRENT_BINARY_DIR}/div_sites_${_game}.gen.c)
    add_custom_command(
        OUTPUT  ${_sites_c}
        COMMAND python3 ${CMAKE_CURRENT_SOURCE_DIR}/extract_div_sites.py ${_gen} ${_sites_c}
        DEPENDS ${_gen} ${CMAKE_CURRENT_SOURCE_DIR}/extract_div_sites.py
        COMMENT "Copying ${_game}'s first div and divu sites out of the generated C")
    add_executable(div_semantics_test_${_game} div_semantics_test.c ${_sites_c})
    target_include_directories(div_semantics_test_${_game} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    set_target_properties(div_semantics_test_${_game} PROPERTIES C_STANDARD 11)
    add_test(NAME div_semantics_test_${_game} COMMAND div_semantics_test_${_game})
    set_tests_properties(div_semantics_test_${_game} PROPERTIES LABELS "recomp" TIMEOUT 30)
endforeach()

# knob_registry_test - the M-overlay knob table: module-contributed rows
# (openpete_knob_add) landing inside their section, capacity refusal, one row
# per id, flag and env var, and KNOB_ACTION button rows. Compiles knob_registry.c directly and stubs the
# renderer/host setters it writes through, so no SDL in a console test.
# config.c comes along because the registry now asks the resolver where each
# row's value came from instead of re-deriving it - and having both tables in
# one binary is what lets this test assert they agree (see the schema
# cross-check in main).
add_executable(knob_registry_test
    knob_registry_test.c
    ${CMAKE_SOURCE_DIR}/core/config/knob_registry.c
    ${CMAKE_SOURCE_DIR}/core/config/texture_filter_choice.c
    ${CMAKE_SOURCE_DIR}/core/renderer/render_res.c
    ${CMAKE_SOURCE_DIR}/core/config/config.c
    ${CMAKE_SOURCE_DIR}/core/config/config_schema.c
    # keymap.c rides along because config.c now seeds and resolves the
    # binding store, paths.c because it decides where the [saved] zone is
    # written. No log.c: this test stubs the log entry points itself.
    ${CMAKE_SOURCE_DIR}/core/input/keymap.c
    # stick_response.c is SDL-free: the stick_response row's getter and
    # setter call it directly.
    ${CMAKE_SOURCE_DIR}/core/input/stick_response.c
    ${CMAKE_SOURCE_DIR}/core/config/paths.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
target_include_directories(knob_registry_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(knob_registry_test PROPERTIES C_STANDARD 11)
if(NOT WIN32)
    target_link_libraries(knob_registry_test PRIVATE m)   # render_res.c: floor, ceil
endif()
add_test(NAME knob_registry_test COMMAND knob_registry_test)

# knob_env_race_test - live OPENPETE_* rows edited on one thread while another
# walks the process environment with getenv and reads each row's accessor:
# an edit publishes in the row's slot (core/host/env_rows.c) and never writes
# the environment, whose new-name setenv frees the array a concurrent getenv
# walks. knob_registry_test.c is included whole for its stubs. POSIX only
# (pthreads, setenv in the test's own boot).
if(NOT WIN32)
    find_package(Threads REQUIRED)
    add_executable(knob_env_race_test
        knob_env_race_test.c
        ${CMAKE_SOURCE_DIR}/core/config/knob_registry.c
        ${CMAKE_SOURCE_DIR}/core/config/texture_filter_choice.c
        ${CMAKE_SOURCE_DIR}/core/renderer/render_res.c
        ${CMAKE_SOURCE_DIR}/core/config/config.c
        ${CMAKE_SOURCE_DIR}/core/config/config_schema.c
        ${CMAKE_SOURCE_DIR}/core/input/keymap.c
        ${CMAKE_SOURCE_DIR}/core/input/stick_response.c
        ${CMAKE_SOURCE_DIR}/core/config/paths.c
        ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
    target_include_directories(knob_env_race_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    set_target_properties(knob_env_race_test PROPERTIES C_STANDARD 11)
    target_link_libraries(knob_env_race_test PRIVATE m Threads::Threads)
    add_test(NAME knob_env_race_test COMMAND knob_env_race_test)
    set_tests_properties(knob_env_race_test PROPERTIES TIMEOUT 120)
endif()

# pose_text_test - the free-camera pose grammar --freecam-pose is checked
# against: accepted and refused forms, then every pose in the committed
# corpus manifests, so a malformed row fails here before a harness runs it.
# POSIX only (glob).
if(NOT WIN32)
    add_executable(pose_text_test
        pose_text_test.c
        ${CMAKE_SOURCE_DIR}/core/config/pose_text.c)
    target_include_directories(pose_text_test PRIVATE ${CMAKE_SOURCE_DIR}/core/include)
    set_target_properties(pose_text_test PROPERTIES C_STANDARD 11)
    add_test(NAME pose_text_test COMMAND pose_text_test ${CMAKE_SOURCE_DIR})
endif()

# paths_lock_wait_test - openpete_paths_lock_wait, the lock a first-boot
# module build takes on its module directory and a mod save sidecar write
# takes on its lock file: a waiter takes the lock only after the holding
# process (a forked child) exits, a cancelled waiter returns without it, a
# bounded waiter returns without it once the bound passes. POSIX only
# (fork).
if(NOT WIN32)
    add_executable(paths_lock_wait_test
        paths_lock_wait_test.c
        ${CMAKE_SOURCE_DIR}/core/config/paths.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(paths_lock_wait_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    set_target_properties(paths_lock_wait_test PROPERTIES C_STANDARD 11)
    add_test(NAME paths_lock_wait_test COMMAND paths_lock_wait_test)
endif()

# paths_state_file_test - openpete_paths_state_file, where the dev overlay's
# openpete-devui.ini lives: beside the state leaves in the sandbox, per-user
# and portable layouts, its directory made and the file not. POSIX only
# (mkdtemp, setenv).
if(NOT WIN32)
    add_executable(paths_state_file_test
        paths_state_file_test.c
        ${CMAKE_SOURCE_DIR}/core/config/paths.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(paths_state_file_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    set_target_properties(paths_state_file_test PROPERTIES C_STANDARD 11)
    add_test(NAME paths_state_file_test COMMAND paths_state_file_test)
endif()

# bugreport_replay_knobs_test - --bug-report-replay applies a recorded knob
# value only to a row this build classifies render, whatever class the
# bundle's knobs.txt line names. The registry and the member reader are
# stubs; SDL is linked for the bug-report headers' atomics. The replay writes
# through knob_write_* (core/config/knob_request.c).
add_executable(bugreport_replay_knobs_test
    bugreport_replay_knobs_test.c
    ${CMAKE_SOURCE_DIR}/core/record/bugreport_replay_knobs.c
    ${CMAKE_SOURCE_DIR}/core/config/knob_request.c
    ${CMAKE_SOURCE_DIR}/core/runtime/bugknobs_class.c)
target_include_directories(bugreport_replay_knobs_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
target_link_libraries(bugreport_replay_knobs_test PRIVATE SDL3::SDL3-static)
set_target_properties(bugreport_replay_knobs_test PROPERTIES C_STANDARD 11)
add_test(NAME bugreport_replay_knobs_test COMMAND bugreport_replay_knobs_test)

# audio_volume_test - the --sfx / --music slider presets: stamping, the
# re-stamp over the game's own reseeds (title screen, SpuInitialize, save
# load), and the release when the player moves that slider in the options
# menu. The module is a state machine over guest RAM, so a fake CPUState over
# a small array covers it without a controller replay.
add_executable(audio_volume_test
    audio_volume_test.c
    ${CMAKE_SOURCE_DIR}/games/spyro-1/features/audio_volume.c)
target_include_directories(audio_volume_test PRIVATE
    ${CMAKE_SOURCE_DIR}/games/spyro-1
    ${CMAKE_SOURCE_DIR}/games/common
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/host
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(audio_volume_test PROPERTIES C_STANDARD 99)
add_test(NAME audio_volume_test COMMAND audio_volume_test)

# fb_snapshot_state_test - a loaded state keeps the framebuffer pictures of the
# pause it was saved in and finds none of any other. The TU includes
# native_fb_snapshot.c with stubs for the scene ring and the VRAM model.
add_executable(fb_snapshot_state_test
    fb_snapshot_state_test.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(fb_snapshot_state_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/renderer
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
target_link_libraries(fb_snapshot_state_test PRIVATE SDL3::SDL3-static)
set_target_properties(fb_snapshot_state_test PROPERTIES C_STANDARD 11)
add_test(NAME fb_snapshot_state_test COMMAND fb_snapshot_state_test)

# state_op_queue_test - the order queued savestate requests run in: a save or
# a bug report passes a load that waits for its park site, and a save over the
# slot such a load reads ends the load.
add_executable(state_op_queue_test
    state_op_queue_test.c
    ${CMAKE_SOURCE_DIR}/core/runtime/state_op_queue.c
    ${CMAKE_SOURCE_DIR}/core/config/paths.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(state_op_queue_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/runtime
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(state_op_queue_test PROPERTIES C_STANDARD 11)
add_test(NAME state_op_queue_test COMMAND state_op_queue_test)

# wad_overlay_state_test - the file that serves a Spyro 1 level's WAD entry is
# decided anew after a loaded state: a custom level and its donor share the
# entry's sectors, and the custom file runs past the stock entry's end.
add_executable(wad_overlay_state_test
    wad_overlay_state_test.c
    ${CMAKE_SOURCE_DIR}/games/spyro-1/mods/mod_wad_overlay.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(wad_overlay_state_test PRIVATE
    ${CMAKE_SOURCE_DIR}/games/spyro-1
    ${CMAKE_SOURCE_DIR}/games/common
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
target_link_libraries(wad_overlay_state_test PRIVATE SDL3::SDL3-static)
set_target_properties(wad_overlay_state_test PROPERTIES C_STANDARD 11)
add_test(NAME wad_overlay_state_test COMMAND wad_overlay_state_test ${CMAKE_CURRENT_BINARY_DIR})

# music_route_test - the song a Spyro 1 music stream plays: the track of a
# stream a savestate restores, found from its start LBA and channel, and the
# retail end of a track a custom song had moved.
add_executable(music_route_test
    music_route_test.c
    ${CMAKE_SOURCE_DIR}/games/spyro-1/music_route.c)
target_include_directories(music_route_test PRIVATE
    ${CMAKE_SOURCE_DIR}/games/spyro-1
    ${CMAKE_SOURCE_DIR}/games/common
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(music_route_test PROPERTIES C_STANDARD 11)
target_link_libraries(music_route_test PRIVATE SDL3::SDL3-static)
add_test(NAME music_route_test COMMAND music_route_test)

# vibration_test - the --vibration strength scaling to SDL's motor range and
# the --vibration preset's state machine. SDL-free: rumble_response.c and
# rumble_motor.c are the byte-to-motor conversion, vibration.c is the
# guest-side preset over a fake CPUState. The per-byte response itself is
# rumble_response_test's. The rest of the vibration path needs a real pad and
# is covered by the virtual-pad rumble oracle instead - see
# scripts/check_rumble.sh.
add_executable(vibration_test
    vibration_test.c
    ${CMAKE_SOURCE_DIR}/core/input/rumble_response.c
    ${CMAKE_SOURCE_DIR}/core/input/rumble_motor.c
    ${CMAKE_SOURCE_DIR}/games/spyro-1/features/vibration.c)
target_include_directories(vibration_test PRIVATE
    ${CMAKE_SOURCE_DIR}/games/spyro-1
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/host
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
if(NOT WIN32)
    target_link_libraries(vibration_test PRIVATE m)   # rumble_response.c: pow
endif()
set_target_properties(vibration_test PROPERTIES C_STANDARD 99)
add_test(NAME vibration_test COMMAND vibration_test)

# rumble_response_test - the motor intensity per actuator byte,
# openpete_rumble_response (a fitted cubic), against the measured table
# data/rumble-response/, with two known-wrong curves the comparator must reject. SDL-free.
add_executable(rumble_response_test
    rumble_response_test.c
    ${CMAKE_SOURCE_DIR}/core/input/rumble_response.c)
target_include_directories(rumble_response_test PRIVATE ${CMAKE_SOURCE_DIR}/core/include)
if(NOT WIN32)
    target_link_libraries(rumble_response_test PRIVATE m)   # rumble_response.c: pow
endif()
set_target_properties(rumble_response_test PROPERTIES C_STANDARD 11)
add_test(NAME rumble_response_test COMMAND rumble_response_test
         ${CMAKE_CURRENT_SOURCE_DIR}/data/rumble-response/reference.tsv)

# host_pad_slots_test - the pad slots of two connected gamepads, over SDL's
# virtual joysticks: slot 0 is the game's player 1, also after a replug that
# puts it behind the other pad in SDL's list.
add_executable(host_pad_slots_test
    host_pad_slots_test.c
    ${CMAKE_SOURCE_DIR}/core/input/host_pad_slots.c)
target_include_directories(host_pad_slots_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/input
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include)
target_link_libraries(host_pad_slots_test PRIVATE SDL3::SDL3-static)
set_target_properties(host_pad_slots_test PROPERTIES C_STANDARD 11)
add_test(NAME host_pad_slots_test COMMAND host_pad_slots_test)
set_tests_properties(host_pad_slots_test PROPERTIES SKIP_RETURN_CODE 77)

# rumble_owner_test - the pair of a mod-driven rumble slot and whose it is
# (core/input/host_rumble.c), with two threads driving one slot. The pad
# and the input layer are stubs; SDL supplies the atomics.
if(NOT WIN32 AND TARGET SDL3::SDL3-static)
    add_executable(rumble_owner_test
        rumble_owner_test.c
        ${CMAKE_SOURCE_DIR}/core/input/host_rumble.c
        ${CMAKE_SOURCE_DIR}/core/input/rumble_response.c
        ${CMAKE_SOURCE_DIR}/core/input/rumble_motor.c)
    target_include_directories(rumble_owner_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/host
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    target_link_libraries(rumble_owner_test PRIVATE SDL3::SDL3-static Threads::Threads m)
    set_target_properties(rumble_owner_test PROPERTIES C_STANDARD 11)
    add_test(NAME rumble_owner_test COMMAND rumble_owner_test)
    set_tests_properties(rumble_owner_test PROPERTIES LABELS "mods")
endif()

# pad_invert_test - an inverted stick axis at both ends of SDL's range, over a
# virtual gamepad. The TU includes PsyX_pad.cpp and stubs its other
# dependencies.
add_executable(pad_invert_test pad_invert_test.cpp)
target_include_directories(pad_invert_test PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/pad)
target_link_libraries(pad_invert_test PRIVATE SDL3::SDL3-static)
set_target_properties(pad_invert_test PROPERTIES CXX_STANDARD 20)
add_test(NAME pad_invert_test COMMAND pad_invert_test)

# stick_response_test - --stick-response's mappings over the whole SDL axis
# range, console against the measured table data/stick-response/. SDL-free: stick_response.c alone.
add_executable(stick_response_test
    stick_response_test.c
    ${CMAKE_SOURCE_DIR}/core/input/stick_response.c)
target_include_directories(stick_response_test PRIVATE ${CMAKE_SOURCE_DIR}/core/include)
set_target_properties(stick_response_test PROPERTIES C_STANDARD 11)
add_test(NAME stick_response_test COMMAND stick_response_test
         ${CMAKE_CURRENT_SOURCE_DIR}/data/stick-response/console.runs)

# memcard_test - the host memory card against killed and failed writes and
# against card files it did not create (atomic replacement, the libmcrd and
# BIOS error paths, set-aside of unknown files, read-only headered images,
# in-place frame writes, the card guard) and the backup before a write that
# follows a savestate load. POSIX only: the cases fork.
if(NOT WIN32)
    add_executable(memcard_test
        memcard_test.c
        ${CMAKE_SOURCE_DIR}/core/host/memcard.c
        ${CMAKE_SOURCE_DIR}/core/host/card_backup.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_save_path.c
        ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/core/config/paths.c
        ${CMAKE_SOURCE_DIR}/core/diag/error_ids.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(memcard_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    set_target_properties(memcard_test PROPERTIES C_STANDARD 11)
    add_test(NAME memcard_test
             COMMAND memcard_test ${CMAKE_CURRENT_BINARY_DIR}/memcard_test.d)
endif()

# atomic_write_test - every write class of the atomic-file helper (synced,
# copy, unsynced, the .part rename, the directory swap) against an injected
# OPENPETE_WRITE_FAIL: the previous file or tree must be byte-identical, and
# the run refuses success when no failure was injected. POSIX only: the
# directory case uses dirent and rmdir.
if(NOT WIN32)
    add_executable(atomic_write_test
        atomic_write_test.c
        ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(atomic_write_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    set_target_properties(atomic_write_test PROPERTIES C_STANDARD 11)
    add_test(NAME atomic_write_test
             COMMAND atomic_write_test ${CMAKE_CURRENT_BINARY_DIR}/atomic_write_test.d)
endif()

# tile_census_test - the tile census's class-bit counters on a synthetic
# scene: every defined bit names a counter, own and backdrop forms, and a
# bit with no registered counter refuses the sidecar.
if(NOT WIN32)
    add_executable(tile_census_test
        tile_census_test.c
        ${CMAKE_SOURCE_DIR}/core/diag/tile_census.c
        ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(tile_census_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt
        ${CMAKE_SOURCE_DIR}/core/diag)
    set_target_properties(tile_census_test PROPERTIES C_STANDARD 11)
    add_test(NAME tile_census_test COMMAND tile_census_test ${CMAKE_CURRENT_BINARY_DIR})
endif()

# fatal_message_test - openpete_fatal_message's box decision against
# OPENPETE_MSGBOX_SKIP and the interactive flag, and the stderr line it
# writes when the box is suppressed. SDL3 supplies the messagebox header;
# the log file sink is stubbed. POSIX only: the capture uses dup2.
if(NOT WIN32 AND TARGET SDL3::SDL3-static)
    add_executable(fatal_message_test
        fatal_message_test.c
        ${CMAKE_SOURCE_DIR}/core/diag/fatal_message.c
        ${CMAKE_SOURCE_DIR}/core/diag/error_ids.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(fatal_message_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    target_link_libraries(fatal_message_test PRIVATE SDL3::SDL3-static)
    set_target_properties(fatal_message_test PROPERTIES C_STANDARD 11)
    add_test(NAME fatal_message_test COMMAND fatal_message_test ${CMAKE_CURRENT_BINARY_DIR})
endif()

# config_resolve_test - openpete.toml precedence. The resolver decides which
# of ~10 layers wins each knob and then materializes exactly one spelling of
# it; this pins that ordering down so an edit can't quietly re-order the
# tiers. config.c is deliberately SDL-free so it compiles straight in
# alongside tomlc99.
add_executable(config_resolve_test
    config_resolve_test.c
    ${CMAKE_SOURCE_DIR}/core/config/config.c
    ${CMAKE_SOURCE_DIR}/core/config/config_schema.c
    ${CMAKE_SOURCE_DIR}/core/input/keymap.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c
    ${CMAKE_SOURCE_DIR}/core/config/paths.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
target_include_directories(config_resolve_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
set_target_properties(config_resolve_test PROPERTIES C_STANDARD 11)
add_test(NAME config_resolve_test COMMAND config_resolve_test)

# identify_test - game identification: the serial table against every
# game's recomp.conf, and openpete_identify's source order and refusals.
# The disc read and identify.c's calls into the parser, the config layer,
# the boot line, the clock and the disc trace are stubbed in the test.
add_executable(identify_test
    identify_test.c
    ${CMAKE_SOURCE_DIR}/core/config/identify.c
    ${CMAKE_SOURCE_DIR}/core/config/game_registry.c
    ${CMAKE_SOURCE_DIR}/core/diag/error_ids.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(identify_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
target_compile_definitions(identify_test PRIVATE
    OPENPETE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
set_target_properties(identify_test PROPERTIES C_STANDARD 11)
add_test(NAME identify_test COMMAND identify_test)

# options_validate_test - the option parser's shared value validator: a
# refused value fails when typed and warns and keeps the default from
# openpete.toml or an env spelling, strict mode fails both, the env spellings
# resolved after the flags (an [env] table reaches them), and
# openpete_options_effective. options.c calls SDL for the --bk2-record
# directory, so the test links SDL statically; the game hooks, the SDL key
# names and the anchor parser are stubbed.
if(TARGET SDL3::SDL3-static)
    add_executable(options_validate_test
        options_validate_test.c
        ${CMAKE_SOURCE_DIR}/core/config/options.c
        ${CMAKE_SOURCE_DIR}/core/launcher/update_check.c
        ${CMAKE_SOURCE_DIR}/core/config/pose_text.c
        ${CMAKE_SOURCE_DIR}/core/renderer/render_res.c
        ${CMAKE_SOURCE_DIR}/core/config/config.c
        ${CMAKE_SOURCE_DIR}/core/config/config_schema.c
        ${CMAKE_SOURCE_DIR}/core/input/keymap.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c
        ${CMAKE_SOURCE_DIR}/core/config/paths.c
        ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
    target_include_directories(options_validate_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include)
    target_link_libraries(options_validate_test PRIVATE SDL3::SDL3-static)
    if(NOT WIN32)
        target_link_libraries(options_validate_test PRIVATE m)
    endif()
    set_target_properties(options_validate_test PROPERTIES C_STANDARD 11)
    add_test(NAME options_validate_test COMMAND options_validate_test)
endif()

# record_encode_bench - encode-throughput validation for --record. Drives the swscale RGBA->yuv420p ->
# libx264 path with synthetic frames as fast as the encoder allows and
# reports the sustained fps (480 is the target). Self-contained: finds
# libav* locally so the unit-test dir needn't depend on link order with
# core/. The ctest floor is loose (a gross-regression catch); the real
# number is printed in the RESULT line.
# Native only: host pkg-config resolves host libav, which would poison a
# cross compile (and there's no target libav to link). Mirrors the guard in
# core/CMakeLists.txt.
# Gated on OPENPETE_ENABLE_RECORD too: distribution presets set it OFF, and a
# dist build must not link the GPL libav* anywhere in the tree - not even in a
# (never-shipped) test binary.
find_package(PkgConfig QUIET)
if(OPENPETE_ENABLE_RECORD AND PkgConfig_FOUND AND NOT CMAKE_CROSSCOMPILING)
    pkg_check_modules(BENCH_LIBAV QUIET IMPORTED_TARGET
        libavformat libavcodec libavutil libswscale)
    if(BENCH_LIBAV_FOUND)
        add_executable(record_encode_bench
            ${CMAKE_SOURCE_DIR}/tests/bench/record_encode_bench.c)
        target_link_libraries(record_encode_bench PRIVATE PkgConfig::BENCH_LIBAV)
        set_target_properties(record_encode_bench PROPERTIES C_STANDARD 11)
        add_test(NAME record_encode_bench
                 COMMAND record_encode_bench --width 854 --height 480
                         --frames 1000 --fps 480 --min-fps 60
                         --out ${CMAKE_CURRENT_BINARY_DIR}/encode-bench.mkv)
        set_tests_properties(record_encode_bench PROPERTIES
            LABELS "slow;tooling"
            # An encoder throughput floor measured beside a game process
            # measures the machine; share the game tests' lock.
            RESOURCE_LOCK openpete_game
            TIMEOUT 120)
    endif()
endif()

# openpete_osd_test - the OSD toast ring's state machine on a synthetic
# clock (coalescing, the ttl's first-geometry start, id skew between the two
# readers, eviction, the rate limit, the stack glide). openpete_osd.c is
# compiled directly and SDL's mutex API is faked in the test, so the link
# line stays SDL-free like the rest of the console tests here. log.c comes
# along for the toast ring's debug lines.
add_executable(openpete_osd_test
    openpete_osd_test.c
    ${CMAKE_SOURCE_DIR}/core/ui/openpete_osd.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(openpete_osd_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
target_include_directories(openpete_osd_test SYSTEM PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/SDL/include)
set_target_properties(openpete_osd_test PROPERTIES C_STANDARD 11)
add_test(NAME openpete_osd_test COMMAND openpete_osd_test)

# vstream_test - the moby vertex-stream resolver + handle table
# (core/psx/vstream.c): stock pass-through, handle indexing in both
# encodings, bind-once entries, and the bounded host alias through a
# registered region reached via a top-bit-masked (KUSEG) pointer.
add_executable(vstream_test
    vstream_test.c
    ${CMAKE_SOURCE_DIR}/core/psx/vstream.c
    ${CMAKE_SOURCE_DIR}/core/psx/psx_region.c)
target_include_directories(vstream_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(vstream_test PROPERTIES C_STANDARD 99)
add_test(NAME vstream_test COMMAND vstream_test)

# mod_arena_test - the guest arena's two pools (core/mods/mod_arena.c):
# pool selection by flag, the upper-then-lower segment order, per-segment
# exhaustion naming every owner, the version-3 section mapped onto the
# upper segment, the version-4 and in-memory snapshot round trips, KSEG2
# refusal, a read past a committed extent answered by the ROM model, and
# the rewind page tables (core/record/rewind_pages.c) over the three ranges.
# Links the region table, the bus accessors, the stream-handle table and
# the flat vector; the logger, CD-ROM registers and BIOS ROM are stubs.
add_executable(mod_arena_test
    mod_arena_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_arena.c
    ${CMAKE_SOURCE_DIR}/core/record/rewind_pages.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/psx/vstream.c
    ${CMAKE_SOURCE_DIR}/core/psx/cpu.c
    ${CMAKE_SOURCE_DIR}/core/psx/psx_region.c)
target_include_directories(mod_arena_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_arena_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_arena_test COMMAND mod_arena_test)
set_tests_properties(mod_arena_test PROPERTIES LABELS "mods")

# mod_chain_test - the override frame stack (core/mods/mod_chain.c): a
# removal of a frame's own link or of links ahead of it while the frame is
# live keeps base() on the next remaining link, a removal at index 0 and a
# re-insert included; base() and crash attribution under a site opened over
# a live frame; a bus frame refused by base(), named by attribution, left
# alone by the re-anchor; the guest-byte guard batch's deferred stretch and
# its owner attribution. Includes the module whole; the dispatch layer,
# overlay probe, ImGui guard and clock are stubs, SDL only its headers (the
# guard thread id is stubbed in the test).
add_executable(mod_chain_test
    mod_chain_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(mod_chain_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/mods)
target_include_directories(mod_chain_test SYSTEM PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/SDL/include)
set_target_properties(mod_chain_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_chain_test COMMAND mod_chain_test)
set_tests_properties(mod_chain_test PROPERTIES LABELS "mods")

# mod_bus_test - the bus walker, membership snapshot and key table
# (core/mods/mod_bus.c) over the override frame stack (core/mods/mod_chain.c):
# walk order across a re-entry, results, the depth cap and a full frame
# stack, the saved register set and sp reserve, base() refused in a handler,
# the context and owner refusals, members disabled, retired or entered while
# a walk is in progress, record sizes, a reader thread polling
# bus_members and mod_info across publishes, and the service tables the
# snapshot carries (core/mods/mod_svc.c): export, lookup, provider order,
# toggle, strip and re-export, refusals and a lookup thread. Includes the
# three modules whole; host services are stubs.
add_executable(mod_bus_test
    mod_bus_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(mod_bus_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/mods)
target_include_directories(mod_bus_test SYSTEM PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/SDL/include)
target_compile_definitions(mod_bus_test PRIVATE OPENPETE_ENGINE_BUILD)
find_package(Threads REQUIRED)
target_link_libraries(mod_bus_test PRIVATE Threads::Threads)
set_target_properties(mod_bus_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_bus_test COMMAND mod_bus_test)
set_tests_properties(mod_bus_test PROPERTIES LABELS "mods")

# mod_hostctl_test - the host-control entries' context classes over the
# dispatch sites (a site under a shutdown hook or save-record callback
# refuses, under a UI section takes its class) and freecam_pose_get's two
# forms, and the values a row returns to as the mods that wrote it are
# switched off in each order. Includes core/mods/mod_chain.c and
# mod_host_control.c whole, over the real request queue; the registry and
# host services are stubs.
add_executable(mod_hostctl_test
    mod_hostctl_test.c
    ${CMAKE_SOURCE_DIR}/core/config/knob_request.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(mod_hostctl_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/mods)
target_compile_definitions(mod_hostctl_test PRIVATE OPENPETE_ENGINE_BUILD)
target_link_libraries(mod_hostctl_test PRIVATE SDL3::SDL3-static Threads::Threads)
set_target_properties(mod_hostctl_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_hostctl_test COMMAND mod_hostctl_test)
set_tests_properties(mod_hostctl_test PROPERTIES LABELS "mods")

# mod_hostctl_save_test - the config file after a player and two mods wrote
# one row and one mod was switched off, in every order of the four, through the
# real request queue, registry, settings writer and config file. Includes
# mod_host_control.c whole; the option parser reads each file back.
add_executable(mod_hostctl_save_test
    mod_hostctl_save_test.c
    knob_registry_stubs.c
    ${CMAKE_SOURCE_DIR}/core/config/options.c
    ${CMAKE_SOURCE_DIR}/core/config/pose_text.c
    ${CMAKE_SOURCE_DIR}/core/launcher/update_check.c
    ${CMAKE_SOURCE_DIR}/core/ui/overlay_anchor.c
    ${CMAKE_SOURCE_DIR}/core/config/knob_registry.c
    ${CMAKE_SOURCE_DIR}/core/config/texture_filter_choice.c
    ${CMAKE_SOURCE_DIR}/core/config/knob_request.c
    ${CMAKE_SOURCE_DIR}/core/config/settings_save.c
    ${CMAKE_SOURCE_DIR}/core/renderer/render_res.c
    ${CMAKE_SOURCE_DIR}/core/config/config.c
    ${CMAKE_SOURCE_DIR}/core/config/config_schema.c
    ${CMAKE_SOURCE_DIR}/core/input/keymap.c
    ${CMAKE_SOURCE_DIR}/core/input/stick_response.c
    ${CMAKE_SOURCE_DIR}/core/config/paths.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
target_include_directories(mod_hostctl_save_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/mods)
target_compile_definitions(mod_hostctl_save_test PRIVATE OPENPETE_ENGINE_BUILD)
target_link_libraries(mod_hostctl_save_test PRIVATE SDL3::SDL3-static Threads::Threads m)
set_target_properties(mod_hostctl_save_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_hostctl_save_test COMMAND mod_hostctl_save_test)
set_tests_properties(mod_hostctl_save_test PROPERTIES LABELS "mods")

# knob_queue_test - the knob request queue (core/config/knob_request.c)
# and the camera-lock pose mailbox (core/ui/camlock.c): queue order,
# same-row coalescing, fires, re-queue inside a drain, the writer stamp;
# producer threads against the drain and mailbox writers against the
# extraction. knob_queue_tsan is the same test built -fsanitize=thread (run
# under setarch -R, as the other TSan rows); knob_queue_tsan_plant adds an
# unsynchronized counter, which TSan must report.
set(KNOB_QUEUE_SOURCES
    knob_queue_test.c
    ${CMAKE_SOURCE_DIR}/core/config/knob_request.c
    ${CMAKE_SOURCE_DIR}/core/runtime/host_hold.c
    ${CMAKE_SOURCE_DIR}/core/ui/camlock.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
add_executable(knob_queue_test ${KNOB_QUEUE_SOURCES})
target_include_directories(knob_queue_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
target_link_libraries(knob_queue_test PRIVATE SDL3::SDL3-static)
set_target_properties(knob_queue_test PROPERTIES C_STANDARD 11)
add_test(NAME knob_queue_test COMMAND knob_queue_test)
set_tests_properties(knob_queue_test PROPERTIES LABELS "mods")
if(NOT WIN32 AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    add_executable(knob_queue_test_tsan ${KNOB_QUEUE_SOURCES})
    target_include_directories(knob_queue_test_tsan PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    target_compile_options(knob_queue_test_tsan PRIVATE -fsanitize=thread -g -O1)
    target_link_options(knob_queue_test_tsan PRIVATE -fsanitize=thread)
    target_link_libraries(knob_queue_test_tsan PRIVATE SDL3::SDL3-static)
    set_target_properties(knob_queue_test_tsan PROPERTIES C_STANDARD 11 INTERPROCEDURAL_OPTIMIZATION OFF)
    add_test(NAME knob_queue_tsan
             COMMAND setarch ${CMAKE_SYSTEM_PROCESSOR} -R $<TARGET_FILE:knob_queue_test_tsan>)
    set_tests_properties(knob_queue_tsan PROPERTIES LABELS "mods;tsan"
        ENVIRONMENT "TSAN_OPTIONS=halt_on_error=1 exitcode=66")
    add_test(NAME knob_queue_tsan_plant
             COMMAND setarch ${CMAKE_SYSTEM_PROCESSOR} -R $<TARGET_FILE:knob_queue_test_tsan>)
    set_tests_properties(knob_queue_tsan_plant PROPERTIES LABELS "mods;tsan"
        ENVIRONMENT "KNOB_QUEUE_PLANT=1;TSAN_OPTIONS=halt_on_error=1 exitcode=66"
        PASS_REGULAR_EXPRESSION "WARNING: ThreadSanitizer: data race")
endif()

# codegen_stamp_test - the key a first-boot module is stored under
# (games/common/codegen_stamp.cpp): one game's inputs turn its stamp alone,
# the shared kit, the recompiler and the compiler turn every game's.
add_executable(codegen_stamp_test
    codegen_stamp_test.cpp
    ${CMAKE_SOURCE_DIR}/games/common/codegen_stamp.cpp)
target_include_directories(codegen_stamp_test PRIVATE ${CMAKE_SOURCE_DIR}/games/common)
set_target_properties(codegen_stamp_test PROPERTIES CXX_STANDARD 17)
add_test(NAME codegen_stamp_test COMMAND codegen_stamp_test)

# state_card_test - a savestate's card against the ordinary card of an install
# in another folder (core/record/state_card.c): the admitted case, and each
# condition of the rule alone false.
add_executable(state_card_test
    state_card_test.c
    ${CMAKE_SOURCE_DIR}/core/record/state_card.c
    ${CMAKE_SOURCE_DIR}/core/config/paths.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(state_card_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/record)
set_target_properties(state_card_test PROPERTIES C_STANDARD 11)
add_test(NAME state_card_test COMMAND state_card_test ${CMAKE_CURRENT_BINARY_DIR}/state_card_test.d)
set_tests_properties(state_card_test PROPERTIES LABELS "savestate")

# state_ident_test - the identity in a state file's header
# (core/record/state_ident.c): a module of the same disc with another codegen
# stamp reads the same states; another disc, layout number or register file is
# refused; both hashed forms equal values computed outside the program.
add_executable(state_ident_test
    state_ident_test.c
    ${CMAKE_SOURCE_DIR}/core/record/state_ident.c
    ${CMAKE_SOURCE_DIR}/core/host/sha256.c)
target_include_directories(state_ident_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/host
    ${CMAKE_SOURCE_DIR}/core/record)
set_target_properties(state_ident_test PROPERTIES C_STANDARD 11)
add_test(NAME state_ident_test COMMAND state_ident_test)
set_tests_properties(state_ident_test PROPERTIES LABELS "savestate")

# mod_save_block_test - the mod-save key's block a savestate carries
# (core/mods/mod_save.c): a block with a legacy length, key, key slot or
# save index out of range is refused at parse, and a well-formed block
# restores and saves back unchanged. Includes the module whole; host
# services are stubs.
add_executable(mod_save_block_test
    mod_save_block_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_save_path.c
    ${CMAKE_SOURCE_DIR}/core/host/sha256.c
    ${CMAKE_SOURCE_DIR}/core/config/paths.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(mod_save_block_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_save_block_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_save_block_test COMMAND mod_save_block_test)
set_tests_properties(mod_save_block_test PROPERTIES LABELS "mods")

# mod_save_pend_test - the pending asynchronous-write entries a savestate
# carries (core/mods/mod_save.c): a wrapping entry length, a covered record
# index past the records and pending-load candidates past the card slots
# are refused at parse; a well-formed entry completes. Includes the module
# whole; host services are stubs. POSIX only: fork.
# mod_spv_reflect_test - the SPIR-V layout queries
# (core/mods/mod_spv_reflect.c) against modules too short for an operand,
# sizes past 32 bits, a self-referencing vector and a wrapping member index,
# each ending at a guard page. POSIX only: mmap and fork.
if(NOT WIN32)
    add_executable(mod_save_pend_test
        mod_save_pend_test.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_save_path.c
        ${CMAKE_SOURCE_DIR}/core/host/sha256.c
        ${CMAKE_SOURCE_DIR}/core/config/paths.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(mod_save_pend_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt
        ${CMAKE_SOURCE_DIR}/core/mods)
    set_target_properties(mod_save_pend_test PROPERTIES C_STANDARD 11)
    add_test(NAME mod_save_pend_test COMMAND mod_save_pend_test)
    set_tests_properties(mod_save_pend_test PROPERTIES LABELS "mods")

    add_executable(mod_spv_reflect_test
        mod_spv_reflect_test.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_reflect.c)
    target_include_directories(mod_spv_reflect_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/mods)
    set_target_properties(mod_spv_reflect_test PROPERTIES C_STANDARD 11)
    add_test(NAME mod_spv_reflect_test COMMAND mod_spv_reflect_test)
    set_tests_properties(mod_spv_reflect_test PROPERTIES LABELS "mods")
endif()

# mod_texture_test - mod texture registration (core/mods/mod_texture.c) at
# its size bounds: 4 * w * h past 32 bits and a side past 1024 refused
# before allocation, 1024 x 1024 registered and read back. The mods calls
# are stubs.
add_executable(mod_texture_test
    mod_texture_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_texture.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/host/stb_image_impl.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(mod_texture_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/mods
    ${CMAKE_SOURCE_DIR}/third_party
    ${CMAKE_SOURCE_DIR}/third_party/stb)
if(NOT WIN32)
    target_link_libraries(mod_texture_test PRIVATE m)
endif()
set_target_properties(mod_texture_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_texture_test COMMAND mod_texture_test)
set_tests_properties(mod_texture_test PROPERTIES LABELS "mods")

# mod_save_sidecar_test - a card's save-record file (core/mods/mod_save.c)
# on disk: the games of one card keep their records apart in it, what this
# program does not know is carried through a write, and each game takes its
# own out of the file of earlier programs; a sidecar that exists but cannot be read (mode 0200) is
# byte-identical after a save and is merged into once readable; two
# processes holding one card directory each keep the other's snapshots,
# in sequence and saving concurrently under the lock. Includes the module
# whole; the atomic write and the lock are the real ones, other host
# services are stubs. POSIX only: fork and chmod.
if(NOT WIN32)
    add_executable(mod_save_sidecar_test
        mod_save_sidecar_test.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_save_path.c
        ${CMAKE_SOURCE_DIR}/core/host/sha256.c
        ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/core/config/paths.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(mod_save_sidecar_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt
        ${CMAKE_SOURCE_DIR}/core/mods)
    set_target_properties(mod_save_sidecar_test PROPERTIES C_STANDARD 11)
    add_test(NAME mod_save_sidecar_test
             COMMAND mod_save_sidecar_test ${CMAKE_CURRENT_BINARY_DIR}/mod_save_sidecar_test.d)
    set_tests_properties(mod_save_sidecar_test PROPERTIES LABELS "mods")
endif()

# level_sky_test - the sky of a custom level's data file
# (games/spyro-1/mods/level_sky.h) under damaged sizes, counts and lengths.
add_executable(level_sky_test level_sky_test.c)
target_include_directories(level_sky_test PRIVATE ${CMAKE_SOURCE_DIR}/games/spyro-1/mods)
set_target_properties(level_sky_test PROPERTIES C_STANDARD 11)
add_test(NAME level_sky_test COMMAND level_sky_test)
set_tests_properties(level_sky_test PROPERTIES LABELS "mods")

# mod_wad_overlay_test - a level override serves a whole load or none of it
# (games/spyro-1/mods/mod_wad_overlay.c): the file cut, removed or unreadable
# between the reads of one load. POSIX only: chmod.
if(NOT WIN32)
    add_executable(mod_wad_overlay_test
        mod_wad_overlay_test.c
        ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
        ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(mod_wad_overlay_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt
        ${CMAKE_SOURCE_DIR}/games/spyro-1/mods)
    set_target_properties(mod_wad_overlay_test PROPERTIES C_STANDARD 11)
    add_test(NAME mod_wad_overlay_test
             COMMAND mod_wad_overlay_test ${CMAKE_CURRENT_BINARY_DIR}/mod_wad_overlay_test.d)
    set_tests_properties(mod_wad_overlay_test PROPERTIES LABELS "mods")
endif()

# damaged_input_test - the readers that are functions of their bytes alone
# (TOML, the bk2 input log, SPIR-V, the WAV header, a custom level's sky)
# over a small sample of each cut at every length and with every byte
# replaced by every value, each input ending at a guard page. About a second.
# POSIX only: mmap, fork, fmemopen.
if(NOT WIN32)
    add_executable(damaged_input_test
        damaged_input_test.c
        ${CMAKE_SOURCE_DIR}/core/record/bk2_movie.c
        ${CMAKE_SOURCE_DIR}/core/host/wav_loader.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_reflect.c
        ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c
        ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c
        ${CMAKE_SOURCE_DIR}/third_party/miniz/miniz.c)
    target_include_directories(damaged_input_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/host
        ${CMAKE_SOURCE_DIR}/core/mods
        ${CMAKE_SOURCE_DIR}/games/spyro-1/mods
        ${CMAKE_SOURCE_DIR}/third_party/miniz)
    target_link_libraries(damaged_input_test PRIVATE SDL3::SDL3-static)
    set_target_properties(damaged_input_test PROPERTIES C_STANDARD 11)
    add_test(NAME damaged_input_test COMMAND damaged_input_test)
    set_tests_properties(damaged_input_test PROPERTIES TIMEOUT 300)
endif()

# mod_config_write_test - the Mods panel's edit of a mod's config.toml
# (core/mods/mod_config.c) on disk: other lines are kept, an absent file is
# created, one that cannot be read is left as it is. POSIX only: chmod.
if(NOT WIN32)
    add_executable(mod_config_write_test
        mod_config_write_test.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_config.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
        ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
        ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c
        ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
    target_include_directories(mod_config_write_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/mods)
    set_target_properties(mod_config_write_test PROPERTIES C_STANDARD 11)
    add_test(NAME mod_config_write_test
             COMMAND mod_config_write_test ${CMAKE_CURRENT_BINARY_DIR}/mod_config_write_test.d)
    set_tests_properties(mod_config_write_test PROPERTIES LABELS "mods")
endif()

# text_moby_id_test - the HUD text-glyph provenance table
# (games/spyro-1/renderer/text_moby_id.c): keys are the emitter call, not
# the pool address; a generation survives its own draw's drain and is
# cleared by a drain with no emit between it (a draw that allocates pool
# mobys without the text emitters, e.g. the credits roll); the class guard.
add_executable(text_moby_id_test
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    text_moby_id_test.c
    ${CMAKE_SOURCE_DIR}/games/spyro-1/renderer/text_moby_id.c)
target_include_directories(text_moby_id_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/games/spyro-1
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(text_moby_id_test PROPERTIES C_STANDARD 99)
add_test(NAME text_moby_id_test COMMAND text_moby_id_test)

# subtick_view_test - the sub-tick view (core/renderer/subtick_view.c, which
# the test includes) on a host array standing for guest RAM: every read
# against a scan of the staged spans, and a control that clears one presence
# bit and must see the reads differ.
add_executable(subtick_view_test subtick_view_test.c)
target_include_directories(subtick_view_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(subtick_view_test PROPERTIES C_STANDARD 11)
add_test(NAME subtick_view_test COMMAND subtick_view_test)

# mod_shader_compile_test - compiles every shipped mod shader (mods/*/**.vert
# and .frag) against the SDK staged next to Spyro 1's executable, through the
# compile-on-boot front end (core/mods/mod_glsl.c) - same glslang settings,
# include path and profiles - and fails on any error or when no material
# fragment was compiled. The shaders are otherwise compiled only when a mod
# loads at boot, so an SDK header change can break every material mod with
# no build or test noticing.
if(OPENPETE_BUILD_GLSLANG AND TARGET openpete-spyro1)
    add_executable(mod_shader_compile_test
        mod_shader_compile_test.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_glsl.c
        ${CMAKE_SOURCE_DIR}/core/host/sha256.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_cdata.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(mod_shader_compile_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/mods
        ${CMAKE_SOURCE_DIR}/core/rhi
        ${CMAKE_SOURCE_DIR}/third_party)
    target_include_directories(mod_shader_compile_test SYSTEM PRIVATE
        ${CMAKE_BINARY_DIR}/third_party/glslang/include)
    target_link_libraries(mod_shader_compile_test PRIVATE
        glslang glslang-default-resource-limits)
    set_target_properties(mod_shader_compile_test PROPERTIES C_STANDARD 99)
    # The staged SDK is the directory compile-on-boot resolves includes in.
    add_dependencies(mod_shader_compile_test spyro1_sdk_stage)
    openpete_game_bin(spyro-1 _shader_bin _shader_args)
    get_filename_component(_shader_dir "${_shader_bin}" DIRECTORY)
    # spirv-val, when the host has it, validates every module the
    # constant-table move rewrites; the fixture run requires one to move.
    find_program(OPENPETE_SPIRV_VAL spirv-val)
    set(_spirv_val "${OPENPETE_SPIRV_VAL}")
    if(NOT OPENPETE_SPIRV_VAL)
        set(_spirv_val "")
    endif()
    add_test(NAME mod_shader_compile
             COMMAND mod_shader_compile_test ${CMAKE_SOURCE_DIR}/mods
                     ${_shader_dir}/sdk "${_spirv_val}")
    set_tests_properties(mod_shader_compile PROPERTIES LABELS "mods")
    # mod_shader_stamp_test - the mod shader compile cache's stamp
    # (core/mods/mod_shader_stamp.c): it records every file a compile
    # includes (nested SDK includes, mod-local and subdirectory includes,
    # absent SDK probes), so an edit to any of them makes the cached SPIR-V
    # stale. POSIX only (mkdtemp, mkdir with a mode).
    if(NOT WIN32)
        add_executable(mod_shader_stamp_test
            mod_shader_stamp_test.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_shader_stamp.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_glsl.c
            ${CMAKE_SOURCE_DIR}/core/host/sha256.c
            ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
            ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
            ${CMAKE_SOURCE_DIR}/core/diag/log.c)
        target_include_directories(mod_shader_stamp_test PRIVATE
            ${CMAKE_SOURCE_DIR}/core/include
            ${CMAKE_SOURCE_DIR}/core/mods
            ${CMAKE_SOURCE_DIR}/third_party)
        target_include_directories(mod_shader_stamp_test SYSTEM PRIVATE
            ${CMAKE_BINARY_DIR}/third_party/glslang/include)
        target_link_libraries(mod_shader_stamp_test PRIVATE
            glslang glslang-default-resource-limits)
        target_link_options(mod_shader_stamp_test PRIVATE -Wl,--wrap=op_atomic_write_file)
        # Under LTO the link drops the wrapped function (rhi_compile_stress below).
        set_target_properties(mod_shader_stamp_test PROPERTIES C_STANDARD 99 INTERPROCEDURAL_OPTIMIZATION OFF)
        add_dependencies(mod_shader_stamp_test spyro1_sdk_stage)
        add_test(NAME mod_shader_stamp
                 COMMAND mod_shader_stamp_test ${_shader_dir}/sdk
                         ${CMAKE_SOURCE_DIR}/mods/declarative-reshade/shaders/tint.frag)
        set_tests_properties(mod_shader_stamp PROPERTIES LABELS "mods")
        # mod_shader_ihash_test - the interface hash a prebuilt mod shader
        # must match (core/mods/mod_shader_ihash.c), one per contract file: the
        # edits that keep and those that change each on a small SDK whose values
        # are pinned, and on the staged SDK the hashes against glslang's
        # preprocessor.
        add_executable(mod_shader_ihash_test
            mod_shader_ihash_test.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_shader_ihash.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_shader_stamp.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_reflect.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_glsl.c
            ${CMAKE_SOURCE_DIR}/core/host/sha256.c
            ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
            ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
            ${CMAKE_SOURCE_DIR}/core/diag/log.c)
        target_include_directories(mod_shader_ihash_test PRIVATE
            ${CMAKE_SOURCE_DIR}/core/include
            ${CMAKE_SOURCE_DIR}/core/mods
            ${CMAKE_SOURCE_DIR}/third_party)
        target_include_directories(mod_shader_ihash_test SYSTEM PRIVATE
            ${CMAKE_BINARY_DIR}/third_party/glslang/include)
        target_link_libraries(mod_shader_ihash_test PRIVATE
            glslang glslang-default-resource-limits)
        set_target_properties(mod_shader_ihash_test PROPERTIES C_STANDARD 11)
        add_dependencies(mod_shader_ihash_test spyro1_sdk_stage)
        add_test(NAME mod_shader_ihash
                 COMMAND mod_shader_ihash_test ${_shader_dir}/sdk
                         ${CMAKE_SOURCE_DIR}/core/mods/sdk/shader_releases)
        set_tests_properties(mod_shader_ihash PROPERTIES LABELS "mods")
        # mod_shader_prebuilt_test - which `.spv` without a source the shader
        # registration (core/mods/mod_shader.c) takes: one of each contract,
        # with no sidecar, wrong ones and its own.
        add_executable(mod_shader_prebuilt_test
            mod_shader_prebuilt_test.c
            filter_mark_stub.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_shader.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_files.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_shader_stamp.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_shader_ihash.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_glsl.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_twin.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_form.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_stages.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_material_resolve.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_cdata.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_reflect.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_mat_link.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_alpha.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
            ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
            ${CMAKE_SOURCE_DIR}/core/host/sha256.c
            ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
            ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
            ${CMAKE_SOURCE_DIR}/core/diag/log.c)
        target_include_directories(mod_shader_prebuilt_test PRIVATE
            ${CMAKE_SOURCE_DIR}/core/include
            ${CMAKE_SOURCE_DIR}/core/include/psxrt
            ${CMAKE_SOURCE_DIR}/core/mods
            ${CMAKE_SOURCE_DIR}/core/host
            ${CMAKE_SOURCE_DIR}/core/rhi
            ${CMAKE_SOURCE_DIR}/third_party)
        target_include_directories(mod_shader_prebuilt_test SYSTEM PRIVATE
            ${CMAKE_BINARY_DIR}/third_party/glslang/include)
        target_link_libraries(mod_shader_prebuilt_test PRIVATE
            glslang glslang-default-resource-limits SDL3::SDL3-static ${CMAKE_DL_LIBS})
        set_target_properties(mod_shader_prebuilt_test PROPERTIES C_STANDARD 11)
        add_dependencies(mod_shader_prebuilt_test spyro1_sdk_stage)
        add_test(NAME mod_shader_prebuilt
                 COMMAND mod_shader_prebuilt_test ${_shader_dir}/sdk)
        set_tests_properties(mod_shader_prebuilt PROPERTIES LABELS "mods")
        # mod_shader_cache_test - the compile cache behind the same
        # registration: which sources compile again and what the folder holds.
        get_target_property(_shader_srcs mod_shader_prebuilt_test SOURCES)
        list(TRANSFORM _shader_srcs REPLACE "^mod_shader_prebuilt_test.c$" "mod_shader_cache_test.c")
        add_executable(mod_shader_cache_test ${_shader_srcs})
        foreach(_p INCLUDE_DIRECTORIES LINK_LIBRARIES)
            get_target_property(_v mod_shader_prebuilt_test ${_p})
            set_target_properties(mod_shader_cache_test PROPERTIES ${_p} "${_v}")
        endforeach()
        target_include_directories(mod_shader_cache_test SYSTEM PRIVATE
            ${CMAKE_BINARY_DIR}/third_party/glslang/include)
        set_target_properties(mod_shader_cache_test PROPERTIES C_STANDARD 11)
        add_dependencies(mod_shader_cache_test spyro1_sdk_stage)
        add_test(NAME mod_shader_cache
                 COMMAND mod_shader_cache_test ${_shader_dir}/sdk)
        set_tests_properties(mod_shader_cache PROPERTIES LABELS "mods")
        # mod_glsl_key_test - the build key of a compiled mod shader
        # (core/mods/mod_glsl.c): each thing glslang is given, changed alone,
        # changes it. The test includes the source to reach the options.
        add_executable(mod_glsl_key_test
            mod_glsl_key_test.c
            ${CMAKE_SOURCE_DIR}/core/host/sha256.c
            ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
            ${CMAKE_SOURCE_DIR}/core/diag/log.c)
        target_include_directories(mod_glsl_key_test PRIVATE
            ${CMAKE_SOURCE_DIR}/core/include
            ${CMAKE_SOURCE_DIR}/core/mods
            ${CMAKE_SOURCE_DIR}/third_party)
        target_include_directories(mod_glsl_key_test SYSTEM PRIVATE
            ${CMAKE_BINARY_DIR}/third_party/glslang/include)
        target_link_libraries(mod_glsl_key_test PRIVATE
            glslang glslang-default-resource-limits)
        set_target_properties(mod_glsl_key_test PROPERTIES C_STANDARD 99)
        add_test(NAME mod_glsl_key COMMAND mod_glsl_key_test)
        set_tests_properties(mod_glsl_key PROPERTIES LABELS "mods")
    endif()
    add_test(NAME mod_shader_table_move
             COMMAND mod_shader_compile_test
                     ${CMAKE_CURRENT_SOURCE_DIR}/data/spv-cdata-mods
                     ${_shader_dir}/sdk "${_spirv_val}" --expect-moved)
    set_tests_properties(mod_shader_table_move PROPERTIES LABELS "mods")

    # mod_filter_module_test - the fragment modules that draw with a mod's
    # texture filter (core/rhi/shaders/psx_tap_form.glsl): every profile with
    # filters of each kind, under a material and without one, and every stage of
    # the engine that draws filtered faces (core/mods/mod_filter_stages.h), put
    # together as the engine does and compiled against the staged SDK. Pixels
    # drawn on the host hold the filters that see no texel against the engine's
    # bilinear and against the colours worked out from the rules. POSIX only
    # (mkdtemp).
    if(NOT WIN32)
        add_executable(mod_filter_module_test
            mod_filter_module_test.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_stages.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_glsl.c
            ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_reflect.c
            ${CMAKE_SOURCE_DIR}/core/host/sha256.c
            ${CMAKE_SOURCE_DIR}/core/diag/log.c)
        target_include_directories(mod_filter_module_test PRIVATE
            ${CMAKE_SOURCE_DIR}/core/include
            ${CMAKE_SOURCE_DIR}/core/mods
            ${CMAKE_SOURCE_DIR}/third_party)
        target_include_directories(mod_filter_module_test SYSTEM PRIVATE
            ${CMAKE_BINARY_DIR}/third_party/glslang/include)
        target_link_libraries(mod_filter_module_test PRIVATE
            glslang glslang-default-resource-limits m)
        set_target_properties(mod_filter_module_test PROPERTIES C_STANDARD 99)
        add_dependencies(mod_filter_module_test spyro1_sdk_stage)
        add_test(NAME mod_filter_module
                 COMMAND mod_filter_module_test ${_shader_dir}/sdk
                         ${CMAKE_BINARY_DIR}/core/rhi/shaders
                         ${CMAKE_SOURCE_DIR}/mods "${_spirv_val}")
        set_tests_properties(mod_filter_module PROPERTIES LABELS "mods")
    endif()

    # mod_material_link_test - material composition by source prefixing
    # (core/mods/mod_mat_link.c): every in-tree material shader classified
    # linkable or not with its reason (each linkable but mat-chain-unlinkable,
    # which declares a buffer of its own to be unlinkable), the fixture cases under
    # data/mat-link/cases.tsv, and every combined module compiled, checked by
    # spirv-val and rebuilt in other member orders to the same bytes. The
    # _vk test creates each module's pipelines on a headless device under
    # the Khronos validation layer (exit 77 without a device or the layer).
    add_executable(mod_material_link_test
        mod_material_link_test.c
        mod_material_link_vk.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_mat_link.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_alpha.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_reflect.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_glsl.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_cdata.c
        ${CMAKE_SOURCE_DIR}/core/host/sha256.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(mod_material_link_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/mods
        ${CMAKE_SOURCE_DIR}/core/rhi
        ${CMAKE_SOURCE_DIR}/third_party)
    target_include_directories(mod_material_link_test SYSTEM PRIVATE
        ${CMAKE_BINARY_DIR}/third_party/glslang/include)
    target_link_libraries(mod_material_link_test PRIVATE
        glslang glslang-default-resource-limits openpete_rhi SDL3::SDL3-static ${CMAKE_DL_LIBS})
    set_target_properties(mod_material_link_test PROPERTIES C_STANDARD 11)
    add_dependencies(mod_material_link_test spyro1_sdk_stage)
    add_test(NAME mod_material_link
             COMMAND mod_material_link_test ${_shader_dir}/sdk "${_spirv_val}"
                     --expect-linkable
                     --expect-unlinkable mat-chain-unlinkable/shaders/tint_table.frag
                     --census ${CMAKE_SOURCE_DIR}/mods
                     --fixtures ${CMAKE_CURRENT_SOURCE_DIR}/data/mat-link)
    set_tests_properties(mod_material_link PROPERTIES LABELS "mods")
    add_test(NAME mod_material_link_vk
             COMMAND mod_material_link_test ${_shader_dir}/sdk "${_spirv_val}" --vk
                     --expect-linkable
                     --expect-unlinkable mat-chain-unlinkable/shaders/tint_table.frag
                     --census ${CMAKE_SOURCE_DIR}/mods
                     --fixtures ${CMAKE_CURRENT_SOURCE_DIR}/data/mat-link)
    set_tests_properties(mod_material_link_vk PROPERTIES LABELS "mods;vulkan"
                         SKIP_RETURN_CODE 77)

    # mod_filter_source_test - a texture filter's file checked by itself
    # (core/mods/mod_filter_source.c): for each rule a text that keeps it and
    # one that breaks it with the line and words of the refusal, the filters
    # under data/mod-filter, texts too large, too deep or too long, on a
    # thread with 1 MiB of stack, damaged modules, and an accepted filter in
    # one module with a material of the same names. What the check puts into a
    # text is run on the host (spv_run.h): bounds of indices, counters of
    # loops, and the picks of every accepted file against the author's text.
    set(MOD_FILTER_SOURCE_SOURCES
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_params.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_edit.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_macros.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_source.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_text.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_words.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_filter.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_mat_keys.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_mat_link.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_alpha.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_reflect.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_glsl.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_cdata.c
        ${CMAKE_SOURCE_DIR}/core/host/sha256.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c
        ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
    add_executable(mod_filter_source_test mod_filter_source_test.c ${MOD_FILTER_SOURCE_SOURCES})
    target_include_directories(mod_filter_source_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/mods)
    target_include_directories(mod_filter_source_test SYSTEM PRIVATE
        ${CMAKE_BINARY_DIR}/third_party/glslang/include)
    target_link_libraries(mod_filter_source_test PRIVATE
        glslang glslang-default-resource-limits $<$<NOT:$<PLATFORM_ID:Windows>>:m>)
    set_target_properties(mod_filter_source_test PROPERTIES C_STANDARD 11)
    add_dependencies(mod_filter_source_test spyro1_sdk_stage)
    add_test(NAME mod_filter_source_test
             COMMAND mod_filter_source_test ${_shader_dir}/sdk ${CMAKE_CURRENT_SOURCE_DIR}/data/mod-filter)
    set_tests_properties(mod_filter_source_test PROPERTIES LABELS "mods")

    # mod_filter_memory_test - the same check with each of its allocations
    # failing in turn: a refusal for lack of memory never names the file.
    if(NOT WIN32 AND NOT APPLE AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        add_executable(mod_filter_memory_test mod_filter_memory_test.c ${MOD_FILTER_SOURCE_SOURCES})
        target_include_directories(mod_filter_memory_test PRIVATE
            ${CMAKE_SOURCE_DIR}/core/include
            ${CMAKE_SOURCE_DIR}/core/mods)
        target_include_directories(mod_filter_memory_test SYSTEM PRIVATE
            ${CMAKE_BINARY_DIR}/third_party/glslang/include)
        target_link_libraries(mod_filter_memory_test PRIVATE glslang glslang-default-resource-limits m)
        target_link_options(mod_filter_memory_test PRIVATE
            -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc)
        set_target_properties(mod_filter_memory_test PROPERTIES
            C_STANDARD 11 INTERPROCEDURAL_OPTIMIZATION OFF)
        add_test(NAME mod_filter_memory_test COMMAND mod_filter_memory_test)
        set_tests_properties(mod_filter_memory_test PROPERTIES LABELS "mods")
    endif()

    # mod_form_test - a texture filter and a fragment stage in one module
    # (core/mods/mod_form.c, mod_twin.c and their builds in mod_shader.c):
    # materials, a combined module and every stage of the engine built with
    # filters, the form each comes to, its constant tables, whose failure a
    # failure is, each allocation failing in turn, and a second process that has
    # to find every module in the cache.
    if(TARGET mod_shader_prebuilt_test AND NOT WIN32 AND NOT APPLE AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        get_target_property(_form_srcs mod_shader_prebuilt_test SOURCES)
        list(TRANSFORM _form_srcs REPLACE "^mod_shader_prebuilt_test.c$" "mod_form_test.c")
        list(REMOVE_ITEM _form_srcs filter_mark_stub.c)   # its own takes notes
        list(APPEND _form_srcs ${MOD_FILTER_SOURCE_SOURCES})
        list(REMOVE_DUPLICATES _form_srcs)
        add_executable(mod_form_test ${_form_srcs})
        foreach(_p INCLUDE_DIRECTORIES LINK_LIBRARIES)
            get_target_property(_v mod_shader_prebuilt_test ${_p})
            set_target_properties(mod_form_test PROPERTIES ${_p} "${_v}")
        endforeach()
        target_include_directories(mod_form_test SYSTEM PRIVATE
            ${CMAKE_BINARY_DIR}/third_party/glslang/include)
        target_link_libraries(mod_form_test PRIVATE m)
        target_link_options(mod_form_test PRIVATE
            -Wl,--wrap=malloc,--wrap=calloc,--wrap=realloc)
        set_target_properties(mod_form_test PROPERTIES
            C_STANDARD 11 INTERPROCEDURAL_OPTIMIZATION OFF)
        add_dependencies(mod_form_test spyro1_sdk_stage)
        add_test(NAME mod_form_test
                 COMMAND mod_form_test ${_shader_dir}/sdk ${CMAKE_CURRENT_SOURCE_DIR}/data/mod-filter)
        set_tests_properties(mod_form_test PROPERTIES LABELS "mods" TIMEOUT 600)
        # mod_form_tsan - a combined module's compile on the pool beside a
        # sync that makes the next one, under ThreadSanitizer.
        add_executable(mod_form_test_tsan ${_form_srcs})
        foreach(_p INCLUDE_DIRECTORIES LINK_LIBRARIES LINK_OPTIONS SYSTEM_INCLUDE_DIRECTORIES)
            get_target_property(_v mod_form_test ${_p})
            if(_v)
                set_target_properties(mod_form_test_tsan PROPERTIES ${_p} "${_v}")
            endif()
        endforeach()
        target_compile_options(mod_form_test_tsan PRIVATE -fsanitize=thread -g -O1)
        target_link_options(mod_form_test_tsan PRIVATE -fsanitize=thread)
        set_target_properties(mod_form_test_tsan PROPERTIES
            C_STANDARD 11 INTERPROCEDURAL_OPTIMIZATION OFF)
        add_dependencies(mod_form_test_tsan spyro1_sdk_stage)
        add_test(NAME mod_form_tsan
                 COMMAND setarch ${CMAKE_SYSTEM_PROCESSOR} -R $<TARGET_FILE:mod_form_test_tsan> -race ${_shader_dir}/sdk)
        set_tests_properties(mod_form_tsan PROPERTIES LABELS "mods;tsan" TIMEOUT 600
            ENVIRONMENT "TSAN_OPTIONS=halt_on_error=1 exitcode=66")
    endif()

    # mod_filter_state_test - what each channel is drawn with as mods are
    # loaded, switched off and on, reloaded and gone
    # (core/mods/mod_filter_state.c, mod_filter_store.c, mod_filter_pick.c),
    # over a made-up loader and files of the test's own. mod_filter_state_tsan
    # runs its case with threads under ThreadSanitizer.
    set(MOD_FILTER_STATE_SOURCES
        mod_filter_state_test.c
        ${CMAKE_SOURCE_DIR}/core/config/paths.c
        ${CMAKE_SOURCE_DIR}/core/config/texture_filter_choice.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_params.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_numbers.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_edit.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_macros.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_mark.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_builtin.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_pick.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_result.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_source.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_state.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_store.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_files.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_text.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_words.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_filter.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_mat_keys.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_mat_link.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_alpha.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_reflect.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_glsl.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_shader_stamp.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_cdata.c
        ${CMAKE_SOURCE_DIR}/core/host/sha256.c
        ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c
        ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
    set(MOD_FILTER_STATE_TARGETS mod_filter_state_test)
    if(NOT WIN32 AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
        list(APPEND MOD_FILTER_STATE_TARGETS mod_filter_state_test_tsan)
    endif()
    foreach(_target ${MOD_FILTER_STATE_TARGETS})
        add_executable(${_target} ${MOD_FILTER_STATE_SOURCES})
        target_include_directories(${_target} PRIVATE
            ${CMAKE_SOURCE_DIR}/core/include
            ${CMAKE_SOURCE_DIR}/core/include/psxrt
            ${CMAKE_SOURCE_DIR}/core/mods)
        target_include_directories(${_target} SYSTEM PRIVATE
            ${CMAKE_BINARY_DIR}/third_party/glslang/include)
        target_link_libraries(${_target} PRIVATE
            glslang glslang-default-resource-limits SDL3::SDL3-static Threads::Threads)
        set_target_properties(${_target} PROPERTIES C_STANDARD 11)
        if(NOT WIN32 AND NOT APPLE)   # one case has the lists of the marks find no memory
            set_target_properties(${_target} PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
            target_link_options(${_target} PRIVATE -Wl,--wrap=realloc)
            target_compile_definitions(${_target} PRIVATE TEST_REALLOC_FAILS)
        endif()
    endforeach()
    add_test(NAME mod_filter_state_test
             COMMAND mod_filter_state_test ${CMAKE_CURRENT_BINARY_DIR}/mod-filter-state)
    set_tests_properties(mod_filter_state_test PROPERTIES LABELS "mods")
    if(TARGET mod_filter_state_test_tsan)
        target_compile_options(mod_filter_state_test_tsan PRIVATE -fsanitize=thread -g -O1)
        target_link_options(mod_filter_state_test_tsan PRIVATE -fsanitize=thread)
        set_target_properties(mod_filter_state_test_tsan PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
        add_test(NAME mod_filter_state_tsan
                 COMMAND setarch ${CMAKE_SYSTEM_PROCESSOR} -R $<TARGET_FILE:mod_filter_state_test_tsan>
                         ${CMAKE_CURRENT_BINARY_DIR}/mod-filter-state-tsan threads)
        set_tests_properties(mod_filter_state_tsan PROPERTIES LABELS "mods;tsan"
            ENVIRONMENT "TSAN_OPTIONS=halt_on_error=1 exitcode=66")
    endif()

    # mod_spv_alpha_test - whether a compiled material hands its texel's alpha
    # back unchanged and drops no pixel (core/mods/mod_spv_alpha.c), over
    # small sources whose answer is known. The _planted test links a copy of
    # the trace that keeps the first path into a block and forgets the others,
    # and passes when the cases that hang on it come out wrong.
    set(_alpha_src ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_alpha.c)
    set(_alpha_bad ${CMAKE_CURRENT_BINARY_DIR}/mod_spv_alpha_planted.c)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${_alpha_src})
    file(READ ${_alpha_src} _alpha_text)
    string(REPLACE "(uint8_t)(in[v] & f->cur[v])" "in[v]" _alpha_text_bad "${_alpha_text}")
    if(_alpha_text_bad STREQUAL _alpha_text)
        message(FATAL_ERROR "mod_spv_alpha_test: the line that joins two paths is not in ${_alpha_src}")
    endif()
    file(GENERATE OUTPUT ${_alpha_bad} CONTENT "${_alpha_text_bad}")
    foreach(_alpha_case IN ITEMS "mod_spv_alpha_test|${_alpha_src}|" "mod_spv_alpha_planted_test|${_alpha_bad}|--planted")
        string(REPLACE "|" ";" _alpha_case "${_alpha_case}")
        list(GET _alpha_case 0 _alpha_name)
        list(GET _alpha_case 1 _alpha_trace)
        list(GET _alpha_case 2 _alpha_arg)
        add_executable(${_alpha_name}
            mod_spv_alpha_test.c
            ${_alpha_trace}
            ${CMAKE_SOURCE_DIR}/core/mods/mod_glsl.c
            ${CMAKE_SOURCE_DIR}/core/host/sha256.c
            ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
            ${CMAKE_SOURCE_DIR}/core/diag/log.c)
        target_include_directories(${_alpha_name} PRIVATE
            ${CMAKE_SOURCE_DIR}/core/include
            ${CMAKE_SOURCE_DIR}/core/mods
            ${CMAKE_SOURCE_DIR}/third_party)
        target_include_directories(${_alpha_name} SYSTEM PRIVATE
            ${CMAKE_BINARY_DIR}/third_party/glslang/include)
        target_link_libraries(${_alpha_name} PRIVATE
            glslang glslang-default-resource-limits)
        set_target_properties(${_alpha_name} PROPERTIES C_STANDARD 11)
        add_dependencies(${_alpha_name} spyro1_sdk_stage)
        add_test(NAME ${_alpha_name} COMMAND ${_alpha_name} ${_shader_dir}/sdk ${_alpha_arg})
        set_tests_properties(${_alpha_name} PROPERTIES LABELS "mods")
    endforeach()
endif()

# rhi_smoketest --headless - the RHI self-checking cases on a surfaceless
# device (llvmpipe where no GPU is present): a vertex stage reading its
# positions and colours from a retained storage buffer must reproduce the
# expected image exactly on four frames that cover commit, persistence and
# a same-frame rewrite, and a compute pass over a per-present input must
# produce words read back exactly and vertex records a draw of the same
# present reads (core/rhi/smoketest.c). Exit 77 without a device.
# rhi_smoketest_compute_control: the compute case with a perturbed input;
# passes only when every word and present mismatches.
# rhi_smoketest_compute_off: OPENPETE_RHI_COMPUTE=0 makes the device report
# compute unavailable; the compute case must skip with the pipeline create
# refused while the other cases pass.
if(TARGET rhi_smoketest)
    # rhi_smoketest is defined in core/rhi; this target puts it in
    # tests/unit/all, the target that builds every program these tests run.
    add_custom_target(rhi_smoketest_unit ALL)
    add_dependencies(rhi_smoketest_unit rhi_smoketest)
    add_test(NAME rhi_smoketest_headless COMMAND rhi_smoketest --headless)
    set_tests_properties(rhi_smoketest_headless PROPERTIES LABELS "vulkan"
                         SKIP_RETURN_CODE 77 TIMEOUT 120)
    add_test(NAME rhi_smoketest_compute_control COMMAND rhi_smoketest --compute-control)
    set_tests_properties(rhi_smoketest_compute_control PROPERTIES LABELS "vulkan"
                         SKIP_RETURN_CODE 77 TIMEOUT 120)
    add_test(NAME rhi_smoketest_compute_off COMMAND rhi_smoketest --headless)
    set_tests_properties(rhi_smoketest_compute_off PROPERTIES LABELS "vulkan"
                         ENVIRONMENT "OPENPETE_RHI_COMPUTE=0"
                         PASS_REGULAR_EXPRESSION "compute case: SKIP compute unavailable \\(OPENPETE_RHI_COMPUTE=0\\); pipeline create refused"
                         FAIL_REGULAR_EXPRESSION "FAIL"
                         TIMEOUT 120)
endif()

# rhi_memtype_candidates_test - the memory-type preference order behind the
# terrain arenas' allocations (core/rhi/rhi_memtype.c). Compiles that one
# translation unit against the vendored Vulkan headers: the function reads a
# reported memory table and needs no instance, device or loader, so the test
# links nothing.
add_executable(rhi_memtype_candidates_test
    rhi_memtype_candidates_test.c
    ${CMAKE_SOURCE_DIR}/core/rhi/rhi_memtype.c)
target_include_directories(rhi_memtype_candidates_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/rhi
    ${CMAKE_SOURCE_DIR}/third_party/vulkan-headers/include)
set_target_properties(rhi_memtype_candidates_test PROPERTIES C_STANDARD 99)
add_test(NAME rhi_memtype_candidates_test COMMAND rhi_memtype_candidates_test)

# mod_vec_test - the mod surface's two growable tables
# (core/mods/mod_vec.c): the chunked table's growth past one block and the
# element addresses that survive it, the flat table's contiguity after a
# realloc, the order-preserving remove, clear keeping storage, the no-ops
# on a zeroed table, and the exit census line. mod_vec.c reaches nothing
# but malloc and the logger, so log.c is the whole link line.
add_executable(mod_vec_test
    mod_vec_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(mod_vec_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_vec_test PROPERTIES C_STANDARD 99)
add_test(NAME mod_vec_test COMMAND mod_vec_test)
set_tests_properties(mod_vec_test PROPERTIES LABELS "mods")

# mod_material_resolve_test - the material resolver
# (core/mods/mod_material_resolve.c) against stub loader hooks: per case,
# materials for stub mods (enabled-list position, api pin), the extraction,
# bake and draw-time outcome, and the resolve census counters.
# mod_material_resolve_tsan is the epoch case alone, built -fsanitize=thread:
# the two threads that move the draw-time inputs (a second).
set(MOD_MATERIAL_RESOLVE_TARGETS mod_material_resolve_test)
if(NOT WIN32 AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    list(APPEND MOD_MATERIAL_RESOLVE_TARGETS mod_material_resolve_test_tsan)
endif()
foreach(_target ${MOD_MATERIAL_RESOLVE_TARGETS})
    add_executable(${_target}
        mod_material_resolve_test.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_material_resolve.c
        ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(${_target} PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt
        ${CMAKE_SOURCE_DIR}/core/mods)
    target_compile_definitions(${_target} PRIVATE OPENPETE_ENGINE_BUILD)
    target_link_libraries(${_target} PRIVATE Threads::Threads)
    set_target_properties(${_target} PROPERTIES C_STANDARD 11)
endforeach()
add_test(NAME mod_material_resolve_test COMMAND mod_material_resolve_test)
set_tests_properties(mod_material_resolve_test PROPERTIES LABELS "mods")
if(TARGET mod_material_resolve_test_tsan)
    target_compile_options(mod_material_resolve_test_tsan PRIVATE -fsanitize=thread -g -O1)
    target_link_options(mod_material_resolve_test_tsan PRIVATE -fsanitize=thread)
    set_target_properties(mod_material_resolve_test_tsan PROPERTIES INTERPROCEDURAL_OPTIMIZATION OFF)
    add_test(NAME mod_material_resolve_tsan
             COMMAND setarch ${CMAKE_SYSTEM_PROCESSOR} -R $<TARGET_FILE:mod_material_resolve_test_tsan> epoch)
    set_tests_properties(mod_material_resolve_tsan PROPERTIES LABELS "mods;tsan"
        ENVIRONMENT "TSAN_OPTIONS=halt_on_error=1 exitcode=66")
endif()

# mod_copies_test - which of several copies of one mod loads
# (core/mods/mod_copies.c): the version order and the choice.
add_executable(mod_copies_test
    mod_copies_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_copies.c)
target_include_directories(mod_copies_test PRIVATE ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_copies_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_copies_test COMMAND mod_copies_test)
set_tests_properties(mod_copies_test PROPERTIES LABELS "mods")

# mod_games_test - the games a mod names besides the one it runs on
# (core/mods/mod_games.c): list merging and limits, the route of a disc call
# for every role and install state against a fake library lookup, the first
# missing required game, the installed query and the refused-mod rows.
add_executable(mod_games_test
    mod_games_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_games.c)
target_include_directories(mod_games_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_games_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_games_test COMMAND mod_games_test)
set_tests_properties(mod_games_test PROPERTIES LABELS "mods")

# mod_mat_keys_test - the keys of a manifest's [[material]] row
# (core/mods/mod_mat_keys.c): every key the Modding page's table names is in
# the list and none besides, a manifest of known keys reports nothing, each
# unknown key is reported once with its first row and the nearest known key.
add_executable(mod_mat_keys_test
    mod_mat_keys_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_mat_keys.c
    ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
target_include_directories(mod_mat_keys_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_mat_keys_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_mat_keys_test
         COMMAND mod_mat_keys_test ${CMAKE_SOURCE_DIR}/docs/src/modding/shaders.md)
set_tests_properties(mod_mat_keys_test PROPERTIES LABELS "mods")

# mod_filter_test - a mod's texture filters as its manifest declares them
# (core/mods/mod_filter.c): for each rule a manifest that keeps it and one
# that breaks it with the log's line, and the order in which a channel finds
# its filter.
add_executable(mod_filter_test
    mod_filter_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_filter.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_params.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_mat_keys.c
    ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
target_include_directories(mod_filter_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_filter_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_filter_test COMMAND mod_filter_test ${CMAKE_CURRENT_SOURCE_DIR}/data/mod-filter)
set_tests_properties(mod_filter_test PROPERTIES LABELS "mods")

# mod_object_test - a mod's compiled object against its stamp
# (core/mods/mod_object.c): an emptied, cut or missing object is stale, a
# one-line stamp is unproven, and a failed write never leaves an object
# under another build's key. mod_object_probe is the object it cuts.
add_library(mod_object_probe MODULE mod_object_probe.c)
add_executable(mod_object_test
    mod_object_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_object.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(mod_object_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_object_test PROPERTIES C_STANDARD 11)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/mod_object_scratch)
add_test(NAME mod_object_test COMMAND mod_object_test $<TARGET_FILE:mod_object_probe>
                                      ${CMAKE_CURRENT_BINARY_DIR}/mod_object_scratch)
set_tests_properties(mod_object_test PROPERTIES LABELS "mods")

# mod_unpack_test - a zip mod's unpacked tree against its zip
# (core/mods/mod_unpack.c): a whole tree is kept, a file a loss of power left
# is written again alone, edits stay, and the player's files outlive a stop at
# each file call of an update, calls that fail and two starts at once (POSIX:
# wrapped calls).
add_executable(mod_unpack_test
    mod_unpack_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_unpack.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_object.c
    ${CMAKE_SOURCE_DIR}/core/config/paths.c
    ${CMAKE_SOURCE_DIR}/core/host/remove_tree.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/core/host/sha256.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c
    ${CMAKE_SOURCE_DIR}/third_party/miniz/miniz.c)
target_include_directories(mod_unpack_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/mods
    ${CMAKE_SOURCE_DIR}/third_party/miniz)
set_target_properties(mod_unpack_test PROPERTIES C_STANDARD 11)
if(NOT WIN32)
    target_link_options(mod_unpack_test PRIVATE
        -Wl,--wrap=fopen,--wrap=rename,--wrap=mkdir,--wrap=remove,--wrap=rmdir,--wrap=stat,--wrap=fsync)
endif()
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/mod_unpack_scratch)
add_test(NAME mod_unpack_test COMMAND mod_unpack_test ${CMAKE_CURRENT_BINARY_DIR}/mod_unpack_scratch)
set_tests_properties(mod_unpack_test PROPERTIES LABELS "mods" TIMEOUT 600)

# mod_deps_test - the files a mod's sources include (core/mods/mod_deps.c):
# the make rules GCC and clang print, Windows paths included, become the list
# the loader keeps, and the build key moves with the content and the presence of
# each listed file and of every file under src/.
add_executable(mod_deps_test
    mod_deps_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_deps.c
    ${CMAKE_SOURCE_DIR}/core/host/sha256.c)
target_include_directories(mod_deps_test PRIVATE ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_deps_test PROPERTIES C_STANDARD 11)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/mod_deps_scratch)
add_test(NAME mod_deps_test COMMAND mod_deps_test ${CMAKE_CURRENT_BINARY_DIR}/mod_deps_scratch)
set_tests_properties(mod_deps_test PROPERTIES LABELS "mods")

# mod_prepare_store_test - the store of mods' prepare results
# (core/mods/mod_prepare_store.cpp): keys, selection, cleaning, remembered
# failures and the lookup thread; child processes that share a store, hold it
# and are killed; and a writer that ends, or whose call fails, at each file
# call of a run. The wrapped calls include the C++ library's own.
add_executable(mod_prepare_store_test
    mod_prepare_store_test.cpp
    ${CMAKE_SOURCE_DIR}/core/mods/mod_prepare_store.cpp
    ${CMAKE_SOURCE_DIR}/core/mods/mod_prepare.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_deps.c
    ${CMAKE_SOURCE_DIR}/core/config/paths.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/core/host/fs_path.cpp
    ${CMAKE_SOURCE_DIR}/core/host/remove_tree.c
    ${CMAKE_SOURCE_DIR}/core/host/sha256.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(mod_prepare_store_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/mods)
target_link_libraries(mod_prepare_store_test PRIVATE SDL3::SDL3-static)
target_link_options(mod_prepare_store_test PRIVATE -static-libstdc++
    -Wl,--wrap=fopen,--wrap=fwrite,--wrap=fflush,--wrap=fclose,--wrap=remove)
if(WIN32)
    target_link_options(mod_prepare_store_test PRIVATE -Wl,--wrap=_commit)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/openpete_manifest.rc
         "1 24 \"${CMAKE_SOURCE_DIR}/games/common/openpete.manifest\"\n")
    target_sources(mod_prepare_store_test PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/openpete_manifest.rc)
else()
    target_link_options(mod_prepare_store_test PRIVATE -Wl,--wrap=fsync,--wrap=rename,--wrap=mkdir)
endif()
set_target_properties(mod_prepare_store_test PROPERTIES C_STANDARD 11 CXX_STANDARD 20)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/mod_prepare_store_scratch)
add_test(NAME mod_prepare_store_test COMMAND mod_prepare_store_test ${CMAKE_CURRENT_BINARY_DIR}/mod_prepare_store_scratch)
set_tests_properties(mod_prepare_store_test PROPERTIES LABELS "mods" TIMEOUT 300)

# mod_prepare_task_test - a prepare task from its lookup to its outcome
# (core/mods/mod_prepare_task.c) over the real store and lanes: a run, a hit,
# a rebuild, unwritten settings, a cancel in each phase, an abandoned step.
add_executable(mod_prepare_task_test
    mod_prepare_task_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_prepare_task.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_prepare_run.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_prepare_store.cpp
    ${CMAKE_SOURCE_DIR}/core/mods/mod_prepare.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_config.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_config_edits.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_deps.c
    ${CMAKE_SOURCE_DIR}/core/config/paths.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/core/host/fs_path.cpp
    ${CMAKE_SOURCE_DIR}/core/host/remove_tree.c
    ${CMAKE_SOURCE_DIR}/core/host/sha256.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c
    ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
target_include_directories(mod_prepare_task_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/mods)
target_link_libraries(mod_prepare_task_test PRIVATE SDL3::SDL3-static)
target_link_options(mod_prepare_task_test PRIVATE -static-libstdc++)
set_target_properties(mod_prepare_task_test PROPERTIES C_STANDARD 11 CXX_STANDARD 20)
file(MAKE_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}/mod_prepare_task_scratch)
add_test(NAME mod_prepare_task_test COMMAND mod_prepare_task_test ${CMAKE_CURRENT_BINARY_DIR}/mod_prepare_task_scratch)
set_tests_properties(mod_prepare_task_test PROPERTIES LABELS "mods" TIMEOUT 120)

# prepare_table - the compile-time checks that make every mod api entry declare
# whether a prepare step may call it (core/mods/mod_prepare_table.c), broken
# one at a time under each compiler found.
add_test(NAME prepare_table COMMAND ${CMAKE_SOURCE_DIR}/tests/harness/check_prepare_table.sh)
set_tests_properties(prepare_table PROPERTIES LABELS "mods")

# tracer_snapshot_test - the Spyro 1 tracer set copy clamps the guest set
# count to the game's four-entry tables (fake bus, no game link).
add_executable(tracer_snapshot_test
    tracer_snapshot_test.c
    ${CMAKE_SOURCE_DIR}/games/spyro-1/renderer/tracer_snapshot.c)
target_include_directories(tracer_snapshot_test PRIVATE
    ${CMAKE_SOURCE_DIR}/games/spyro-1
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(tracer_snapshot_test PROPERTIES C_STANDARD 11)
add_test(NAME tracer_snapshot_test COMMAND tracer_snapshot_test)

# boot_memfill_test - a crafted EXE header whose memfill range wraps in
# 32 bits is skipped (boot.c + cpu.c with local stubs).
add_executable(boot_memfill_test
    boot_memfill_test.c
    ${CMAKE_SOURCE_DIR}/core/psx/boot.c
    ${CMAKE_SOURCE_DIR}/core/psx/cpu.c
    ${CMAKE_SOURCE_DIR}/core/psx/psx_region.c)
target_include_directories(boot_memfill_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(boot_memfill_test PROPERTIES C_STANDARD 11)
add_test(NAME boot_memfill_test COMMAND boot_memfill_test)

# exe_loader_cap_test - the disc EXE loader refuses a directory size over
# 2 MiB + 2048 before allocating (crafted ISO9660 image, disc_image reader).
add_executable(exe_loader_cap_test
    exe_loader_cap_test.cpp
    ${CMAKE_SOURCE_DIR}/core/psx/exe_loader.cpp
    ${CMAKE_SOURCE_DIR}/core/host/fs_path.cpp
    ${CMAKE_SOURCE_DIR}/core/psx/disc_image.c
    ${CMAKE_SOURCE_DIR}/core/diag/disc_trace.c
    ${CMAKE_SOURCE_DIR}/core/runtime/openpete_time.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
target_include_directories(exe_loader_cap_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
target_link_libraries(exe_loader_cap_test PRIVATE SDL3::SDL3-static)
if(WIN32)
    target_link_libraries(exe_loader_cap_test PRIVATE winmm)
endif()
set_target_properties(exe_loader_cap_test PROPERTIES CXX_STANDARD 20)
add_test(NAME exe_loader_cap_test COMMAND exe_loader_cap_test)

# disc_ingest_resolve_test - the .bin a disc path resolves to, which the
# library's ingest copies and reads the serial from: a cue's FILE line wins
# over another game's .bin beside it or a subdirectory, the first of several
# FILE lines is taken, two unnamed .bin files resolve to nothing, and names
# outside ASCII resolve and open.
add_executable(disc_ingest_resolve_test
    disc_ingest_resolve_test.cpp
    ${CMAKE_SOURCE_DIR}/core/psx/exe_loader.cpp
    ${CMAKE_SOURCE_DIR}/core/host/fs_path.cpp
    ${CMAKE_SOURCE_DIR}/core/psx/disc_image.c
    ${CMAKE_SOURCE_DIR}/core/diag/disc_trace.c
    ${CMAKE_SOURCE_DIR}/core/runtime/openpete_time.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
target_include_directories(disc_ingest_resolve_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
target_link_libraries(disc_ingest_resolve_test PRIVATE SDL3::SDL3-static)
if(WIN32)
    target_link_libraries(disc_ingest_resolve_test PRIVATE winmm)
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/openpete_manifest.rc
         "1 24 \"${CMAKE_SOURCE_DIR}/games/common/openpete.manifest\"\n")
    target_sources(disc_ingest_resolve_test PRIVATE ${CMAKE_CURRENT_BINARY_DIR}/openpete_manifest.rc)
endif()
set_target_properties(disc_ingest_resolve_test PROPERTIES CXX_STANDARD 20)
add_test(NAME disc_ingest_resolve_test COMMAND disc_ingest_resolve_test)

# bugreport_redact_test - the bug-report redactor and redaction pass on a
# made-up identity given by parameter: whole-word user and host names in
# text, the member drops (redaction out of memory, a bk2 or state image that
# does not parse, an identity surviving redaction, an identity in a member's
# name) and the flag on a scanned binary member. The state-image functions
# are stubbed in the test.
add_executable(bugreport_redact_test
    bugreport_redact_test.c
    ${CMAKE_SOURCE_DIR}/core/record/bugreport_redact.c
    ${CMAKE_SOURCE_DIR}/core/record/bugreport_pass.c
    ${CMAKE_SOURCE_DIR}/third_party/miniz/miniz.c)
target_include_directories(bugreport_redact_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/record
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/third_party/miniz)
target_link_libraries(bugreport_redact_test PRIVATE SDL3::SDL3-static)
set_target_properties(bugreport_redact_test PROPERTIES C_STANDARD 11)
add_test(NAME bugreport_redact_test COMMAND bugreport_redact_test)

# disc_cache_short_read_test - a chunk the disc cache loader reads short is
# retried, then served from the file, and never served as stale heap bytes.
# The test TU includes disc_cache.c with fread and malloc replaced.
add_executable(disc_cache_short_read_test
    disc_cache_short_read_test.c
    ${CMAKE_SOURCE_DIR}/core/psx/disc_image.c
    ${CMAKE_SOURCE_DIR}/core/psx/disc_fs_probe.c
    ${CMAKE_SOURCE_DIR}/core/psx/exe_loader.cpp
    ${CMAKE_SOURCE_DIR}/core/host/fs_path.cpp
    ${CMAKE_SOURCE_DIR}/core/diag/disc_trace.c
    ${CMAKE_SOURCE_DIR}/core/runtime/openpete_time.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
target_include_directories(disc_cache_short_read_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include)
target_link_libraries(disc_cache_short_read_test PRIVATE SDL3::SDL3-static)
if(WIN32)
    target_link_libraries(disc_cache_short_read_test PRIVATE winmm)
endif()
set_target_properties(disc_cache_short_read_test PROPERTIES C_STANDARD 11 CXX_STANDARD 20)
add_test(NAME disc_cache_short_read_test COMMAND disc_cache_short_read_test)

# disc_cache_auto_test - --disc-cache auto end to end on a synthetic image:
# a fast file detaches and a cold burst re-attaches it through the watchdog;
# a slow file keeps the cache. The link wraps pread (and pread64) with the
# test's, which injects the latency into a test clock, and op_now with that
# clock, so no decision reads wall time.
if(NOT WIN32)
    add_executable(disc_cache_auto_test
        disc_cache_auto_test.c
        ${CMAKE_SOURCE_DIR}/core/psx/disc_image.c
        ${CMAKE_SOURCE_DIR}/core/psx/disc_cache.c
        ${CMAKE_SOURCE_DIR}/core/psx/disc_fs_probe.c
        ${CMAKE_SOURCE_DIR}/core/psx/exe_loader.cpp
        ${CMAKE_SOURCE_DIR}/core/host/fs_path.cpp
        ${CMAKE_SOURCE_DIR}/core/diag/disc_trace.c
        ${CMAKE_SOURCE_DIR}/core/runtime/openpete_time.c
        ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
    target_include_directories(disc_cache_auto_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt
        ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include)
    target_link_libraries(disc_cache_auto_test PRIVATE SDL3::SDL3-static)
    target_link_options(disc_cache_auto_test PRIVATE -Wl,--wrap=pread,--wrap=pread64,--wrap=op_now)
    set_target_properties(disc_cache_auto_test PROPERTIES C_STANDARD 11 CXX_STANDARD 20)
    add_test(NAME disc_cache_auto_test_fast COMMAND disc_cache_auto_test fast)
    add_test(NAME disc_cache_auto_test_slow COMMAND disc_cache_auto_test slow)
endif()

# disc_fs_probe_test - the --disc-cache auto classifier on injected statfs
# f_type values, Windows drive types and UNC paths, and the probe on the
# host's temporary directory.
add_executable(disc_fs_probe_test
    disc_fs_probe_test.c
    ${CMAKE_SOURCE_DIR}/core/psx/disc_fs_probe.c)
target_include_directories(disc_fs_probe_test PRIVATE ${CMAKE_SOURCE_DIR}/core/include)
set_target_properties(disc_fs_probe_test PROPERTIES C_STANDARD 11)
add_test(NAME disc_fs_probe_test COMMAND disc_fs_probe_test)

# disc_image_test - the disc reader on synthetic raw images written by the
# test: PVD, root and one-subdirectory lookup, ';1' and case folding, the
# 2048-byte refusal, sector and user-data reads, cache hits and misses
# against direct reads, and the booted-disc read_sector the mod API forwards
# to (with the api table's appended slot).
add_executable(disc_image_test
    disc_image_test.c
    ${CMAKE_SOURCE_DIR}/core/psx/disc_image.c
    ${CMAKE_SOURCE_DIR}/core/psx/disc_cache.c
    ${CMAKE_SOURCE_DIR}/core/psx/disc_fs_probe.c
    ${CMAKE_SOURCE_DIR}/core/psx/exe_loader.cpp
    ${CMAKE_SOURCE_DIR}/core/host/fs_path.cpp
    ${CMAKE_SOURCE_DIR}/core/diag/disc_trace.c
    ${CMAKE_SOURCE_DIR}/core/runtime/openpete_time.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
target_include_directories(disc_image_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include)
target_link_libraries(disc_image_test PRIVATE SDL3::SDL3-static)
if(WIN32)
    target_link_libraries(disc_image_test PRIVATE winmm)
endif()
set_target_properties(disc_image_test PROPERTIES C_STANDARD 11 CXX_STANDARD 20)
add_test(NAME disc_image_test COMMAND disc_image_test)

# disc_build_test - disc build classification: synthetic SYSTEM.CNF texts and
# executables into every class and warning (the decomp checkouts' PSX.EXE
# files stand in for the supported executables), the BOOT-line parser, the
# player message and toast texts, and the image reader and the boot check
# on written raw images. OPENPETE_DISC_BUILD_REAL=1 adds the three
# checkouts' discs with the time of each read.
add_executable(disc_build_test
    disc_build_test.c
    ${CMAKE_SOURCE_DIR}/core/psx/disc_build.c
    ${CMAKE_SOURCE_DIR}/core/psx/disc_build_boot.c
    ${CMAKE_SOURCE_DIR}/games/spyro-1/disc_builds.c
    ${CMAKE_SOURCE_DIR}/games/spyro-2/disc_builds.c
    ${CMAKE_SOURCE_DIR}/games/spyro-3/disc_builds.c
    ${CMAKE_SOURCE_DIR}/core/psx/disc_image.c
    ${CMAKE_SOURCE_DIR}/core/psx/disc_cache.c
    ${CMAKE_SOURCE_DIR}/core/psx/disc_fs_probe.c
    ${CMAKE_SOURCE_DIR}/core/psx/exe_loader.cpp
    ${CMAKE_SOURCE_DIR}/core/host/fs_path.cpp
    ${CMAKE_SOURCE_DIR}/core/host/sha256.c
    ${CMAKE_SOURCE_DIR}/core/diag/disc_trace.c
    ${CMAKE_SOURCE_DIR}/core/diag/error_ids.c
    ${CMAKE_SOURCE_DIR}/core/runtime/openpete_time.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
target_include_directories(disc_build_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/host
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include)
target_compile_definitions(disc_build_test PRIVATE
    OPENPETE_SOURCE_DIR="${CMAKE_SOURCE_DIR}")
target_link_libraries(disc_build_test PRIVATE SDL3::SDL3-static)
if(WIN32)
    target_link_libraries(disc_build_test PRIVATE winmm)
endif()
set_target_properties(disc_build_test PROPERTIES C_STANDARD 11 CXX_STANDARD 20)
add_test(NAME disc_build_test COMMAND disc_build_test)

# sfx_smpl_walk_test - the WAV smpl chunk walk ends on a chunk that runs past
# the file and refuses loop points outside int range. The test TU includes
# sfx_pack.c with stubs for PsyCross, the mod registry and paths.
add_executable(sfx_smpl_walk_test
    sfx_smpl_walk_test.c
    ${CMAKE_SOURCE_DIR}/core/host/sfx_ident.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(sfx_smpl_walk_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/host
    ${CMAKE_SOURCE_DIR}/core/mods
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/xxhash)
target_link_libraries(sfx_smpl_walk_test PRIVATE SDL3::SDL3-static)
set_target_properties(sfx_smpl_walk_test PROPERTIES C_STANDARD 11)
add_test(NAME sfx_smpl_walk_test COMMAND sfx_smpl_walk_test)

# music_override_test - the frame of its WAV a music override starts at: the
# first one, one inside the file and one past its end.
add_executable(music_override_test
    music_override_test.c
    ${CMAKE_SOURCE_DIR}/core/host/music_override.c
    ${CMAKE_SOURCE_DIR}/core/host/wav_loader.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
target_include_directories(music_override_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/host)
target_link_libraries(music_override_test PRIVATE SDL3::SDL3-static)
set_target_properties(music_override_test PROPERTIES C_STANDARD 11)
add_test(NAME music_override_test COMMAND music_override_test)

# wav_loader_test - the WAV header walk ends on a chunk size that runs past
# the file: the step alone under a 32-bit and a 64-bit seek, then the loader
# over whole, damaged and cut files.
add_executable(wav_loader_test
    wav_loader_test.c
    ${CMAKE_SOURCE_DIR}/core/host/wav_loader.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(wav_loader_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/host)
target_link_libraries(wav_loader_test PRIVATE SDL3::SDL3-static)
set_target_properties(wav_loader_test PROPERTIES C_STANDARD 11)
add_test(NAME wav_loader_test COMMAND wav_loader_test)

# sfx_pack_game_dir_test - the default sound pack folder is read as its
# <game id>/ subfolder, and its own files on Spyro 1 only: a Spyro 1 pack in
# the shared folder replaces nothing on Spyro 2. The test TU includes
# sfx_pack.c with stubs for PsyCross, the mod registry, paths and the game id.
add_executable(sfx_pack_game_dir_test
    sfx_pack_game_dir_test.c
    ${CMAKE_SOURCE_DIR}/core/host/sfx_ident.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(sfx_pack_game_dir_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/host
    ${CMAKE_SOURCE_DIR}/core/mods
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/xxhash)
target_link_libraries(sfx_pack_game_dir_test PRIVATE SDL3::SDL3-static)
set_target_properties(sfx_pack_game_dir_test PROPERTIES C_STANDARD 11)
add_test(NAME sfx_pack_game_dir_test COMMAND sfx_pack_game_dir_test)

# texture_pack_game_dir_test - the default texture pack folder is read as its
# <game id>/ subfolder, and its own files on Spyro 1 only: a Spyro 3 title
# atlas in the shared folder replaces nothing on Spyro 2. Sprite-form files
# serve by the texels of their box on synthetic uploads, rank in one contest
# with block files, and the dump names them with index.tsv rows. The test TU
# includes texture_pack.c with stubs for PsyCross and its VRAM images, the
# mod registry, paths, the profiler, the decoder and the game id.
add_executable(texture_pack_game_dir_test
    texture_pack_game_dir_test.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(texture_pack_game_dir_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/host
    ${CMAKE_SOURCE_DIR}/core/mods
    ${CMAKE_SOURCE_DIR}/third_party/stb
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/xxhash)
target_link_libraries(texture_pack_game_dir_test PRIVATE SDL3::SDL3-static)
set_target_properties(texture_pack_game_dir_test PROPERTIES C_STANDARD 11)
add_test(NAME texture_pack_game_dir_test COMMAND texture_pack_game_dir_test)

# spual_interp_test - the SPU mixer's 4-point gaussian for stock voices,
# looping sample-override voices across the loop seam, and host clips,
# against the psx-spx formula over the sequence each voice plays. The TU
# includes PsyX_SPUAL.cpp and stubs its other PsyCross dependencies.
add_executable(spual_interp_test spual_interp_test.cpp
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio/PsyX_SPUEnvelope.cpp)
target_include_directories(spual_interp_test PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio)
target_include_directories(spual_interp_test PRIVATE ${OPENAL_INCLUDE_DIR})
target_link_libraries(spual_interp_test PRIVATE SDL3::SDL3-static ${OPENAL_LIBRARY})
target_compile_options(spual_interp_test PRIVATE -Wno-unused-parameter -Wno-maybe-uninitialized)
set_target_properties(spual_interp_test PROPERTIES CXX_STANDARD 20)
add_test(NAME spual_interp_test COMMAND spual_interp_test)

# music_stream_test - the song the host plays for the guest's music stream
# across a rewind's replay, a speculation and a loaded state file.
add_executable(music_stream_test
    music_stream_test.c
    ${CMAKE_SOURCE_DIR}/games/common/psyq/music_stream.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
target_include_directories(music_stream_test PRIVATE
    ${CMAKE_SOURCE_DIR}/games/common/psyq
    ${CMAKE_SOURCE_DIR}/games/common
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(music_stream_test PROPERTIES C_STANDARD 11)
target_link_libraries(music_stream_test PRIVATE SDL3::SDL3-static)
add_test(NAME music_stream_test COMMAND music_stream_test)

# state_stores_test - the id that names a state file to the host stores, from
# its bytes and from the file, and the rows a save and a load reach.
add_executable(state_stores_test
    state_stores_test.c
    ${CMAKE_SOURCE_DIR}/core/record/state_stores.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(state_stores_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/host
    ${CMAKE_SOURCE_DIR}/third_party/xxhash
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
set_target_properties(state_stores_test PROPERTIES C_STANDARD 11)
target_link_libraries(state_stores_test PRIVATE SDL3::SDL3-static)
add_test(NAME state_stores_test COMMAND state_stores_test)

# spual_state_test - the SPU's exported state: a file's values that would index
# outside the SPU's memory are refused by name, the volumes read back from a
# restored state, and override serials that no other process gives. The TU
# includes PsyX_SPUAL.cpp and stubs its other dependencies.
add_executable(spual_state_test spual_state_test.cpp
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio/PsyX_SPUEnvelope.cpp)
target_include_directories(spual_state_test PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio
    ${OPENAL_INCLUDE_DIR})
target_link_libraries(spual_state_test PRIVATE SDL3::SDL3-static ${OPENAL_LIBRARY})
target_compile_options(spual_state_test PRIVATE -Wno-unused-parameter -Wno-maybe-uninitialized)
set_target_properties(spual_state_test PROPERTIES CXX_STANDARD 20)
add_test(NAME spual_state_test COMMAND spual_state_test)

# spual_loop_window_test - the loop window the sample decoder reports, for a
# loop from the first block, from a later one and of one block. The TU includes
# PsyX_SPUAL.cpp and stubs its other dependencies.
add_executable(spual_loop_window_test spual_loop_window_test.cpp
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio/PsyX_SPUEnvelope.cpp)
target_include_directories(spual_loop_window_test PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio
    ${OPENAL_INCLUDE_DIR})
target_link_libraries(spual_loop_window_test PRIVATE SDL3::SDL3-static ${OPENAL_LIBRARY})
target_compile_options(spual_loop_window_test PRIVATE -Wno-unused-parameter -Wno-maybe-uninitialized)
set_target_properties(spual_loop_window_test PROPERTIES CXX_STANDARD 20)
add_test(NAME spual_loop_window_test COMMAND spual_loop_window_test)

# spual_keyon_test - the SPU's key-on timeline against values measured on
# consoles: the service on a two-sample grid, the first envelope step four
# samples later, the three header reads, and key-off, restart and loop beside
# them. The TU includes PsyX_SPUAL.cpp and stubs its other dependencies.
add_executable(spual_keyon_test spual_keyon_test.cpp
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio/PsyX_SPUEnvelope.cpp)
target_include_directories(spual_keyon_test PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio
    ${OPENAL_INCLUDE_DIR})
target_link_libraries(spual_keyon_test PRIVATE SDL3::SDL3-static ${OPENAL_LIBRARY})
target_compile_options(spual_keyon_test PRIVATE -Wno-unused-parameter -Wno-maybe-uninitialized)
set_target_properties(spual_keyon_test PROPERTIES CXX_STANDARD 20)
add_test(NAME spual_keyon_test COMMAND spual_keyon_test)

# spual_device_test - which output device the SPU opens: none when OpenAL
# lists only its null device or nothing, and no context on a null device the
# default open yields. The TU includes PsyX_SPUAL.cpp and stubs its other
# dependencies.
add_executable(spual_device_test spual_device_test.cpp
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio/PsyX_SPUEnvelope.cpp)
target_include_directories(spual_device_test PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio
    ${OPENAL_INCLUDE_DIR})
target_link_libraries(spual_device_test PRIVATE SDL3::SDL3-static ${OPENAL_LIBRARY})
target_compile_options(spual_device_test PRIVATE -Wno-unused-parameter -Wno-maybe-uninitialized)
set_target_properties(spual_device_test PROPERTIES CXX_STANDARD 20)
add_test(NAME spual_device_test COMMAND spual_device_test)

# spual_voice_start_test - how an SPU voice starts: the grid key-ons are
# serviced on, the wait, the header reads, the silent samples, the head's
# start position, key-offs and overrides beside a key-on, saved states, the
# host's grid phase, and random writes against a model derived from the write
# times. The TU includes PsyX_SPUAL.cpp and stubs its other PsyCross
# dependencies.
add_executable(spual_voice_start_test spual_voice_start_test.cpp
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio/PsyX_SPUEnvelope.cpp)
target_include_directories(spual_voice_start_test PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio)
target_include_directories(spual_voice_start_test PRIVATE ${OPENAL_INCLUDE_DIR})
target_link_libraries(spual_voice_start_test PRIVATE SDL3::SDL3-static ${OPENAL_LIBRARY})
target_compile_options(spual_voice_start_test PRIVATE -Wno-unused-parameter -Wno-maybe-uninitialized)
set_target_properties(spual_voice_start_test PROPERTIES CXX_STANDARD 20)
add_test(NAME spual_voice_start_test COMMAND spual_voice_start_test)

# spu_envelope_test - the SPU level generators of PsyX_SPUEnvelope.cpp (a
# voice's ADSR envelope, its ENVX, and the volume-register sweeps) against
# the reference's measured levels, every 44.1 kHz boundary of every case of
# tests/unit/data/spu-envelope/reference.env, with no case exempt. spu_envelope_test_wrong builds the test with every
# attack tick off by one, which must report an attack case as mismatching.
foreach(_spu_env_variant test test_wrong)
    add_executable(spu_envelope_${_spu_env_variant} spu_envelope_test.cpp
        ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio/PsyX_SPUEnvelope.cpp)
    target_include_directories(spu_envelope_${_spu_env_variant} PRIVATE
        ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio)
    set_target_properties(spu_envelope_${_spu_env_variant} PROPERTIES CXX_STANDARD 20)
    add_test(NAME spu_envelope_${_spu_env_variant} COMMAND spu_envelope_${_spu_env_variant}
             ${CMAKE_CURRENT_SOURCE_DIR}/data/spu-envelope/reference.env)
endforeach()
target_compile_definitions(spu_envelope_test_wrong PRIVATE SPU_ENV_TEST_WRONG=1)
set_tests_properties(spu_envelope_test_wrong PROPERTIES
    PASS_REGULAR_EXPRESSION "attack_lin_s0b_st0 mismatches")

# xa_image_end_test - the XA decoder's image reads stay inside the disc
# image while the drive head runs past its last sector, and it reads up to
# that sector. The TU includes PsyX_XA.cpp with the image reader and the CD
# input stubbed.
add_executable(xa_image_end_test xa_image_end_test.cpp)
target_include_directories(xa_image_end_test PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio)
target_link_libraries(xa_image_end_test PRIVATE SDL3::SDL3-static)
set_target_properties(xa_image_end_test PROPERTIES CXX_STANDARD 20)
add_test(NAME xa_image_end_test COMMAND xa_image_end_test)

# xa_speculation_test - a rolled-back speculation leaves the music where it
# was, at a track's start and over gaps in its channel. The TU includes
# PsyX_XA.cpp with the image reader stubbed and a CD input of the SPU's
# semantics.
add_executable(xa_speculation_test xa_speculation_test.cpp)
target_include_directories(xa_speculation_test PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio)
target_link_libraries(xa_speculation_test PRIVATE SDL3::SDL3-static)
set_target_properties(xa_speculation_test PROPERTIES CXX_STANDARD 20)
add_test(NAME xa_speculation_test COMMAND xa_speculation_test)

# sfx_name_parse_test - sound pack file names classify as hash, symbolic or
# ignored, with case-insensitive ".wav" and "-flat". sfx_ident.c compiles
# with PsyCross's include/psx on the path, as in openpete_core.
add_executable(sfx_name_parse_test
    sfx_name_parse_test.c
    ${CMAKE_SOURCE_DIR}/core/host/sfx_ident.c)
target_include_directories(sfx_name_parse_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/host
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx
    ${CMAKE_SOURCE_DIR}/third_party/xxhash)
set_target_properties(sfx_name_parse_test PROPERTIES C_STANDARD 11)
add_test(NAME sfx_name_parse_test COMMAND sfx_name_parse_test)

# nr_filter_plan_test - nr_filter_plan.c alone: the texel filter of each kind
# of surface that a filter or a harness table stands for.
add_executable(nr_filter_plan_test nr_filter_plan_test.c
    ${CMAKE_SOURCE_DIR}/core/renderer/nr/nr_filter_plan.c)
target_include_directories(nr_filter_plan_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/renderer/nr
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/rhi)
set_target_properties(nr_filter_plan_test PROPERTIES C_STANDARD 11)
add_test(NAME nr_filter_plan_test COMMAND nr_filter_plan_test)

# nr_window_state_test - nr_window_state.c alone, over a stand-in for the window:
# what is asked of a minimized window holds once it is restored.
add_executable(nr_window_state_test nr_window_state_test.c
    ${CMAKE_SOURCE_DIR}/core/renderer/nr/nr_window_state.c)
target_include_directories(nr_window_state_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/renderer/nr
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/third_party/SDL/include)
set_target_properties(nr_window_state_test PROPERTIES C_STANDARD 11)
add_test(NAME nr_window_state_test COMMAND nr_window_state_test)

# nr_filter_form_test - nr_filter_form.c alone: when the presents of a material
# and a mod's filter begin to count.
add_executable(nr_filter_form_test nr_filter_form_test.c
    ${CMAKE_SOURCE_DIR}/core/renderer/nr/nr_filter_form.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c)
target_include_directories(nr_filter_form_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/renderer/nr
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/rhi)
set_target_properties(nr_filter_form_test PROPERTIES C_STANDARD 11)
add_test(NAME nr_filter_form_test COMMAND nr_filter_form_test)

# rhi_pipe_forms_test - rhi_pipe_forms.c alone: which built object each form
# of a pipeline names, and which forms need a build.
add_executable(rhi_pipe_forms_test rhi_pipe_forms_test.c
    ${CMAKE_SOURCE_DIR}/core/rhi/rhi_pipe_forms.c)
target_include_directories(rhi_pipe_forms_test PRIVATE ${CMAKE_SOURCE_DIR}/core/rhi)
set_target_properties(rhi_pipe_forms_test PROPERTIES C_STANDARD 11)
add_test(NAME rhi_pipe_forms_test COMMAND rhi_pipe_forms_test)

# rhi_compile_stress - variant-explicit compile jobs run on worker threads
# while the mod registry's per-tick writers, enable toggles and hot reloads
# run on a guest thread and the display owner makes jobs, edits the
# environment, installs results and retires pipelines (contract in the
# source). Compiles the mod registry with local stubs for the loader, the
# GLSL front end and the renderer, and links the RHI. Needs a Vulkan device:
# exit 77 (no device) is a skip. The verdict on lock contention counts
# rather than times: the link wraps SDL's read-write lock calls
# (RHI_STRESS_LINK) so the harness sees which threads take the registry
# lock, and it routes volk's vkCreateGraphicsPipelines through a census of
# pipelines created holding that lock.
set(RHI_STRESS_SOURCES
    rhi_compile_stress.c
    filter_mark_stub.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_shader.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_files.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_shader_stamp.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_shader_ihash.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_twin.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_form.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_stages.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_material_resolve.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_cdata.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_reflect.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_alpha.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_mat_link.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/host/sha256.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
set(RHI_STRESS_INCLUDES
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/mods
    ${CMAKE_SOURCE_DIR}/core/host
    ${CMAKE_SOURCE_DIR}/core/rhi
    ${CMAKE_SOURCE_DIR}/third_party/vulkan-headers/include
    ${CMAKE_SOURCE_DIR}/third_party/volk)
set(RHI_STRESS_LINK
    -Wl,--wrap=SDL_LockRWLockForReading
    -Wl,--wrap=SDL_LockRWLockForWriting
    -Wl,--wrap=SDL_UnlockRWLock)
add_executable(rhi_compile_stress ${RHI_STRESS_SOURCES})
target_include_directories(rhi_compile_stress PRIVATE ${RHI_STRESS_INCLUDES})
target_compile_definitions(rhi_compile_stress PRIVATE OPENPETE_NO_GLSLANG VK_NO_PROTOTYPES)
target_link_options(rhi_compile_stress PRIVATE ${RHI_STRESS_LINK})
target_link_libraries(rhi_compile_stress PRIVATE openpete_rhi SDL3::SDL3-static ${CMAKE_DL_LIBS})
# INTERPROCEDURAL_OPTIMIZATION OFF: under LTO the plugin drops the __wrap_
# definitions and the SDL definitions the __real_ names reach, since no IR
# object names either (tests/sched/CMakeLists.txt). As regular objects,
# mod_shader.c's calls reach the wraps and the wraps reach SDL's IR.
set_target_properties(rhi_compile_stress PROPERTIES C_STANDARD 11 INTERPROCEDURAL_OPTIMIZATION OFF)
add_test(NAME rhi_compile_stress COMMAND rhi_compile_stress 4 3)
set_tests_properties(rhi_compile_stress PROPERTIES SKIP_RETURN_CODE 77 LABELS "vulkan")
# The compile pool's step-down at the first tick, on host tasks: one worker
# per logical core before it, at most half of them running after it.
add_test(NAME rhi_compile_pool_boot COMMAND rhi_compile_stress 0 0 - boot)
set_tests_properties(rhi_compile_pool_boot PROPERTIES SKIP_RETURN_CODE 77 LABELS "vulkan")

# texel_corner_test - no pixel on a tile's edge reads the texel past the tile:
# the corners' step of the ground (psx_texel_inset.glsl) and of the packed faces
# (nr_uv_corners.h) through op_texel, on tiles of every size and turn, with six
# planted faults (contract in the source). Exit 77 without a Vulkan 1.3 device.
find_program(GLSLANG_VALIDATOR glslangValidator REQUIRED)
set(_corner_spv)
foreach(_stage vert frag)
    set(_spv ${CMAKE_CURRENT_BINARY_DIR}/texel_corner.${_stage}.spv)
    add_custom_command(OUTPUT ${_spv}
        COMMAND ${GLSLANG_VALIDATOR} -V -I${CMAKE_SOURCE_DIR}/core/rhi/shaders
                ${CMAKE_CURRENT_SOURCE_DIR}/texel_corner.${_stage} -o ${_spv}
        DEPENDS texel_corner.${_stage}
                ${CMAKE_SOURCE_DIR}/core/rhi/shaders/psx_texel.glsl
                ${CMAKE_SOURCE_DIR}/core/rhi/shaders/psx_texel_inset.glsl
        VERBATIM)
    list(APPEND _corner_spv ${_spv})
endforeach()
add_custom_target(texel_corner_shaders DEPENDS ${_corner_spv})
add_executable(texel_corner_test texel_corner_test.c)
add_dependencies(texel_corner_test texel_corner_shaders)
target_include_directories(texel_corner_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/renderer/nr
    ${CMAKE_SOURCE_DIR}/third_party/vulkan-headers/include
    ${CMAKE_SOURCE_DIR}/third_party/volk)
target_compile_definitions(texel_corner_test PRIVATE VK_NO_PROTOTYPES)
target_link_libraries(texel_corner_test PRIVATE openpete_rhi SDL3::SDL3-static ${CMAKE_DL_LIBS})
set_target_properties(texel_corner_test PROPERTIES C_STANDARD 11)
add_test(NAME texel_corner_test COMMAND texel_corner_test ${_corner_spv})
set_tests_properties(texel_corner_test PROPERTIES SKIP_RETURN_CODE 77 LABELS "unit;vulkan")

# rhi_filter_const_test - the filter constant of a filtered twin carries its
# pipeline's blend class, over every blend mode and texel filter, in the job's
# key and in the copy it compiles from, and a mod's stage is handed the ids of
# its contract alone. Compiles rhi_vulkan.c in for its static functions; no
# Vulkan device.
get_property(OPENPETE_RHI_SOURCES GLOBAL PROPERTY OPENPETE_RHI_SOURCES)
set(RHI_FILTER_CONST_SOURCES ${OPENPETE_RHI_SOURCES})
list(FILTER RHI_FILTER_CONST_SOURCES EXCLUDE REGEX "rhi_vulkan\\.c$")
# rhi_rebuild_test - a change of texture filters over pipelines that draw with a
# module for each filter: what is shown when, and with which object. The driver
# is a table of functions of the test, and the pool's worker is the test.
foreach(_t rhi_filter_const_test rhi_rebuild_test nr_filter_twins_test)
    add_executable(${_t} ${_t}.c ${RHI_FILTER_CONST_SOURCES}
        ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(${_t} PRIVATE ${RHI_STRESS_INCLUDES})
    target_compile_definitions(${_t} PRIVATE VK_NO_PROTOTYPES)
    target_link_libraries(${_t} PRIVATE SDL3::SDL3-static ${CMAKE_DL_LIBS})
    add_dependencies(${_t} openpete_rhi)
    set_target_properties(${_t} PROPERTIES C_STANDARD 11)
    add_test(NAME ${_t} COMMAND ${_t} ${CMAKE_CURRENT_BINARY_DIR}/${_t}.mark)
endforeach()
# nr_filter_twins_test - a material drawn with a mod's filter over the same
# driver, from the renderer's word on it to the mark file: when the line of the
# two goes.
target_sources(nr_filter_twins_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/renderer/nr/nr_filter_form.c
    ${CMAKE_SOURCE_DIR}/core/renderer/nr/nr_filter_plan.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_builtin.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_filter_mark.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_twin.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_cdata.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_spv_reflect.c
    ${CMAKE_SOURCE_DIR}/core/config/paths.c
    ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
    ${CMAKE_SOURCE_DIR}/core/host/sha256.c)
target_include_directories(nr_filter_twins_test PRIVATE ${CMAKE_SOURCE_DIR}/core/renderer/nr)

# The same harness with the RHI compiled in under ThreadSanitizer. Built on
# request only (cmake --build --preset linux-release --target
# rhi_compile_stress_tsan); run under `setarch "$(uname -m)" -R` where the
# kernel's mmap randomization exceeds the sanitizer's layout.
if(NOT WIN32 AND CMAKE_C_COMPILER_ID MATCHES "GNU|Clang")
    get_property(OPENPETE_RHI_SOURCES GLOBAL PROPERTY OPENPETE_RHI_SOURCES)
    add_executable(rhi_compile_stress_tsan EXCLUDE_FROM_ALL
        ${RHI_STRESS_SOURCES} ${OPENPETE_RHI_SOURCES})
    target_include_directories(rhi_compile_stress_tsan PRIVATE ${RHI_STRESS_INCLUDES})
    target_compile_definitions(rhi_compile_stress_tsan PRIVATE OPENPETE_NO_GLSLANG VK_NO_PROTOTYPES)
    target_compile_options(rhi_compile_stress_tsan PRIVATE -fsanitize=thread -g -O1)
    target_link_options(rhi_compile_stress_tsan PRIVATE -fsanitize=thread ${RHI_STRESS_LINK})
    target_link_libraries(rhi_compile_stress_tsan PRIVATE SDL3::SDL3-static ${CMAKE_DL_LIBS})
    set_target_properties(rhi_compile_stress_tsan PROPERTIES C_STANDARD 11 INTERPROCEDURAL_OPTIMIZATION OFF)
    # openpete_rhi's build generates the embedded-shader source.
    add_dependencies(rhi_compile_stress_tsan openpete_rhi)
endif()

# write_census_test - the write census range table: a spec of twelve ranges
# logs a row for a store into each range past the eighth, and a malformed
# range refuses the whole spec. Compiles write_census.c with stubs for the
# overlay table; the CPU is a struct with counting store hooks. SDL3 is
# linked for the headers openpete_fiber.h (openpete_frame) includes.
add_executable(write_census_test
    write_census_test.c
    ${CMAKE_SOURCE_DIR}/games/common/write_census.c)
target_include_directories(write_census_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/games/common)
set_target_properties(write_census_test PROPERTIES C_STANDARD 11)
target_link_libraries(write_census_test PRIVATE SDL3::SDL3-static)
add_test(NAME write_census_ranges COMMAND write_census_test ranges
    ${CMAKE_CURRENT_BINARY_DIR}/write_census_ranges.csv)
add_test(NAME write_census_refuse COMMAND write_census_test refuse
    ${CMAKE_CURRENT_BINARY_DIR}/write_census_refuse.csv)

# update_check_test - the launcher update check's pure functions: tag parse
# and compare, the build gate (tester and describe versions hidden), the due
# test, the update-check.toml record and the chip's state machine. POSIX only:
# the record round trip uses mkstemp.
if(NOT WIN32)
    add_executable(update_check_test
        update_check_test.c
        ${CMAKE_SOURCE_DIR}/core/launcher/update_check.c
        ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(update_check_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    set_target_properties(update_check_test PROPERTIES C_STANDARD 99)
    add_test(NAME update_check_test COMMAND update_check_test)
endif()

# http_get_test - the Linux HTTP client over the host's libcurl against a
# loopback server it forks: tag, HTML, 404, timeout, body over the cap,
# abort, missing libcurl, and the URL admission rules; and, against a
# stand-in libcurl, the option spellings it picks at 7.22, 7.81 and 7.85. Skips (77) without a
# host libcurl.
if(CMAKE_SYSTEM_NAME STREQUAL "Linux")
    add_executable(http_get_test
        http_get_test.c
        ${CMAKE_SOURCE_DIR}/core/host/http_get.c)
    target_include_directories(http_get_test PRIVATE ${CMAKE_SOURCE_DIR}/core/include)
    target_link_libraries(http_get_test PRIVATE ${CMAKE_DL_LIBS})
    set_target_properties(http_get_test PROPERTIES C_STANDARD 11)
    # The stand-in libcurl the version cases load through the soname list.
    add_library(fake_curl SHARED fake_curl.c)
    set_target_properties(fake_curl PROPERTIES C_STANDARD 11)
    add_dependencies(http_get_test fake_curl)
    target_compile_definitions(http_get_test PRIVATE FAKE_CURL_PATH="$<TARGET_FILE:fake_curl>")
    add_test(NAME http_get_test COMMAND http_get_test)
    set_tests_properties(http_get_test PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 60)
endif()

# launcher_fit_test - header-only. The launcher window's design size scaled
# by a display content scale and fitted to a display's full and usable
# bounds, as on Windows, at four scales on three taskbar displays.
add_executable(launcher_fit_test launcher_fit_test.c)
target_include_directories(launcher_fit_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include)
if(NOT WIN32)
    target_link_libraries(launcher_fit_test PRIVATE m)
endif()
set_target_properties(launcher_fit_test PROPERTIES C_STANDARD 99)
add_test(NAME launcher_fit_test COMMAND launcher_fit_test)

# launcher_page_lines_test - the game page's lines below its boxes: their text
# for 0 to 3 games in the library, and their fit at the supported windows,
# measured with the real body font in an imgui context with no backend.
if(TARGET openpete_imgui)
    add_executable(launcher_page_lines_test
        launcher_page_lines_test.cpp
        ${CMAKE_SOURCE_DIR}/core/launcher/launcher_font.cpp
        ${CMAKE_SOURCE_DIR}/core/config/game_registry.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c)
    target_include_directories(launcher_page_lines_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/launcher
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt)
    target_link_libraries(launcher_page_lines_test PRIVATE openpete_imgui)
    set_target_properties(launcher_page_lines_test PROPERTIES CXX_STANDARD 20 C_STANDARD 11)
    add_test(NAME launcher_page_lines_test COMMAND launcher_page_lines_test)
endif()

# launcher_relaunch_env_test - the environment the return to the launcher
# hands its relaunched image: computed from the entry snapshot over lists,
# then two sessions through the real config layer's full stage, and on POSIX
# read back by an execve'd shell.
if(TARGET SDL3::SDL3-static)
    add_executable(launcher_relaunch_env_test
        launcher_relaunch_env_test.cpp
        ${CMAKE_SOURCE_DIR}/core/config/config.c
        ${CMAKE_SOURCE_DIR}/core/config/config_schema.c
        ${CMAKE_SOURCE_DIR}/core/input/keymap.c
        ${CMAKE_SOURCE_DIR}/core/diag/log.c
        ${CMAKE_SOURCE_DIR}/core/config/paths.c
        ${CMAKE_SOURCE_DIR}/core/host/atomic_file.c
        ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
        ${CMAKE_SOURCE_DIR}/third_party/tomlc99/toml.c)
    target_include_directories(launcher_relaunch_env_test PRIVATE
        ${CMAKE_SOURCE_DIR}/core/launcher
        ${CMAKE_SOURCE_DIR}/core/include)
    target_link_libraries(launcher_relaunch_env_test PRIVATE SDL3::SDL3-static)
    set_target_properties(launcher_relaunch_env_test PROPERTIES CXX_STANDARD 20 C_STANDARD 11)
    add_test(NAME launcher_relaunch_env_test COMMAND launcher_relaunch_env_test)
endif()

# These compile sources that carry role asserts and binds, whose definitions
# live in the role runtime.
foreach(t boot_memfill_test line_quad_test mod_arena_test mod_chain_test mod_material_link_test
          mod_material_resolve_test mod_material_resolve_test_tsan mod_vec_test psx_span_test rhi_compile_stress
          rhi_compile_stress_tsan sfx_smpl_walk_test text_moby_id_test
          write_census_test)
    if(TARGET ${t})
        target_sources(${t} PRIVATE ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c)
    endif()
endforeach()

# audio_feed_sim - the audio device feed on its synthetic device, driven by
# a synthetic producer through a producer-speed span (the fourth field of
# OPENPETE_AUDIO_FEED_SIM); reports the queued latency after the span and
# the splice step of every drop. The TU includes PsyX_SPUFeed.cpp; the
# OpenAL calls link but never run. tests/harness/check_audio_feed_latency.sh
# runs its rows.
add_executable(audio_feed_sim audio_feed_sim.cpp)
target_include_directories(audio_feed_sim PRIVATE
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src
    ${CMAKE_SOURCE_DIR}/third_party/PsyCross/src/audio)
target_include_directories(audio_feed_sim PRIVATE ${OPENAL_INCLUDE_DIR})
target_link_libraries(audio_feed_sim PRIVATE SDL3::SDL3-static ${OPENAL_LIBRARY})
set_target_properties(audio_feed_sim PROPERTIES CXX_STANDARD 20)

# The interleaving scheduler and its harnesses (tests/sched), which carry
# their own `unit` label.
add_subdirectory(${CMAKE_SOURCE_DIR}/tests/sched ${CMAKE_BINARY_DIR}/tests/sched)

# mod_modset_test - the modset tags (core/mods/mod_modset.c): the set form
# byte-identical to the order-free tag cards carry, the ordered form and
# its order hash (entry order, deferred entry, hot reload, late links), and
# the savestate verdict matrix (ordered equal, reordered, other set,
# set-form file). The module is
# pure string code, so it links alone.
add_executable(mod_modset_test
    mod_modset_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_modset.c)
target_include_directories(mod_modset_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_modset_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_modset_test COMMAND mod_modset_test)
set_tests_properties(mod_modset_test PROPERTIES LABELS "mods")

# scene_front_test - nr_front.c alone: which of two overlapping scene triangles stands
# nearer, inside, across, around, through and beside one another.
add_executable(scene_front_test scene_front_test.c
    ${CMAKE_SOURCE_DIR}/core/renderer/nr/nr_front.c)
target_include_directories(scene_front_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/renderer/nr
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
if(NOT WIN32)
    target_link_libraries(scene_front_test PRIVATE m)
endif()
set_target_properties(scene_front_test PROPERTIES C_STANDARD 11)
add_test(NAME scene_front_test COMMAND scene_front_test)

# shadow_ground_test - shadow_ground.c without the renderer. Which see-through faces
# carry a player's shadow: ice, a shore, a ledge, a roof, a film and a wall.
add_executable(shadow_ground_test shadow_ground_test.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/shadow_ground.c
    ${CMAKE_SOURCE_DIR}/core/runtime/thread_roles.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(shadow_ground_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/games/common
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
target_link_libraries(shadow_ground_test PRIVATE SDL3::SDL3-static)
if(NOT WIN32)
    target_link_libraries(shadow_ground_test PRIVATE m)
endif()
set_target_properties(shadow_ground_test PROPERTIES C_STANDARD 11)
add_test(NAME shadow_ground_test COMMAND shadow_ground_test)

# Every OPENPETE_* read in core/ and games/ calls op_envrow_get, so every
# executable defined above compiles the variable store
# (core/host/env_rows.c) under its own flags, sanitizer builds included,
# unless it lists the file already.
set_source_files_properties(${CMAKE_SOURCE_DIR}/core/host/env_rows.c PROPERTIES
    INCLUDE_DIRECTORIES ${CMAKE_SOURCE_DIR}/core/include)
get_property(OPENPETE_UNIT_TARGETS DIRECTORY PROPERTY BUILDSYSTEM_TARGETS)
foreach(unit_target IN LISTS OPENPETE_UNIT_TARGETS)
    get_target_property(unit_type ${unit_target} TYPE)
    if(NOT unit_type STREQUAL "EXECUTABLE")
        continue()
    endif()
    get_target_property(unit_sources ${unit_target} SOURCES)
    list(FILTER unit_sources INCLUDE REGEX "core/host/env_rows\\.c$")
    if(NOT unit_sources)
        target_sources(${unit_target} PRIVATE ${CMAKE_SOURCE_DIR}/core/host/env_rows.c)
    endif()
endforeach()

# ground_join_test - ground_join.c alone: the rule that joins two ground tiles
# under a texel filter, the turn between their frames, and the tile past a corner.
add_executable(ground_join_test ground_join_test.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/ground_join.c)
target_include_directories(ground_join_test PRIVATE ${CMAKE_SOURCE_DIR}/games/common)
if(NOT WIN32)
    target_link_libraries(ground_join_test PRIVATE m)
endif()
set_target_properties(ground_join_test PROPERTIES C_STANDARD 11)
add_test(NAME ground_join_test COMMAND ground_join_test)

# ground_judge_test - ground_judge.c and ground_join.c alone: the slices a
# scene's tiles are joined in, records that change, and the groups left over.
add_executable(ground_judge_test ground_judge_test.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/ground_judge.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/ground_join.c)
target_include_directories(ground_judge_test PRIVATE ${CMAKE_SOURCE_DIR}/games/common)
if(NOT WIN32)
    target_link_libraries(ground_judge_test PRIVATE m)
endif()
set_target_properties(ground_judge_test PROPERTIES C_STANDARD 11)
add_test(NAME ground_judge_test COMMAND ground_judge_test)

# ground_pub_test - ground_pub.c into nbr_copy.c: a neighbour table handed over
# in parts and refused between, and the buffer the next one is written into.
add_executable(ground_pub_test ground_pub_test.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/ground_pub.c
    ${CMAKE_SOURCE_DIR}/core/renderer/nr/nbr_copy.c)
target_include_directories(ground_pub_test PRIVATE
    ${CMAKE_SOURCE_DIR}/games/common
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/renderer
    ${CMAKE_SOURCE_DIR}/core/rhi)
set_target_properties(ground_pub_test PROPERTIES C_STANDARD 11)
add_test(NAME ground_pub_test COMMAND ground_pub_test)

# ground_texels_test - ground_texels.c and ground_src.c alone: the texels along a
# record's edges, and the ones the taps past a tile's edges read, against places
# worked out by hand.
add_executable(ground_texels_test ground_texels_test.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/ground_texels.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/ground_src.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/ground_join.c)
target_include_directories(ground_texels_test PRIVATE
    ${CMAKE_SOURCE_DIR}/games/common
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
if(NOT WIN32)
    target_link_libraries(ground_texels_test PRIVATE m)
endif()
set_target_properties(ground_texels_test PROPERTIES C_STANDARD 11)
add_test(NAME ground_texels_test COMMAND ground_texels_test)

# shadow_outline_test - compiles shadow_outline.c and shadow_pose.c alone. The
# player shadow's smooth outline against the ring it is read off, turned and wound
# either way, its curve between neighbouring radii, its motion between two ticks
# and a turn past the byte's wrap.
add_executable(shadow_outline_test shadow_outline_test.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/shadow_outline.c
    ${CMAKE_SOURCE_DIR}/games/common/renderer/shadow_pose.c)
target_include_directories(shadow_outline_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/games/common
    ${CMAKE_SOURCE_DIR}/core/include/psxrt)
if(NOT WIN32)
    target_link_libraries(shadow_outline_test PRIVATE m)
endif()
set_target_properties(shadow_outline_test PROPERTIES C_STANDARD 11)
add_test(NAME shadow_outline_test COMMAND shadow_outline_test)

# mod_files_test - where a mod's files are looked for (core/mods/mod_files.c):
# its folder before the files its prepare step made, for a path, for the asset
# directories and for the notice of an overridden file.
add_executable(mod_files_test
    mod_files_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_files.c)
target_include_directories(mod_files_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_files_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_files_test COMMAND mod_files_test)
set_tests_properties(mod_files_test PROPERTIES LABELS unit)

# mod_roots_test - the asset roots of mods (core/mods/mod_services.c): the order
# of a mod's set, the file found among its roots, a mod switched off, and a set
# that replaces a retired one while earlier paths stay readable.
add_executable(mod_roots_test
    mod_roots_test.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_services.c
    ${CMAKE_SOURCE_DIR}/core/mods/mod_vec.c
    ${CMAKE_SOURCE_DIR}/core/host/env_rows.c
    ${CMAKE_SOURCE_DIR}/core/diag/log.c)
target_include_directories(mod_roots_test PRIVATE
    ${CMAKE_SOURCE_DIR}/core/include
    ${CMAKE_SOURCE_DIR}/core/include/psxrt
    ${CMAKE_SOURCE_DIR}/core/mods)
set_target_properties(mod_roots_test PROPERTIES C_STANDARD 11)
add_test(NAME mod_roots_test COMMAND mod_roots_test)
set_tests_properties(mod_roots_test PROPERTIES LABELS unit)
