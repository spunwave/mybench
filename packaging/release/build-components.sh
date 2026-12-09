#!/usr/bin/env bash
# Build the three component packages of a release for one system, from the libmybench/ and
# mybench-ni/ submodules (docs/BUILDING.md "Releases"):
#
#   libmybench-<v>-<os>-<arch>.tar.gz   the open device library: shared library, headers, CMake
#                                       package, lmb-tool (MPL-2.0). No driver inside.
#   ppk2-<v>-<os>-<arch>.tar.gz         the plugin lmb-ppk2 (MPL-2.0)
#   mybench-ni-<v>-<os>-<arch>.tar.gz   the plugin lmb-mybench-ni (closed, binary licence 1.1).
#                                       Binary and licence only: never any source.
#
# Each plugin is one self-contained file that exports only lmb_plugin_entry and needs the
# libmybench plugin ABI named in its PLUGIN.txt; the plugin packages do not contain libmybench.
# The plugin files are also left in <out>/plugins/, for the mybench-full package
# (-DMYBENCH_LMB_PLUGINS, packaging/CMakeLists.txt), so it ships the very same files.
#
#   packaging/release/build-components.sh <os-arch> <out> [extra CMake arguments...]
#   e.g. packaging/release/build-components.sh linux-x86_64 dist -G Ninja
#        packaging/release/build-components.sh macos-universal dist -G Ninja "-DCMAKE_OSX_ARCHITECTURES=arm64;x86_64"
#
# Environment: LIBUSB_PREFIX (macOS, Windows: where libusb-1.0 is installed; its shared library
# is shipped next to lmb-mybench-ni, LGPL-2.1, unmodified).
set -euo pipefail

target=${1:?usage: build-components.sh <os-arch> <out> [cmake args...]}
out=${2:?usage: build-components.sh <os-arch> <out> [cmake args...]}
shift 2
root=$(cd "$(dirname "$0")/../.." && pwd)
mkdir -p "$out"
out=$(cd "$out" && pwd)
work=${COMPONENTS_WORK:-$root/build-components}
rm -rf "$work"
mkdir -p "$work" "$out/plugins"

for d in libmybench mybench-ni; do
    test -f "$root/$d/CMakeLists.txt" || { echo "$d/ is empty (git submodule update --init $d)" >&2; exit 1; }
done

version_of() {   # project(<name> VERSION x.y.z ...) of a CMakeLists.txt
    sed -nE 's/^project\([A-Za-z_]+ +VERSION +([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' "$1" | head -n 1
}
lmb_version=$(version_of "$root/libmybench/CMakeLists.txt")
ni_version=$(version_of "$root/mybench-ni/CMakeLists.txt")
abi=$(sed -nE 's/^#define LMB_ABI_VERSION +([0-9]+)u?.*/\1/p' "$root/libmybench/include/libmybench/device.h")
test -n "$lmb_version" && test -n "$ni_version" && test -n "$abi"

case "$target" in
    macos-*)   ext=dylib ;;
    windows-*) ext=dll ;;
    *)         ext=so ;;
esac

common=(-DCMAKE_BUILD_TYPE=Release "$@")

# --- libmybench: the library alone (no driver compiled in, no plugin) ---------------------------
lmb_name=libmybench-$lmb_version-$target
cmake -S "$root/libmybench" -B "$work/lmb" "${common[@]}" -DBUILD_SHARED_LIBS=ON \
    -DLIBMYBENCH_DRIVER_PPK2=OFF -DLIBMYBENCH_PLUGINS=OFF -DLIBMYBENCH_BUILD_TESTS=OFF \
    -DLIBMYBENCH_BUILD_TOOLS=ON -DLIBMYBENCH_WERROR=ON
cmake --build "$work/lmb" --parallel
cmake --install "$work/lmb" --prefix "$work/stage/$lmb_name" --strip
cp "$root/libmybench/LICENSE" "$work/stage/$lmb_name/"
cp "$root/libmybench/README.md" "$work/stage/$lmb_name/"

# --- lmb-ppk2 ---------------------------------------------------------------------------------
cmake -S "$root/libmybench" -B "$work/ppk2" "${common[@]}" -DLIBMYBENCH_PLUGINS=ON \
    -DLIBMYBENCH_BUILD_TESTS=OFF -DLIBMYBENCH_BUILD_TOOLS=OFF -DLIBMYBENCH_WERROR=ON
cmake --build "$work/ppk2" --target libmybench_ppk2_plugin --parallel
ppk2_name=ppk2-$lmb_version-$target
mkdir -p "$work/stage/$ppk2_name"
cp "$work/ppk2/plugins/lmb-ppk2.$ext" "$work/stage/$ppk2_name/"
cp "$root/libmybench/LICENSE" "$work/stage/$ppk2_name/"
cat > "$work/stage/$ppk2_name/PLUGIN.txt" <<EOF
lmb-ppk2 $lmb_version: the Nordic Power Profiler Kit II (and its simulator) for libmybench.
Licence: MPL-2.0 (LICENSE). Source: https://github.com/spunwave/libmybench (drivers/ppk2).
Needs: libmybench plugin ABI $abi (libmybench $lmb_version or a later release with ABI $abi).

Install: copy lmb-ppk2.$ext into a libmybench plugin folder, for example
  Linux    ~/.local/lib/libmybench/plugins/
  macOS    ~/Library/Application Support/libmybench/plugins/
  Windows  %LOCALAPPDATA%\\libmybench\\plugins\\
or point LMB_PLUGIN_PATH at its folder. lmb-tool plugins lists what libmybench found.
EOF

# --- lmb-mybench-ni ---------------------------------------------------------------------------
cmake -S "$root/mybench-ni" -B "$work/ni" "${common[@]}" \
    -DMYBENCH_NI_LIBMYBENCH_INCLUDE="$root/libmybench/include" -DMYBENCH_NI_PLUGIN=ON \
    -DMYBENCH_NI_BUILD_TESTS=OFF -DMYBENCH_NI_BUILD_CLI=OFF -DMYBENCH_NI_INSTALL=OFF
cmake --build "$work/ni" --target mybench_ni_plugin --parallel
ni_name=mybench-ni-$ni_version-$target
ni_stage=$work/stage/$ni_name
mkdir -p "$ni_stage"
ni_file=$(find "$work/ni" -maxdepth 2 -name "lmb-mybench-ni.$ext" | head -n 1)
test -n "$ni_file"
cp "$ni_file" "$ni_stage/"
cp "$root/mybench-ni/LICENSE.md" "$ni_stage/LICENSE.md"

# The hardened build exports one symbol (Update 6 of the mybench-ni plugin plan): check it.
case "$target" in
    linux-*)
        exports=$(nm -D --defined-only "$ni_stage/lmb-mybench-ni.so" | awk '$2 ~ /[TtDdBbRr]/ {print $3}')
        test "$exports" = "lmb_plugin_entry@@LMB_PLUGIN" || { echo "unexpected exports: $exports" >&2; exit 1; }
        if readelf -S "$ni_stage/lmb-mybench-ni.so" | grep -q '\.debug_\|\.symtab'; then
            echo "lmb-mybench-ni.so is not stripped" >&2; exit 1
        fi ;;
    macos-*)
        exports=$(nm -gU "$ni_stage/lmb-mybench-ni.dylib" | awk '{print $3}' | sort -u)
        test "$exports" = "_lmb_plugin_entry" || { echo "unexpected exports: $exports" >&2; exit 1; } ;;
esac

# libusb: Linux uses the system's libusb-1.0 (every distribution has it); macOS and Windows get
# the library next to the plugin (Windows finds it there: libmybench loads plugins with
# LOAD_LIBRARY_SEARCH_DLL_LOAD_DIR; macOS: @loader_path).
libusb_note="libusb-1.0 (LGPL-2.1, https://libusb.info, source: https://github.com/libusb/libusb): the system's own."
case "$target" in
    macos-*)
        usb=$(otool -L "$ni_stage/lmb-mybench-ni.dylib" | awk '/libusb-1\.0/ {print $1; exit}')
        test -n "$usb"
        usb_file=$(find "${LIBUSB_PREFIX:?}/lib" -name 'libusb-1.0.0.dylib' | head -n 1)
        cp "$usb_file" "$ni_stage/libusb-1.0.0.dylib"
        chmod u+w "$ni_stage/libusb-1.0.0.dylib"
        install_name_tool -id @loader_path/libusb-1.0.0.dylib "$ni_stage/libusb-1.0.0.dylib"
        install_name_tool -change "$usb" @loader_path/libusb-1.0.0.dylib "$ni_stage/lmb-mybench-ni.dylib"
        codesign --force --sign - "$ni_stage/libusb-1.0.0.dylib" "$ni_stage/lmb-mybench-ni.dylib"
        libusb_note="libusb-1.0.0.dylib: libusb (LGPL-2.1, unmodified, https://libusb.info, source: https://github.com/libusb/libusb). You may replace it with your own build." ;;
    windows-*)
        dll=$(find "${LIBUSB_PREFIX:?}" -iname 'libusb-1.0.dll' | head -n 1)
        test -n "$dll"
        cp "$dll" "$ni_stage/"
        libusb_note="libusb-1.0.dll: libusb (LGPL-2.1, unmodified, https://libusb.info, source: https://github.com/libusb/libusb). You may replace it with your own build." ;;
esac
cat > "$ni_stage/PLUGIN.txt" <<EOF
lmb-mybench-ni $ni_version: the NI myDAQ for libmybench (family "mydaq": analog I/O, digital I/O,
counter, frequency output, DMM, calibration). Closed source, free of charge, under the
mybench-ni binary licence 1.1 (LICENSE.md): read it before use. No source is distributed.
Needs: libmybench plugin ABI $abi (libmybench $lmb_version or a later release with ABI $abi).

Install: copy the files of this folder into a libmybench plugin folder, for example
  Linux    ~/.local/lib/libmybench/plugins/
  macOS    ~/Library/Application Support/libmybench/plugins/
  Windows  %LOCALAPPDATA%\\libmybench\\plugins\\
or point LMB_PLUGIN_PATH at this folder. lmb-tool plugins lists what libmybench found.
Linux: the myDAQ needs the udev rule from https://mybench.spunwave.com/install/.

Third party: $libusb_note
EOF

# The same plugin files for mybench-full (with libusb on macOS/Windows, where the app bundles
# its own copy and the plugin's reference is rewritten by the app's deployment).
cp "$work/ppk2/plugins/lmb-ppk2.$ext" "$out/plugins/"
cp "$ni_file" "$out/plugins/"

# --- archives ---------------------------------------------------------------------------------
for name in "$lmb_name" "$ppk2_name" "$ni_name"; do
    (cd "$work/stage" && cmake -E tar czf "$out/$name.tar.gz" "$name")
done
# Nothing but binaries, licences and notes in the closed package.
if (cd "$work/stage" && cmake -E tar tf "$out/$ni_name.tar.gz") | grep -E '\.(c|h|cpp|cmake|txt\.in)$|/src/|/lmb/'; then
    echo "mybench-ni package contains source" >&2; exit 1
fi
printf 'libmybench %s\nppk2 %s\nmybench-ni %s\nabi %s\n' "$lmb_version" "$lmb_version" "$ni_version" "$abi" \
    > "$out/components.txt"
ls -l "$out" "$out/plugins"
