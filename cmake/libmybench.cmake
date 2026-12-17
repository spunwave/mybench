# libmybench, the open device library (MPL-2.0, public submodule libmybench/): the device model with
# its facets and the plugin loader. Required: the app reaches every device through it and has no
# driver code of its own. The drivers are plugins loaded at run time (bench::lmb::Context): lmb-ppk2
# from mybench-ppk2 (MPL-2.0, public submodule mybench-ppk2/), lmb-mybench-ni from
# cmake/mybench-ni.cmake. Provides libmybench::core, libmybench::builtin and mybench_ppk2::ppk2
# (the .ppk2 capture file format; its family is not registered by the app, the plugin is used).
#
#   git submodule update --init libmybench mybench-ppk2
#
# A build runs in place: the plugins it builds go to <build>/plugins (MYBENCH_BUILD_PLUGIN_DIR),
# which the app and the tests search first; an installed app finds them next to its executable
# (packaging/CMakeLists.txt).
foreach(_lmb_sub libmybench mybench-ppk2)
    if(NOT EXISTS "${PROJECT_SOURCE_DIR}/${_lmb_sub}/CMakeLists.txt")
        message(FATAL_ERROR "${_lmb_sub}/ is empty: git submodule update --init ${_lmb_sub}")
    endif()
endforeach()
set(LIBMYBENCH_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LIBMYBENCH_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(LIBMYBENCH_PLUGINS ON CACHE BOOL "" FORCE)
add_subdirectory(libmybench EXCLUDE_FROM_ALL)
message(STATUS "libmybench: ${PROJECT_SOURCE_DIR}/libmybench")
set(PPK2_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(PPK2_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(PPK2_PLUGIN ON CACHE BOOL "" FORCE)
add_subdirectory(mybench-ppk2 EXCLUDE_FROM_ALL)   # after libmybench: it uses libmybench::core
message(STATUS "mybench-ppk2: ${PROJECT_SOURCE_DIR}/mybench-ppk2")

set(MYBENCH_BUILD_PLUGIN_DIR "${CMAKE_BINARY_DIR}/plugins")
set(MYBENCH_BUILT_PLUGINS "")   # plugin targets built here, for the build tree and the install
if(TARGET mybench_ppk2_plugin)
    set_target_properties(mybench_ppk2_plugin PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "$<1:${MYBENCH_BUILD_PLUGIN_DIR}>"
        RUNTIME_OUTPUT_DIRECTORY "$<1:${MYBENCH_BUILD_PLUGIN_DIR}>")
    list(APPEND MYBENCH_BUILT_PLUGINS mybench_ppk2_plugin)
endif()

# Called once every plugin target is known: builds them with `all`.
function(mybench_plugins_target)
    add_custom_target(mybench_plugins ALL)
    if(MYBENCH_BUILT_PLUGINS)
        add_dependencies(mybench_plugins ${MYBENCH_BUILT_PLUGINS})
    endif()
endfunction()
