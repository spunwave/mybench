# Data Logger tests: file writer, naming, autoranging (pure) and the controller recording
# against the simulator. Run: ctest --test-dir <build> -R log --output-on-failure
add_executable(tst_log tst_log.cpp)
target_link_libraries(tst_log PRIVATE mybench_instrument_log Qt6::Test)
target_include_directories(tst_log PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
if(MSVC)
    target_compile_options(tst_log PRIVATE /W4)
else()
    target_compile_options(tst_log PRIVATE -Wall -Wextra)
endif()
add_test(NAME log COMMAND tst_log)
set_tests_properties(log PROPERTIES TIMEOUT 120 ENVIRONMENT "MYBENCH_NO_USB=1;QT_QPA_PLATFORM=offscreen")

# The panel QML in an offscreen window: layout at several sizes, Log File format choice.
add_executable(tst_log_qml tst_log_qml.cpp)
target_link_libraries(tst_log_qml PRIVATE mybench_instrument_log mybench_instrument_logplugin mybench_offscreen
                                          Qt6::Test Qt6::Quick)
target_include_directories(tst_log_qml PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/.. ${CMAKE_CURRENT_SOURCE_DIR}/../..)
target_compile_definitions(tst_log_qml PRIVATE MYBENCH_QML_DIR="${CMAKE_BINARY_DIR}/qml")
if(MSVC)
    target_compile_options(tst_log_qml PRIVATE /W4)
else()
    target_compile_options(tst_log_qml PRIVATE -Wall -Wextra)
endif()
# Static QML plugin + its backing library appear twice on the link line; Apple ld warns about that.
target_link_options(tst_log_qml PRIVATE $<$<CXX_COMPILER_ID:AppleClang>:LINKER:-no_warn_duplicate_libraries>)
add_test(NAME log_qml COMMAND tst_log_qml)
set_tests_properties(log_qml PROPERTIES TIMEOUT 120 ENVIRONMENT "MYBENCH_NO_USB=1;QT_QPA_PLATFORM=offscreen")

# Free-flow capture: the capture file and the logger at free-flow rates (simulator).
add_executable(tst_freeflow tst_freeflow.cpp)
target_link_libraries(tst_freeflow PRIVATE mybench_instrument_log Qt6::Test)
target_include_directories(tst_freeflow PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/..)
if(MSVC)
    target_compile_options(tst_freeflow PRIVATE /W4)
else()
    target_compile_options(tst_freeflow PRIVATE -Wall -Wextra)
endif()
add_test(NAME log_freeflow COMMAND tst_freeflow)
set_tests_properties(log_freeflow PROPERTIES TIMEOUT 180 ENVIRONMENT "MYBENCH_NO_USB=1;QT_QPA_PLATFORM=offscreen")

# Panel loads and runs without QML warnings (binding loops, undefined assignments, missing
# properties) in the dark and light themes: slow logging, and free-flow (the session sets 200 kS/s,
# two channels, the Capture format).
foreach(theme dark light)
    add_test(NAME log_qml_clean_${theme}
             COMMAND mybench-log --screenshot ${CMAKE_CURRENT_BINARY_DIR}/qml_clean_${theme}.png
                     --size 1024x700 --theme ${theme} --run --delay 400)
    add_test(NAME log_freeflow_qml_clean_${theme}
             COMMAND mybench-log --open ${CMAKE_CURRENT_SOURCE_DIR}/freeflow.mybench
                     --screenshot ${CMAKE_CURRENT_BINARY_DIR}/freeflow_qml_clean_${theme}.png
                     --size 1024x700 --theme ${theme} --run --delay 800)
    foreach(name log_qml_clean_${theme} log_freeflow_qml_clean_${theme})
        set_tests_properties(${name} PROPERTIES TIMEOUT 60
                             ENVIRONMENT "MYBENCH_NO_USB=1;QT_QPA_PLATFORM=offscreen"
                             FAIL_REGULAR_EXPRESSION "Unable to assign|TypeError|ReferenceError|is not defined|Binding loop|Cannot assign|Invalid property|non-existent property|qml: .*[Ee]rror|\\.qml:[0-9]+:[0-9]*:? ")
    endforeach()
endforeach()
