# The components mybench-full is made of, pinned in release/components.toml (the release manifest):
# the app reads the versions and commits of the plugins there, so a build, the CI and the release
# use the same ones.
#
#   mybench_component(<component> <key> <variable>)
#     e.g. mybench_component(mybench-ppk2 commit _commit) -> the value of `commit` in [mybench-ppk2]
#
# The manifest is a small subset of TOML: [section] headers and key = "string" lines, # comments.
set(MYBENCH_COMPONENTS_FILE "${PROJECT_SOURCE_DIR}/release/components.toml" CACHE FILEPATH
    "Release manifest with the plugin versions this build uses")
if(NOT EXISTS "${MYBENCH_COMPONENTS_FILE}")
    message(FATAL_ERROR "No release manifest at ${MYBENCH_COMPONENTS_FILE} (MYBENCH_COMPONENTS_FILE)")
endif()
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${MYBENCH_COMPONENTS_FILE}")

function(mybench_component component key variable)
    file(STRINGS "${MYBENCH_COMPONENTS_FILE}" _lines)
    set(_section "")
    foreach(_line IN LISTS _lines)
        if(_line MATCHES "^[ \t]*\\[([A-Za-z0-9_-]+)\\]")
            set(_section "${CMAKE_MATCH_1}")
        elseif(_section STREQUAL component AND _line MATCHES "^[ \t]*${key}[ \t]*=[ \t]*\"([^\"]*)\"")
            set(${variable} "${CMAKE_MATCH_1}" PARENT_SCOPE)
            return()
        endif()
    endforeach()
    message(FATAL_ERROR "${MYBENCH_COMPONENTS_FILE}: no ${key} in [${component}]")
endfunction()
