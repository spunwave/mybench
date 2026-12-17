# Qt Test unit tests for mydaq_core, one executable per area. Run: ctest --test-dir <build> --output-on-failure

set(MYDAQ_CORE_TESTS
    decimate
    device
    devicemanager
    fft
    measure
    simcounter
    simdevice
    spectrum
    trigger
    units
    utf8
    waveform
    window
)

foreach(name IN LISTS MYDAQ_CORE_TESTS)
    add_executable(tst_${name} tst_${name}.cpp)
    target_link_libraries(tst_${name} PRIVATE mydaq_core Qt6::Test)
    if(MSVC)
        target_compile_options(tst_${name} PRIVATE /W4)
    else()
        target_compile_options(tst_${name} PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME ${name} COMMAND tst_${name})
    # MYBENCH_NO_USB: unit tests never open the shared hardware (the USB provider stays idle).
    set_tests_properties(${name} PROPERTIES TIMEOUT 120 ENVIRONMENT MYBENCH_NO_USB=1)
endforeach()

# Real-hardware check through DeviceManager (the mybench-ni plugin): opt-in (MYDAQ_HW_TESTS=1 ctest
# -L hw), run through tools/devlock.sh, which lends the shared myDAQ to this host for one run.
if(MYBENCH_HAVE_MYDAQ)
    add_executable(usb_hw_check usb_hw_check.cpp)
    target_link_libraries(usb_hw_check PRIVATE mydaq_core)
    set(MYBENCH_DEVLOCK ${PROJECT_SOURCE_DIR}/tools/devlock.sh)
    if(UNIX AND EXISTS ${MYBENCH_DEVLOCK})
        add_test(NAME usb_hw
            COMMAND sh -c "if [ \"$MYDAQ_HW_TESTS\" = 1 ]; then exec \"$0\" native mybench-ni -- \"$1\"; else echo 'hardware test skipped (set MYDAQ_HW_TESTS=1)'; exit 77; fi"
                    ${MYBENCH_DEVLOCK} $<TARGET_FILE:usb_hw_check>)
        set_tests_properties(usb_hw PROPERTIES LABELS "hw" SKIP_RETURN_CODE 77 TIMEOUT 300)
    endif()
endif()

# App-level hardware tests (label "hw", opt-in; tests/hw/CMakeLists.txt).
add_subdirectory(hw)

# Cross-instrument AI/AO/audio exclusivity through the ResourceArbiter (tests/exclusivity).
add_subdirectory(exclusivity)
# Unplug while running and the soak tool (tests/stability).
add_subdirectory(stability)

# The libmybench adapter (bench::lmb) against the simulated PPK2 (sim:ppk2, the lmb-ppk2 plugin): no hardware.
if(TRUE)
    add_executable(tst_lmb tst_lmb.cpp)
    target_link_libraries(tst_lmb PRIVATE mydaq_core libmybench::builtin mybench_ppk2::ppk2 Qt6::Test)
    if(MSVC)
        target_compile_options(tst_lmb PRIVATE /W4)
    else()
        target_compile_options(tst_lmb PRIVATE -Wall -Wextra)
    endif()
    add_test(NAME lmb COMMAND tst_lmb)
    set_tests_properties(lmb PROPERTIES TIMEOUT 120 ENVIRONMENT MYBENCH_NO_USB=1)
endif()
