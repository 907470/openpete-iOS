# tests/sched/input - the host-input interleaving harness: the real
# host_input.c, included whole by harness.c and compiled with
# -fsanitize=thread, over numbered devices (stubs.c) under the scheduler of
# ../lib. Release objects are not touched.
cmake_language(DEFER CALL openpete_label_directory_tests unit)
find_package(Python3 REQUIRED COMPONENTS Interpreter)

set(HI_DIR ${CMAKE_CURRENT_SOURCE_DIR})
set(HI_GEN ${CMAKE_CURRENT_BINARY_DIR}/gen)
set(HI_SRC ${CMAKE_SOURCE_DIR}/core/input/host_input.c)

# One harness binary: a copy of host_input.c and the scheduler runtime it links.
# GCC's sanitizer does not model atomic_thread_fence and says so (-Wtsan): the
# fences order relaxed atomics, which no race report concerns.
function(host_input_sched name src runtime)
    add_executable(${name} ${HI_DIR}/harness.c ${HI_DIR}/stubs.c
        ${CMAKE_SOURCE_DIR}/core/input/host_pad_slots.c)
    target_include_directories(${name} PRIVATE ${HI_DIR}
        ${CMAKE_SOURCE_DIR}/core/include
        ${CMAKE_SOURCE_DIR}/core/include/psxrt
        ${CMAKE_SOURCE_DIR}/core/host
        ${CMAKE_SOURCE_DIR}/core/input
        ${CMAKE_SOURCE_DIR}/third_party
        ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include
        ${CMAKE_SOURCE_DIR}/third_party/PsyCross/include/psx)
    target_compile_definitions(${name} PRIVATE HI_SOURCE="${src}" OPENPETE_ENGINE_BUILD
        OPENPETE_HAS_PSYCROSS=1 HI_SOURCE_DIR="${CMAKE_SOURCE_DIR}" HI_BINARY_DIR="${CMAKE_BINARY_DIR}")
    target_compile_options(${name} PRIVATE -fsanitize=thread -O2 -g -Wall -Wextra
        $<$<C_COMPILER_ID:GNU>:-Wno-tsan>)
    set_target_properties(${name} PROPERTIES C_STANDARD 11 C_EXTENSIONS ON)
    target_link_libraries(${name} PRIVATE ${runtime} m)
endfunction()

host_input_sched(host_input_sched ${HI_SRC} openpete_sched)
add_test(NAME host_input_sched COMMAND host_input_sched)

# Negative controls: host_input.c with one fault each, applied at build time.
# The scheduler must find the first group, the race detector the second.
set(HI_MUTANTS sdl_no_index_recheck sdl_unchecked_copy seq_no_odd_count seq_no_recheck)
set(HI_MUTANTS_TSAN)
if(OPENPETE_SCHED_HAVE_TSAN)
    set(HI_MUTANTS_TSAN seq_plain_words sample_plain_counter)
endif()
foreach(m IN LISTS HI_MUTANTS HI_MUTANTS_TSAN)
    file(MAKE_DIRECTORY ${HI_GEN}/${m})
    set(mout ${HI_GEN}/${m}/host_input.c)
    set(apply ${CMAKE_SOURCE_DIR}/tests/sched/present/apply_mutant.py)
    add_custom_command(
        OUTPUT ${mout}
        COMMAND ${Python3_EXECUTABLE} ${apply} ${m} ${HI_SRC} ${HI_DIR}/mutants/${m}.patch ${mout}
        DEPENDS ${apply} ${HI_DIR}/mutants/${m}.patch ${HI_SRC}
        COMMENT "host_input_sched: mutant ${m}"
        VERBATIM)
    add_custom_target(host_input_mutant_${m} DEPENDS ${mout})
    add_dependencies(openpete_generated_headers host_input_mutant_${m})
endforeach()
foreach(m IN LISTS HI_MUTANTS)
    host_input_sched(host_input_sched_${m} ${HI_GEN}/${m}/host_input.c openpete_sched)
    add_dependencies(host_input_sched_${m} host_input_mutant_${m})
    add_test(NAME host_input_sched_${m} COMMAND host_input_sched_${m} --control)
endforeach()

# The race-detector build. The sanitizer's shadow layout needs the kernel's
# address-space randomisation off for the process (setarch -R).
if(OPENPETE_SCHED_HAVE_TSAN)
    host_input_sched(host_input_tsan ${HI_SRC} openpete_sched_noise)
    add_test(NAME host_input_tsan
             COMMAND setarch ${CMAKE_SYSTEM_PROCESSOR} -R $<TARGET_FILE:host_input_tsan>)
    foreach(m IN LISTS HI_MUTANTS_TSAN)
        host_input_sched(host_input_tsan_${m} ${HI_GEN}/${m}/host_input.c openpete_sched_noise)
        add_dependencies(host_input_tsan_${m} host_input_mutant_${m})
        add_test(NAME host_input_tsan_${m}
                 COMMAND setarch ${CMAKE_SYSTEM_PROCESSOR} -R $<TARGET_FILE:host_input_tsan_${m}> --control)
    endforeach()
endif()
