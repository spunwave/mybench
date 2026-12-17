# Stability: unplugging the device while instruments run (tst_unplug) and the long-run soak tool
# (mybench_soak, tests labelled "soak"). Simulator only. See docs/BUILDING.md, "Soak and unplug tests".
set(_stability_ids scope dmm bode dsa log aeq ctr dio gen)
foreach(_id IN LISTS _stability_ids)
    if(NOT TARGET mybench_instrument_${_id})
        return()
    endif()
endforeach()

function(mybench_stability_target name)
    target_link_libraries(${name} PRIVATE ${ARGN})
    foreach(_id IN LISTS _stability_ids)
        target_link_libraries(${name} PRIVATE mybench_instrument_${_id})
        target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/instruments/${_id})
    endforeach()
    # The Power Profiler (a libmybench device, simulated PPK2) when it is built.
    if(TARGET mybench_instrument_power AND TARGET mybench_ppk2::ppk2)
        target_link_libraries(${name} PRIVATE mybench_instrument_power libmybench::builtin mybench_ppk2::ppk2)
        target_include_directories(${name} PRIVATE ${PROJECT_SOURCE_DIR}/instruments/power)
        target_compile_definitions(${name} PRIVATE MYBENCH_STABILITY_POWER)
    endif()
    if(MSVC)
        target_compile_options(${name} PRIVATE /W4)
    else()
        target_compile_options(${name} PRIVATE -Wall -Wextra)
    endif()
endfunction()

add_executable(tst_unplug tst_unplug.cpp)
mybench_stability_target(tst_unplug Qt6::Test)
add_test(NAME unplug COMMAND tst_unplug)
set_tests_properties(unplug PROPERTIES TIMEOUT 300 ENVIRONMENT "MYBENCH_NO_USB=1;QT_QPA_PLATFORM=offscreen")

# The soak tool: mybench_soak [--duration 30m] <profile>... (see the header of soak.cpp).
add_executable(mybench_soak soak.cpp)
mybench_stability_target(mybench_soak Qt6::Core)

# A few seconds of every profile in the normal test run: proves the tool and the instrument set-ups
# work (crash, stall, rate and clean stop; the memory checks need the real run).
add_test(NAME soak_smoke COMMAND mybench_soak all --duration 5s --interval 2s --warmup 1h)
set_tests_properties(soak_smoke PROPERTIES TIMEOUT 400 LABELS "soakquick"
                     ENVIRONMENT "MYBENCH_NO_USB=1;QT_QPA_PLATFORM=offscreen")

# The real soak, excluded from the default run: cmake -DMYBENCH_SOAK_TESTS=ON, then
#   ctest -L soak --timeout 4000 [-j3]      (SOAK_DURATION overrides the 30 minutes, e.g. SOAK_DURATION=5m)
option(MYBENCH_SOAK_TESTS "Register the 30-minute soak tests (ctest -L soak)" OFF)
if(MYBENCH_SOAK_TESTS)
    set(_soak_duration "30m")
    if(DEFINED ENV{SOAK_DURATION})
        set(_soak_duration "$ENV{SOAK_DURATION}")
    endif()
    foreach(_p power scope scope-hires scope-roll dmm bode dsa dsa-octave log aeq ctr ctr-pulse dio gen combo)
        add_test(NAME soak_${_p} COMMAND mybench_soak ${_p} --duration ${_soak_duration}
                 --json ${CMAKE_BINARY_DIR}/soak-${_p}.json --csv ${CMAKE_BINARY_DIR}/soak-${_p}.log)
        set_tests_properties(soak_${_p} PROPERTIES TIMEOUT 7200 LABELS "soak"
                             ENVIRONMENT "MYBENCH_NO_USB=1;QT_QPA_PLATFORM=offscreen")
    endforeach()
endif()
