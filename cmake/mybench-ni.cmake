# mybench-ni, the closed NI myDAQ driver (not part of this repository, under
# its own binary licence: LICENSE-EXCEPTION.md), is a libmybench plugin: the app does not link it and
# knows the myDAQ only through libmybench's facets. It also holds the simulated myDAQ, so without it
# there is no myDAQ at all; the rest of the app (the PPK2, the instruments' UI) still builds and runs.
#
# A source build builds the plugin lmb-mybench-ni from MYBENCH_NI_SOURCE_DIR (default: the
# mybench-ni/ submodule, skipped by clones: git submodule update --init --checkout mybench-ni) into
# <build>/plugins, so the app and its tests find it. Releases ship the prebuilt plugin instead
# (packaging/release/build-components.sh, -DMYBENCH_LMB_PLUGINS). It needs libusb-1.0.
#
# MYBENCH_HAVE_MYDAQ tells the rest of the build whether the plugin is built here (the tests that
# need a myDAQ). MYBENCH_NI_REQUIRED (default: the MYBENCH_NI_REQUIRED environment variable, which
# the CI action sets when it fetched the driver) makes a missing driver an error, unless
# MYBENCH_WITH_MYDAQ is OFF on purpose (a release ships the prebuilt plugin: MYBENCH_LMB_PLUGINS).
option(MYBENCH_WITH_MYDAQ "Build the mybench-ni plugin (the myDAQ, real and simulated) when its sources are there" ON)
set(MYBENCH_NI_SOURCE_DIR "${PROJECT_SOURCE_DIR}/mybench-ni" CACHE PATH
    "mybench-ni sources (default: the mybench-ni/ submodule)")
if("$ENV{MYBENCH_NI_REQUIRED}")
    set(_mybench_ni_required_default ON)
else()
    set(_mybench_ni_required_default OFF)
endif()
option(MYBENCH_NI_REQUIRED "Fail if the mybench-ni plugin cannot be built" ${_mybench_ni_required_default})

set(MYBENCH_HAVE_MYDAQ OFF)
set(_mybench_ni_why "")
if(NOT MYBENCH_WITH_MYDAQ)
    set(_mybench_ni_why "MYBENCH_WITH_MYDAQ is OFF")
elseif(NOT EXISTS "${MYBENCH_NI_SOURCE_DIR}/CMakeLists.txt")
    set(_mybench_ni_why "no sources in ${MYBENCH_NI_SOURCE_DIR} (with access to its sources: "
                        "git submodule update --init --checkout mybench-ni)")
else()
    # libusb-1.0, which the driver links: pkg-config, else the header and library directly
    # (Windows: vcpkg or the libusb binary release, through CMAKE_PREFIX_PATH / LIBUSB_ROOT).
    if(NOT TARGET PkgConfig::LIBUSB)
        find_package(PkgConfig QUIET)
        if(PkgConfig_FOUND)
            pkg_check_modules(LIBUSB IMPORTED_TARGET libusb-1.0)
        endif()
        if(NOT LIBUSB_FOUND)
            find_path(LIBUSB_INCLUDE_DIR libusb.h PATH_SUFFIXES libusb-1.0 include/libusb-1.0 include)
            find_library(LIBUSB_LIBRARY NAMES usb-1.0 libusb-1.0 PATH_SUFFIXES lib VS2022/MS64/dll MS64/dll)
            if(LIBUSB_INCLUDE_DIR AND LIBUSB_LIBRARY)
                add_library(PkgConfig::LIBUSB INTERFACE IMPORTED)
                set_target_properties(PkgConfig::LIBUSB PROPERTIES
                    INTERFACE_INCLUDE_DIRECTORIES "${LIBUSB_INCLUDE_DIR}"
                    INTERFACE_LINK_LIBRARIES "${LIBUSB_LIBRARY}")
                message(STATUS "libusb-1.0: ${LIBUSB_LIBRARY}")
            endif()
        endif()
    endif()
    if(NOT TARGET PkgConfig::LIBUSB)
        set(_mybench_ni_why "libusb-1.0 not found")
    else()
        set(MYBENCH_NI_PLUGIN ON CACHE BOOL "" FORCE)
        set(MYBENCH_NI_SHARED OFF CACHE BOOL "" FORCE)
        set(MYBENCH_NI_BUILD_TESTS OFF CACHE BOOL "" FORCE)
        set(MYBENCH_NI_BUILD_CLI OFF CACHE BOOL "" FORCE)
        set(MYBENCH_NI_INSTALL OFF CACHE BOOL "" FORCE)
        add_subdirectory("${MYBENCH_NI_SOURCE_DIR}" "${CMAKE_BINARY_DIR}/mybench-ni" EXCLUDE_FROM_ALL)
        if(NOT TARGET mybench_ni_plugin)
            message(FATAL_ERROR "mybench-ni in ${MYBENCH_NI_SOURCE_DIR} is older than the libmybench plugin "
                                "lmb-mybench-ni: update it (git submodule update --checkout mybench-ni)")
        endif()
        set_target_properties(mybench_ni_plugin PROPERTIES
            LIBRARY_OUTPUT_DIRECTORY "$<1:${MYBENCH_BUILD_PLUGIN_DIR}>"
            RUNTIME_OUTPUT_DIRECTORY "$<1:${MYBENCH_BUILD_PLUGIN_DIR}>")
        list(APPEND MYBENCH_BUILT_PLUGINS mybench_ni_plugin)
        # Windows: libusb-1.0.dll next to the plugin in the build tree. libmybench loads plugins with
        # the DLL-folder search (LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR | DEFAULT_DIRS), which never reads
        # PATH, so the tests and the app run from the build tree need it there. The installed app has
        # it next to mybench.exe (packaging/CMakeLists.txt, the same lookup).
        if(WIN32)
            set(_libusb_hints "")
            foreach(dir IN LISTS LIBUSB_LIBRARY_DIRS LIBUSB_LIBDIR)
                list(APPEND _libusb_hints "${dir}" "${dir}/../bin")
            endforeach()
            if(LIBUSB_LIBRARY)
                get_filename_component(_libusb_dir "${LIBUSB_LIBRARY}" DIRECTORY)
                list(APPEND _libusb_hints "${_libusb_dir}" "${_libusb_dir}/../bin")
            endif()
            if(LIBUSB_PREFIX)
                list(APPEND _libusb_hints "${LIBUSB_PREFIX}/bin")
            endif()
            find_file(MYBENCH_LIBUSB_DLL libusb-1.0.dll HINTS ${_libusb_hints} PATH_SUFFIXES bin)
            if(MYBENCH_LIBUSB_DLL)
                add_custom_target(mybench_ni_plugin_libusb ALL
                    COMMAND ${CMAKE_COMMAND} -E copy_if_different "${MYBENCH_LIBUSB_DLL}" "${MYBENCH_BUILD_PLUGIN_DIR}/"
                    COMMENT "libusb-1.0.dll next to lmb-mybench-ni in ${MYBENCH_BUILD_PLUGIN_DIR}")
                add_dependencies(mybench_ni_plugin_libusb mybench_ni_plugin)
            else()
                message(WARNING "libusb-1.0.dll not found: lmb-mybench-ni will not load from the build tree "
                                "(set MYBENCH_LIBUSB_DLL)")
            endif()
        endif()
        set(MYBENCH_HAVE_MYDAQ ON)
        set(MYBENCH_NI_LICENSE_FILE "${MYBENCH_NI_SOURCE_DIR}/LICENSE.md")
        message(STATUS "mybench-ni: plugin from ${MYBENCH_NI_SOURCE_DIR}")
    endif()
endif()
if(NOT MYBENCH_HAVE_MYDAQ AND MYBENCH_WITH_MYDAQ)
    if(MYBENCH_NI_REQUIRED)
        message(FATAL_ERROR "mybench-ni (the closed myDAQ driver) cannot be built: ${_mybench_ni_why}")
    endif()
    message(WARNING "mybench-ni (the closed myDAQ driver) is not built: ${_mybench_ni_why}. "
                    "The app has no myDAQ, real or simulated, unless it finds lmb-mybench-ni at run time.")
endif()
