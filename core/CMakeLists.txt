# mydaq_core: hardware API, device discovery over libmybench (bench::lmb, mydaq::LmbDevice) and the
# DSP library. No driver: every device comes from a libmybench plugin.

add_library(mydaq_core STATIC
    include/mydaq/device.h
    include/mydaq/device_manager.h
    include/mydaq/sim_device.h
    include/mydaq/dsp/decimate.h
    include/mydaq/dsp/fft.h
    include/mydaq/dsp/measure.h
    include/mydaq/dsp/spectrum.h
    include/mydaq/dsp/trigger.h
    include/mydaq/dsp/units.h
    include/mydaq/dsp/waveform.h
    include/mydaq/dsp/window.h

    src/device.cpp
    src/device_manager.cpp

    src/dsp/decimate.cpp
    src/dsp/fft.cpp
    src/dsp/measure.cpp
    src/dsp/spectrum.cpp
    src/dsp/trigger.cpp
    src/dsp/units.cpp
    src/dsp/waveform.cpp
    src/dsp/window.cpp

    include/bench/lmb.h
    include/mydaq/lmb_device.h
    src/lmb/lmb.cpp
    src/lmb/lmb_device.cpp
    src/lmb/lmb_provider.cpp
    src/lmb/lmb_provider.h
    src/lmb/sim_device.cpp
)

target_include_directories(mydaq_core
    PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include
    PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)
target_link_libraries(mydaq_core PUBLIC Qt6::Core)
target_compile_features(mydaq_core PUBLIC cxx_std_20)

if(MSVC)
    # Sources and headers are UTF-8 (µ, Ω in comments and literals).
    target_compile_options(mydaq_core PRIVATE /W4)
else()
    target_compile_options(mydaq_core PRIVATE -Wall -Wextra)
endif()

target_link_libraries(mydaq_core PUBLIC libmybench::core PRIVATE libmybench::builtin mybench_ppk2::ppk2)
target_compile_definitions(mydaq_core PUBLIC MYBENCH_HAVE_LMB=1)
# A build run in place finds the plugins it built (bench::lmb::Context::pluginDirs()). Not in the
# release packages (MYBENCH_LMB_PLUGINS: they ship prebuilt plugins): no path of the build machine there.
if(NOT MYBENCH_LMB_PLUGINS)
    target_compile_definitions(mydaq_core PRIVATE MYBENCH_BUILD_DIR="${CMAKE_BINARY_DIR}")
endif()
# Every target that uses devices needs the plugins built.
add_dependencies(mydaq_core mybench_plugins)

# Windows: myDAQs on NI's driver or without a driver are borrowed through the mybench-usb service
# (packaging/windows/usb-setup).
if(WIN32)
    target_sources(mydaq_core PRIVATE src/lmb/windows_lease.cpp src/lmb/windows_lease.h)
    target_compile_definitions(mydaq_core PRIVATE MYDAQ_WINDOWS_LEASE=1)
endif()
