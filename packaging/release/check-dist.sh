#!/usr/bin/env bash
# The upload job's check of what the build jobs made (release.yml): every file is
# <product>-<version>-<os>-<arch>.<ext> of a known product, each product has one version and a
# package for every system, and nothing else is there. Moves the files into
# <dist>/<product>/<version>/, writes each folder's SHA256SUMS, and lists the uploads in
# <dist>/products.txt ("<product> <version>"; the components first, mybench-full last).
set -euo pipefail
dist=${1:?usage: check-dist.sh <dist>}
cd "$dist"
systems="macos-universal linux-x86_64 linux-aarch64 windows-x64"
: > products.txt
for product in libmybench ppk2 mybench-ni mybench-full; do
    versions=""
    for f in "$product"-*; do
        [ -f "$f" ] || continue
        [[ $f =~ ^$product-([0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?)-(macos-universal|linux-x86_64|linux-aarch64|windows-x64)\.(dmg|AppImage|exe|tar\.gz)$ ]] \
            || { echo "unexpected file $f" >&2; exit 1; }
        versions="$versions ${BASH_REMATCH[1]}"
    done
    versions=$(tr ' ' '\n' <<< "$versions" | sed '/^$/d' | sort -u)
    [ -n "$versions" ] || { echo "no $product package" >&2; exit 1; }
    [ "$(printf '%s\n' "$versions" | wc -l)" -eq 1 ] || { echo "$product has several versions: $versions" >&2; exit 1; }
    version=$versions
    mkdir -p "$product/$version"
    for s in $systems; do
        n=$(find . -maxdepth 1 -name "$product-$version-$s.*" | wc -l)
        [ "$n" -eq 1 ] || { echo "$product $version: $n packages for $s (expected 1)" >&2; exit 1; }
    done
    mv "$product-$version"-* "$product/$version/"
    (cd "$product/$version" && sha256sum -- * > SHA256SUMS && cat SHA256SUMS)
    echo "$product $version" >> products.txt
done
leftover=$(find . -maxdepth 1 -type f ! -name products.txt)
[ -z "$leftover" ] || { echo "unexpected files: $leftover" >&2; exit 1; }
cat products.txt
