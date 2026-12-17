#!/bin/bash
# Self-test of check-weak-imports.sh (macOS, needs clang): a dylib with a weak import must fail,
# one without must pass, and with an SDK that has pipe2() (macOS 27 SDK), the call libusb made
# must be caught at a lower deployment target.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
t=$(mktemp -d)
trap 'rm -rf "$t"' EXIT
check="$here/check-weak-imports.sh"
fail=0

cat > "$t/clean.c" <<'EOF'
#include <unistd.h>
int f(int *fd) { return pipe(fd); }
EOF
cat > "$t/weak.c" <<'EOF'
extern int lmb_no_such_api(void) __attribute__((weak_import));
int f(void) { return lmb_no_such_api ? lmb_no_such_api() : -1; }
EOF
cat > "$t/pipe2.c" <<'EOF'
#include <fcntl.h>
#include <unistd.h>
int f(int *fd) { return pipe2(fd, O_CLOEXEC); }
EOF
arch=(-arch arm64 -arch x86_64 -mmacosx-version-min=14.0)
clang "${arch[@]}" -dynamiclib -o "$t/clean.dylib" "$t/clean.c"
clang "${arch[@]}" -dynamiclib -Wl,-U,_lmb_no_such_api -o "$t/weak.dylib" "$t/weak.c"

expect() {  # expect <pass|fail> <file>...
    local want=$1; shift
    if "$check" "$@" >/dev/null 2>&1; then got=pass; else got=fail; fi
    if [ "$got" = "$want" ]; then echo "ok   $want: $*"; else echo "FAIL expected $want, got $got: $*"; fail=1; fi
}
expect pass "$t/clean.dylib"
expect fail "$t/weak.dylib"
expect fail "$t/clean.dylib" "$t/weak.dylib"

# The libusb case. pipe2() is declared only by the macOS 27 SDK and later.
if clang "${arch[@]}" -Wno-unguarded-availability-new -dynamiclib -o "$t/pipe2.dylib" "$t/pipe2.c" 2>/dev/null; then
    expect fail "$t/pipe2.dylib"
    # and the flag build-libusb.sh adds makes it a build error
    if clang "${arch[@]}" -Werror=unguarded-availability-new -dynamiclib -o "$t/pipe2-err.dylib" "$t/pipe2.c" 2>/dev/null; then
        echo "FAIL -Werror=unguarded-availability-new did not reject pipe2() at macOS 14"; fail=1
    else
        echo "ok   -Werror=unguarded-availability-new rejects pipe2() at macOS 14"
    fi
else
    echo "skip pipe2: this SDK ($(xcrun --show-sdk-version 2>/dev/null || echo ?)) does not declare it"
fi
exit "$fail"
