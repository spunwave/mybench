# Power Profiler tests (ctest -R power): statistics, the controller against the simulated PPK2
# (sim:ppk2, no hardware), and the panel QML in an offscreen window.
foreach(name powermath powercontroller)
    add_executable(tst_${name} tst_${name}.cpp)
    target_link_libraries(tst_${name} PRIVATE mybench_instrument_power libmybench::builtin mybench_ppk2::ppk2 Qt6::Test)
    if(MSVC)
        target_compile_options(tst_${name} PRIVATE /W4)
    else()
        target_compile_options(tst_${name} PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME power_${name} COMMAND tst_${name})
    set_tests_properties(power_${name} PROPERTIES TIMEOUT 120
                         ENVIRONMENT "MYBENCH_NO_USB=1;QT_QPA_PLATFORM=offscreen")
endforeach()

add_executable(tst_power_qml tst_power_qml.cpp)
target_link_libraries(tst_power_qml PRIVATE mybench_instrument_power mybench_instrument_powerplugin mybench_offscreen
                                            libmybench::builtin mybench_ppk2::ppk2 Qt6::Test Qt6::Quick)
target_compile_definitions(tst_power_qml PRIVATE MYBENCH_QML_DIR="${CMAKE_BINARY_DIR}/qml")
target_include_directories(tst_power_qml PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../..)
if(MSVC)
    target_compile_options(tst_power_qml PRIVATE /W4)
else()
    target_compile_options(tst_power_qml PRIVATE -Wall -Wextra)
endif()
target_link_options(tst_power_qml PRIVATE $<$<CXX_COMPILER_ID:AppleClang>:LINKER:-no_warn_duplicate_libraries>)
add_test(NAME power_qml COMMAND tst_power_qml)
set_tests_properties(power_qml PROPERTIES TIMEOUT 120 ENVIRONMENT "MYBENCH_NO_USB=1;QT_QPA_PLATFORM=offscreen")

# The panel loads and runs against the simulated PPK2 without QML warnings (binding loops, undefined
# assignments, missing properties) in the dark and light themes, with the demo load and DUT power on.
foreach(theme dark light)
    add_test(NAME power_qml_clean_${theme}
             COMMAND mybench-power --screenshot ${CMAKE_CURRENT_BINARY_DIR}/qml_clean_${theme}.png
                     --size 1024x700 --theme ${theme} --run --delay 600)
    set_tests_properties(power_qml_clean_${theme} PROPERTIES TIMEOUT 60
                         ENVIRONMENT "MYBENCH_NO_USB=1;QT_QPA_PLATFORM=offscreen;MYBENCH_POWER_DEMO=1,log,window"
                         FAIL_REGULAR_EXPRESSION "Unable to assign|TypeError|ReferenceError|is not defined|Binding loop|Cannot assign|Invalid property|non-existent property|qml: .*[Ee]rror|\\.qml:[0-9]+:[0-9]*:? ")
endforeach()
