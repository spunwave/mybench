# Content tests over every built instrument registered the way the app does (app/instruments.cpp.in):
# help pages and their links, the lab presets, the exports. Run: ctest --test-dir <build> -R content_
if(NOT MYBENCH_BUILT_INSTRUMENTS)
    return()
endif()

set(MYBENCH_REGISTER_DECLS "")
set(MYBENCH_REGISTER_CALLS "")
foreach(id IN LISTS MYBENCH_BUILT_INSTRUMENTS)
    string(SUBSTRING ${id} 0 1 initial)
    string(TOUPPER ${initial} initial)
    string(SUBSTRING ${id} 1 -1 rest)
    string(APPEND MYBENCH_REGISTER_DECLS "void register${initial}${rest}(mybench::InstrumentRegistry& registry);\n")
    string(APPEND MYBENCH_REGISTER_CALLS "    mybench::instruments::register${initial}${rest}(registry);\n")
endforeach()
configure_file(${PROJECT_SOURCE_DIR}/app/instruments.cpp.in ${CMAKE_CURRENT_BINARY_DIR}/content_instruments.cpp @ONLY)

# mybench_content_test(<name> <source>): ctest case content_<name>.
function(mybench_content_test name source)
    add_executable(tst_content_${name} ${source} ${CMAKE_CURRENT_BINARY_DIR}/content_instruments.cpp)
    foreach(id IN LISTS MYBENCH_BUILT_INSTRUMENTS)
        target_link_libraries(tst_content_${name} PRIVATE mybench_instrument_${id} mybench_instrument_${id}plugin)
    endforeach()
    target_link_libraries(tst_content_${name} PRIVATE mybench_ui mybench_offscreen Qt6::Test Qt6::Quick Qt6::QuickControls2
                                                      ${ARGN})
    target_compile_definitions(tst_content_${name} PRIVATE MYBENCH_QML_DIR="${CMAKE_BINARY_DIR}/qml"
                                                           MYBENCH_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    if(MSVC)
        target_compile_options(tst_content_${name} PRIVATE /W4)
    else()
        target_compile_options(tst_content_${name} PRIVATE -Wall -Wextra)
    endif()
    target_link_options(tst_content_${name} PRIVATE $<$<CXX_COMPILER_ID:AppleClang>:LINKER:-no_warn_duplicate_libraries>)
    add_test(NAME content_${name} COMMAND tst_content_${name})
    set_tests_properties(content_${name} PROPERTIES TIMEOUT 600
        ENVIRONMENT "MYBENCH_NO_USB=1;QT_QPA_PLATFORM=offscreen")
endfunction()

mybench_content_test(help tst_help.cpp)
mybench_content_test(presets tst_presets.cpp)
mybench_content_test(exports tst_exports.cpp)
