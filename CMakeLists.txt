cmake_minimum_required(VERSION 3.21)
project(MYBENCH VERSION 0.1.0 LANGUAGES C CXX)

# The name people see (window title, About, menus, macOS bundle, desktop entry, installers, MCP
# replies): the brand is lowercase. MYBENCH_APP_NAME stays the internal identity: QSettings
# organization/application name (settings file and data folders), the app id below, the MCP
# socket, so renaming the display name never moves anyone's settings.
set(MYBENCH_DISPLAY_NAME "mybench" CACHE STRING "Application display name")
set(MYBENCH_APP_NAME "MYBENCH" CACHE STRING "Internal application name (settings location, ids); not shown")
# Reverse-DNS id: macOS bundle identifier, Linux desktop-file / AppStream id (packaging/).
set(MYBENCH_APP_ID "com.spunwave.mybench" CACHE STRING "Application id (reverse DNS)")

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)
# Sources are UTF-8 (Ω, µ, —, ± in literals): MSVC otherwise reads them in the ANSI code page.
add_compile_options("$<$<C_COMPILER_ID:MSVC>:/utf-8>" "$<$<CXX_COMPILER_ID:MSVC>:/utf-8>")

find_package(Qt6 6.9 REQUIRED COMPONENTS Core Gui Qml Quick QuickControls2 Svg Test QuickTest)
qt_standard_project_setup(REQUIRES 6.9)   # AUTOMOC, AUTORCC, QML module defaults
# Optional (DMM continuity tone); found here so the app target, which links it through the DMM
# module, sees Qt6::Multimedia at finalization and deployment.
find_package(Qt6 QUIET COMPONENTS Multimedia)

enable_testing()

# Devices: the app is a shell over libmybench (cmake/libmybench.cmake, required). Every device comes
# from a plugin loaded at run time, from its own repository: lmb-ppk2 (mybench-ppk2) and
# lmb-mybench-ni, the closed myDAQ driver. A build takes their released binaries at the versions
# pinned in release/components.toml (cmake/plugins.cmake); their simulators are what the tests use.
include(cmake/components.cmake)
include(cmake/libmybench.cmake)
include(cmake/plugins.cmake)

# add_test() is wrapped (before the add_subdirectory calls):
# - Tests that need a simulator are disabled when its plugin is not in <build>/plugins (an offline
#   build, -DMYBENCH_PLUGINS=...; ctest lists them as "Not Run (Disabled)"): the myDAQ simulator
#   (lmb-mybench-ni, MYBENCH_HAVE_MYDAQ) for MYBENCH_MYDAQ_TESTS, the PPK2 simulator (lmb-ppk2,
#   MYBENCH_HAVE_PPK2) for MYBENCH_PPK2_TESTS (regular expressions over test names).
# - CI diagnostics: -DMYBENCH_TEST_LOG_DIR=<dir> makes every QtTest/QuickTest executable (tst_*) also
#   write its plain-text log to <dir>/<test name>.txt (-o file,txt next to -o -,txt). The Windows CI
#   runner shows no test output otherwise.
set(MYBENCH_TEST_LOG_DIR "" CACHE PATH "Directory receiving one QtTest log per tst_* test (CI diagnostics)")
if(MYBENCH_TEST_LOG_DIR)
    file(MAKE_DIRECTORY "${MYBENCH_TEST_LOG_DIR}")
endif()
set(MYBENCH_MYDAQ_TESTS
    "framework(_hooks|_shellrows|_multidevice|_devicecalibration)?" "controls_qml" "shell_qml"
    "aeq" "bode.*" "ctr" "ctr_qml" "dio_diocontroller" "dio_qml" "dmm_dmmcontroller" "dmm_qml" "dsa" "dsa_qml"
    "gen_genengine" "gen_gencontroller" "gen_qml" "log" "log_qml" "log_freeflow" "scope" "scope_qml"
    "devicemanager" "simcounter" "simdevice" "exclusivity" "unplug" "soak_.*" "layout_sweep_.*"
    "content_presets" "content_exports" "scopehal_bridge.*" "mcp"
)
set(MYBENCH_PPK2_TESTS "lmb" "power_powercontroller" "power_qml" "power_qml_clean_.*"
    "framework_multidevice" "unplug" "soak_.*" "content_exports")
function(add_test)
    set(_args ${ARGV})
    list(LENGTH _args _n)
    if(MYBENCH_TEST_LOG_DIR AND _n GREATER 3 AND ARGV0 STREQUAL "NAME" AND ARGV2 STREQUAL "COMMAND"
       AND ARGV3 MATCHES "^tst_")
        list(INSERT _args 4 -o "-,txt" -o "${MYBENCH_TEST_LOG_DIR}/${ARGV1}.txt,txt")
    endif()
    _add_test(${_args})
    if(ARGV0 STREQUAL "NAME")
        set(_needs "")
        if(NOT MYBENCH_HAVE_MYDAQ)
            list(APPEND _needs ${MYBENCH_MYDAQ_TESTS})
        endif()
        if(NOT MYBENCH_HAVE_PPK2)
            list(APPEND _needs ${MYBENCH_PPK2_TESTS})
        endif()
        foreach(_pattern IN LISTS _needs)
            if(ARGV1 MATCHES "^(${_pattern})$")
                set_tests_properties(${ARGV1} PROPERTIES DISABLED TRUE)
                set_property(GLOBAL APPEND PROPERTY MYBENCH_SKIPPED_TESTS ${ARGV1})
                break()
            endif()
        endforeach()
    endif()
endfunction()
add_subdirectory(core)
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/ui/CMakeLists.txt)
    add_subdirectory(ui)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/instruments/CMakeLists.txt)
    add_subdirectory(instruments)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/app/CMakeLists.txt)
    add_subdirectory(app)
endif()
if(EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/CMakeLists.txt)
    add_subdirectory(tests)
endif()
# Layout lint of the instrument panes (tests/ui_layout).
if(TARGET mybench_ui AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/ui_layout/CMakeLists.txt)
    add_subdirectory(tests/ui_layout)
endif()
# Content tests: help pages, lab presets, exports (tests/content).
if(TARGET mybench_ui AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/tests/content/CMakeLists.txt)
    add_subdirectory(tests/content)
endif()
# Other tools using the myDAQ: the ngscopeclient bridge (docs/integrations.md).
option(MYBENCH_INTEGRATIONS "Build the ngscopeclient bridge" ON)
if(MYBENCH_INTEGRATIONS AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/integrations/CMakeLists.txt)
    add_subdirectory(integrations)
endif()

# Test executables are console applications on Windows (Qt's qt_add_executable makes GUI-subsystem
# ones), so QTest output reaches ctest and the CI log.
# The QML and layout tests measure text: they use the reference font in tests/fonts on every
# platform, so their size checks do not depend on the fonts installed on each machine.
if(TARGET Qt6::Gui)
    add_library(mybench_test_font OBJECT tests/fonts/referencefont.cpp)
    target_link_libraries(mybench_test_font PUBLIC Qt6::Gui)
    target_compile_definitions(mybench_test_font PRIVATE MYBENCH_TEST_FONT_DIR="${CMAKE_CURRENT_SOURCE_DIR}/tests/fonts")
endif()
function(mybench_console_tests dir)
    get_property(_targets DIRECTORY ${dir} PROPERTY BUILDSYSTEM_TARGETS)
    foreach(_t IN LISTS _targets)
        get_target_property(_type ${_t} TYPE)
        if(_type STREQUAL "EXECUTABLE" AND (_t MATCHES "^tst_" OR _t STREQUAL "mybench-offscreen-test"))
            set_target_properties(${_t} PROPERTIES WIN32_EXECUTABLE FALSE)
        endif()
        if(_type STREQUAL "EXECUTABLE" AND TARGET mybench_test_font
           AND _t MATCHES "^tst_(.+_qml|shell|layout_sweep)$")
            target_link_libraries(${_t} PRIVATE mybench_test_font)
        endif()
    endforeach()
    get_property(_subdirs DIRECTORY ${dir} PROPERTY SUBDIRECTORIES)
    foreach(_d IN LISTS _subdirs)
        mybench_console_tests(${_d})
    endforeach()
endfunction()
mybench_console_tests(${CMAKE_CURRENT_SOURCE_DIR})
get_property(_skipped GLOBAL PROPERTY MYBENCH_SKIPPED_TESTS)
if(_skipped)
    list(LENGTH _skipped _count)
    message(STATUS "${_count} tests that need a simulator whose plugin is missing are disabled")
endif()

# App icon, install rules, Qt runtime deployment and installers (CPack): see docs/BUILDING.md.
option(MYBENCH_PACKAGING "App icon, install rules and CPack packaging" ON)
if(MYBENCH_PACKAGING AND TARGET mybench AND EXISTS ${CMAKE_CURRENT_SOURCE_DIR}/packaging/CMakeLists.txt)
    add_subdirectory(packaging)
endif()
