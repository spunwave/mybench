#!/bin/bash
# Fail when a Mach-O file we build ourselves has a weak import.
#
#   packaging/macos/check-weak-imports.sh <file-or-.app> ...
#
# A weak import is how the linker records a call to an API that is newer than the deployment
# target (MACOSX_DEPLOYMENT_TARGET): on an older macOS the symbol is NULL at run time, and code
# that calls it without an availability check jumps to address 0. That is what libusb 1.0.30 did
# when built with the macOS 27 SDK: configure found pipe2(), which only macOS 27 has, and
# libusb_init() crashed on macOS 14 to 26 (mybench issue: crash on launch on macOS 26).
#
# Our own binaries (the app, libmybench, the plugins, libusb) must have none. Qt's frameworks and
# Qt plugins are skipped in a bundle: Qt weak-imports a few symbols on purpose and checks them at
# run time. For an .app, the checked files are Contents/MacOS/*, the dylibs directly in
# Contents/Frameworks and everything under Contents/PlugIns/libmybench.
set -euo pipefail
[ $# -gt 0 ] || { echo "usage: $0 <file-or-.app> ..." >&2; exit 2; }

files=()
for arg in "$@"; do
    if [ -d "$arg" ]; then
        while IFS= read -r f; do files+=("$f"); done < <(
            { find "$arg/Contents/MacOS" -type f
              find "$arg/Contents/Frameworks" -maxdepth 1 -type f -name '*.dylib'
              find "$arg/Contents/PlugIns/libmybench" -type f 2>/dev/null || true; } | sort)
    else
        files+=("$arg")
    fi
done

bad=0
for f in "${files[@]}"; do
    [[ $(file -b "$f") == *Mach-O* ]] || continue
    # nm -m prints every architecture of a universal file; a weak import reads
    # "(undefined) weak external _pipe2 (from libSystem)".
    weak=$(nm -m -arch all "$f" 2>/dev/null | awk '/\(undefined\) weak external/ {sub(/^.*weak external +/, ""); print}' | sort -u)
    if [ -n "$weak" ]; then
        echo "::error::$f has weak imports (APIs newer than its minimum macOS):" >&2
        while IFS= read -r w; do echo "    $w"; done <<<"$weak" >&2
        bad=1
    fi
done
if [ "$bad" != 0 ]; then
    echo "Build it without those symbols (for an autoconf project such as libusb: ac_cv_func_<name>=no) or raise" >&2
    echo "MACOSX_DEPLOYMENT_TARGET to the macOS version that has them." >&2
else
    echo "no weak imports in ${#files[@]} file(s)"
fi
exit "$bad"
