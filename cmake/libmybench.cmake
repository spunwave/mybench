# libmybench, the open device library (MPL-2.0, public submodule libmybench/): the device model with
# its facets and the plugin loader. Required: the app reaches every device through it and has no
# driver code of its own. The drivers are plugins loaded at run time (bench::lmb::Context): lmb-ppk2
# from here, lmb-mybench-ni from cmake/mybench-ni.cmake. Provides libmybench::core,
# libmybench::builtin and libmybench::ppk2 (the .ppk2 capture file format; its family is not
# registered by the app, the plugin is used).
#
#   git submodule update --init libmybench
#
# A build runs in place: the plugins it builds go to <build>/plugins (MYBENCH_BUILD_PLUGIN_DIR),
# which the app and the tests search first; an installed app finds them next to its executable
# (packaging/CMakeLists.txt).
if(NOT EXISTS "${PROJECT_SOURCE_DIR}/libmybench/CMakeLists.txt")
    message(FATAL_ERROR "libmybench/ is empty: git submodule update --init libmybench")
endif()
set(LIBMYBENCH_BUILD_TESTS OFF CACHE BOOL "" FORCE)
set(LIBMYBENCH_BUILD_TOOLS OFF CACHE BOOL "" FORCE)
set(LIBMYBENCH_PLUGINS ON CACHE BOOL "" FORCE)
add_subdirectory(libmybench EXCLUDE_FROM_ALL)
message(STATUS "libmybench: ${PROJECT_SOURCE_DIR}/libmybench")

set(MYBENCH_BUILD_PLUGIN_DIR "${CMAKE_BINARY_DIR}/plugins")
set(MYBENCH_BUILT_PLUGINS "")   # plugin targets built here, for the build tree and the install
if(TARGET libmybench_ppk2_plugin)
    set_target_properties(libmybench_ppk2_plugin PROPERTIES
        LIBRARY_OUTPUT_DIRECTORY "$<1:${MYBENCH_BUILD_PLUGIN_DIR}>"
        RUNTIME_OUTPUT_DIRECTORY "$<1:${MYBENCH_BUILD_PLUGIN_DIR}>")
    list(APPEND MYBENCH_BUILT_PLUGINS libmybench_ppk2_plugin)
endif()

# Called once every plugin target is known: builds them with `all`.
function(mybench_plugins_target)
    add_custom_target(mybench_plugins ALL)
    if(MYBENCH_BUILT_PLUGINS)
        add_dependencies(mybench_plugins ${MYBENCH_BUILT_PLUGINS})
    endif()
endfunction()
