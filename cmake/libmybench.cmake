# libmybench, the open device library (MPL-2.0, public submodule libmybench/): the device model with
# its facets and the plugin loader. Required: the app reaches every device through it and has no
# driver code of its own. The drivers are plugins loaded at run time (bench::lmb::Context), from
# their own repositories: cmake/plugins.cmake puts them in <build>/plugins.
#
#   git submodule update --init libmybench
#
# Provides libmybench::core, libmybench::builtin and mybench_ppk2::ppk2: the .ppk2 capture file
# format (the Power Profiler opens and saves .ppk2 files), a static library built from mybench-ppk2
# at the commit pinned in release/components.toml, file format only (no plugin, no serial port; the
# devices are the plugin's). FetchContent clones it at configure time; to use a local checkout
# instead: -DFETCHCONTENT_SOURCE_DIR_MYBENCH_PPK2=<mybench-ppk2 folder>.
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/libmybench/CMakeLists.txt")
    message(FATAL_ERROR "libmybench/ is empty: git submodule update --init libmybench")
endif()
set(LIBMYBENCH_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LIBMYBENCH_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(LIBMYBENCH_PLUGINS ON CACHE BOOL "" FORCE)
add_subdirectory(libmybench EXCLUDE_FROM_ALL)
message(STATUS "libmybench: ${PROJECT_SOURCE_DIR}/libmybench")

include(FetchContent)
mybench_component(mybench-ppk2 repository _ppk2_repository)
mybench_component(mybench-ppk2 commit _ppk2_commit)
mybench_component(mybench-ppk2 version _ppk2_version)
set(PPK2_PLUGIN OFF CACHE BOOL "" FORCE)
set(PPK2_SERIAL OFF CACHE BOOL "" FORCE)
set(PPK2_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PPK2_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
FetchContent_Declare(mybench_ppk2
    GIT_REPOSITORY "${_ppk2_repository}"
    GIT_TAG "${_ppk2_commit}"
    GIT_PROGRESS OFF)
FetchContent_MakeAvailable(mybench_ppk2)   # after libmybench: it uses libmybench::core
if(NOT TARGET mybench_ppk2::ppk2)
    message(FATAL_ERROR "mybench-ppk2 in ${mybench_ppk2_SOURCE_DIR} has no mybench_ppk2::ppk2 target")
endif()
message(STATUS "mybench-ppk2 ${_ppk2_version} (.ppk2 files): ${mybench_ppk2_SOURCE_DIR}")
