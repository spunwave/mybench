# The devices: libmybench plugins, from their own repositories (spunwave/mybench-ppk2, open;
# mybench-ni, the closed myDAQ driver, which also holds the simulated myDAQ). The app links
# none of them and builds none of them: a build takes the released plugin binaries at the versions
# pinned in release/components.toml and puts them in <build>/plugins, where the app and the tests
# run from the build tree find them (bench::lmb::Context::pluginDirs()). Their simulators (sim:ppk2,
# sim:mydaq) are what the tests run against.
#
#   MYBENCH_PLUGINS        components to fetch (default: mybench-ppk2;mybench-ni); empty: none (the
#                          app then has no device, and the tests that need one are disabled)
#   MYBENCH_PLUGIN_DIR     take the plugin files from this folder instead of downloading them: a
#                          plugin under development (its own build's plugins/ folder) or a
#                          release's dist/plugins
#   MYBENCH_DOWNLOADS_URL  where the released packages are (https://spunwave.com/downloads):
#                          <path>/<version>/<product>-<version>-<system>.tar.gz, checked against the
#                          SHA256SUMS published next to it; kept in <build>/_plugins (offline
#                          reconfigures reuse them)
#   MYBENCH_PLUGINS_REQUIRED  a plugin that cannot be had is an error, not a warning (CI; default:
#                          the MYBENCH_PLUGINS_REQUIRED environment variable)
#
# Outputs: MYBENCH_BUILD_PLUGIN_DIR, MYBENCH_BUILD_PLUGINS (the plugin files in it, which an install
# ships unless MYBENCH_LMB_PLUGINS names others), MYBENCH_HAVE_MYDAQ / MYBENCH_HAVE_PPK2 (the tests
# that need each simulator), MYBENCH_NI_LICENSE_FILE (the licence of a shipped lmb-mybench-ni).
set(MYBENCH_PLUGINS "mybench-ppk2;mybench-ni" CACHE STRING
    "Plugins (release/components.toml components) put in <build>/plugins; empty: none")
set(MYBENCH_PLUGIN_DIR "" CACHE PATH "Take the plugin files from this folder instead of downloading the released ones")
set(MYBENCH_DOWNLOADS_URL "https://spunwave.com/downloads" CACHE STRING "Where the released plugin packages are")
if("$ENV{MYBENCH_PLUGINS_REQUIRED}")
    set(_mybench_plugins_required_default ON)
else()
    set(_mybench_plugins_required_default OFF)
endif()
option(MYBENCH_PLUGINS_REQUIRED "Fail when a plugin of MYBENCH_PLUGINS cannot be had" ${_mybench_plugins_required_default})
set(MYBENCH_NI_LICENSE_FILE "" CACHE FILEPATH
    "mybench-ni's LICENSE.md, shipped with lmb-mybench-ni (default: the one of the downloaded package)")

# The system names of the release packages.
if(APPLE)
    set(_system macos-universal)
    set(_ext dylib)
elseif(WIN32)
    set(_system windows-x64)
    set(_ext dll)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(x86_64|AMD64|amd64)$")
    set(_system linux-x86_64)
    set(_ext so)
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux" AND CMAKE_SYSTEM_PROCESSOR MATCHES "^(aarch64|arm64|ARM64)$")
    set(_system linux-aarch64)
    set(_ext so)
else()
    set(_system "")
    set(_ext so)
endif()
set(MYBENCH_PLUGIN_SYSTEM "${_system}" CACHE STRING "System of the plugin packages (linux-x86_64, macos-universal...)")

set(MYBENCH_BUILD_PLUGIN_DIR "${CMAKE_BINARY_DIR}/plugins")
set(MYBENCH_BUILD_PLUGINS "")
set(MYBENCH_HAVE_MYDAQ OFF)
set(MYBENCH_HAVE_PPK2 OFF)
set(_plugin_cache "${CMAKE_BINARY_DIR}/_plugins")
# Rebuilt on every configure from the cache: a plugin left out of MYBENCH_PLUGINS does not linger.
file(REMOVE_RECURSE "${MYBENCH_BUILD_PLUGIN_DIR}")
file(MAKE_DIRECTORY "${MYBENCH_BUILD_PLUGIN_DIR}" "${_plugin_cache}")

function(_mybench_plugin_problem message)
    if(MYBENCH_PLUGINS_REQUIRED)
        message(FATAL_ERROR "${message}")
    endif()
    message(WARNING "${message}")
endfunction()

# Downloads <url> to <file> unless it is there (with <sha256>, when given). Sets <ok>.
function(_mybench_download url file sha256 ok)
    if(EXISTS "${file}")
        if(NOT sha256)
            set(${ok} ON PARENT_SCOPE)
            return()
        endif()
        file(SHA256 "${file}" _have)
        if(_have STREQUAL sha256)
            set(${ok} ON PARENT_SCOPE)
            return()
        endif()
    endif()
    set(_hash "")
    if(sha256)
        set(_hash EXPECTED_HASH SHA256=${sha256})
    endif()
    file(DOWNLOAD "${url}" "${file}.part" STATUS _status TLS_VERIFY ON ${_hash})
    list(GET _status 0 _code)
    if(NOT _code EQUAL 0)
        file(REMOVE "${file}.part")
        list(GET _status 1 _why)
        message(STATUS "${url}: ${_why}")
        set(${ok} OFF PARENT_SCOPE)
        return()
    endif()
    file(RENAME "${file}.part" "${file}")
    set(${ok} ON PARENT_SCOPE)
endfunction()

foreach(_component IN LISTS MYBENCH_PLUGINS)
    mybench_component(${_component} version _version)
    mybench_component(${_component} product _product)
    mybench_component(${_component} path _path)
    mybench_component(${_component} plugin _plugin)
    set(_file "${_plugin}.${_ext}")
    set(_from "")
    if(MYBENCH_PLUGIN_DIR)
        # A plugin's own build (or a release's dist/plugins): the plugin file and the libusb next
        # to it, if any (Windows and macOS packages carry their own).
        if(NOT EXISTS "${MYBENCH_PLUGIN_DIR}/${_file}")
            _mybench_plugin_problem("${_file} is not in MYBENCH_PLUGIN_DIR (${MYBENCH_PLUGIN_DIR})")
            continue()
        endif()
        file(GLOB _files "${MYBENCH_PLUGIN_DIR}/${_file}" "${MYBENCH_PLUGIN_DIR}/libusb*.${_ext}")
        set(_from "${MYBENCH_PLUGIN_DIR}")
    elseif(NOT MYBENCH_PLUGIN_SYSTEM)
        _mybench_plugin_problem("No released ${_product} package for ${CMAKE_SYSTEM_NAME} ${CMAKE_SYSTEM_PROCESSOR}: "
                                "build it and set MYBENCH_PLUGIN_DIR")
        continue()
    else()
        set(_name "${_product}-${_version}-${MYBENCH_PLUGIN_SYSTEM}")
        set(_base "${MYBENCH_DOWNLOADS_URL}/${_path}/${_version}")
        _mybench_download("${_base}/SHA256SUMS" "${_plugin_cache}/${_product}-${_version}.SHA256SUMS" "" _ok)
        if(NOT _ok)
            _mybench_plugin_problem("Cannot download ${_base}/SHA256SUMS: no ${_plugin} "
                                    "(MYBENCH_PLUGIN_DIR takes local plugin files instead)")
            continue()
        endif()
        file(STRINGS "${_plugin_cache}/${_product}-${_version}.SHA256SUMS" _sums REGEX "  ${_name}\\.tar\\.gz$")
        if(NOT _sums MATCHES "^([0-9a-f]+)  ")
            file(REMOVE "${_plugin_cache}/${_product}-${_version}.SHA256SUMS")
            _mybench_plugin_problem("${_base}/SHA256SUMS lists no ${_name}.tar.gz")
            continue()
        endif()
        set(_sha256 "${CMAKE_MATCH_1}")
        _mybench_download("${_base}/${_name}.tar.gz" "${_plugin_cache}/${_name}.tar.gz" "${_sha256}" _ok)
        if(NOT _ok)
            _mybench_plugin_problem("Cannot download ${_base}/${_name}.tar.gz (or its SHA-256 is not the published one)")
            continue()
        endif()
        file(REMOVE_RECURSE "${_plugin_cache}/${_name}")
        file(ARCHIVE_EXTRACT INPUT "${_plugin_cache}/${_name}.tar.gz" DESTINATION "${_plugin_cache}")
        if(NOT EXISTS "${_plugin_cache}/${_name}/${_file}")
            _mybench_plugin_problem("${_name}.tar.gz has no ${_name}/${_file}")
            continue()
        endif()
        # Everything but the notes: the plugin and its libusb (macOS, Windows).
        file(GLOB _files "${_plugin_cache}/${_name}/*.${_ext}")
        set(_from "${_name}.tar.gz")
        if(_component STREQUAL "mybench-ni" AND NOT MYBENCH_NI_LICENSE_FILE)
            set(MYBENCH_NI_LICENSE_FILE "${_plugin_cache}/${_name}/LICENSE.md")
        endif()
    endif()
    file(COPY ${_files} DESTINATION "${MYBENCH_BUILD_PLUGIN_DIR}")
    list(APPEND MYBENCH_BUILD_PLUGINS "${MYBENCH_BUILD_PLUGIN_DIR}/${_file}")
    if(_component STREQUAL "mybench-ni")
        set(MYBENCH_HAVE_MYDAQ ON)
    elseif(_component STREQUAL "mybench-ppk2")
        set(MYBENCH_HAVE_PPK2 ON)
    endif()
    message(STATUS "${_component} ${_version}: ${_file} from ${_from}")
endforeach()
if(NOT MYBENCH_BUILD_PLUGINS AND NOT MYBENCH_LMB_PLUGINS)   # (a release ships the files it names)
    message(WARNING "No libmybench plugin in ${MYBENCH_BUILD_PLUGIN_DIR}: the app run from the build tree has "
                    "no device, real or simulated, and the tests that need one are disabled")
endif()
