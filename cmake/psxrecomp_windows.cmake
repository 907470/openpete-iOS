# The link of the Windows PSXRecomp.exe, included after the recompiler's own
# project() (CMAKE_PROJECT_PSXRecomp_INCLUDE, _openpete_psxrecomp_target_build).
#
# The first-boot codegen stamp hashes the executable whole
# (games/common/recomp_build.cpp), so its bytes must depend on its source and
# toolchain alone: a changed byte makes every player's games recompile.
#   --no-insert-timestamp  a PE header otherwise holds the link time
#   -s                     no debug sections, which nothing reads
#   psxrecomp.rc           a version resource, whose absence antivirus
#                          heuristics count against a file. Its version is the
#                          tool's own and never the release's.
# The options live here and not in the recompiler's CMakeLists.txt because
# they change no emitted C, and that file is part of the source identity every
# generated tree is stamped with (scripts/fences/recomp_stamp.py).
enable_language(RC)
add_link_options(-s -Wl,--no-insert-timestamp)
set(_psxrecomp_rc ${CMAKE_CURRENT_LIST_DIR}/psxrecomp.rc)
cmake_language(EVAL CODE
    "cmake_language(DEFER CALL target_sources PSXRecomp PRIVATE [[${_psxrecomp_rc}]])")
