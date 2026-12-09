#!/usr/bin/env bash
# Prints FULL_VERSION=<version of the mybench-full package> for $GITHUB_ENV: the tag's version on a
# tag v<version> (whose x.y.z must equal project(VERSION) in CMakeLists.txt), otherwise
# <project version>-dev.<commit> (manual builds; never uploaded).
set -euo pipefail
root=$(cd "$(dirname "$0")/../.." && pwd)
project=$(sed -nE 's/^project\([A-Za-z_]+ +VERSION +([0-9]+\.[0-9]+\.[0-9]+).*/\1/p' "$root/CMakeLists.txt" | head -n 1)
test -n "$project"
ref=${GITHUB_REF:-}
if [[ $ref == refs/tags/v* ]]; then
    version=${ref#refs/tags/v}
    [[ $version =~ ^[0-9]+\.[0-9]+\.[0-9]+(-[0-9A-Za-z.]+)?$ ]] || { echo "bad tag version '$version'" >&2; exit 1; }
    [ "${version%%-*}" = "$project" ] || { echo "tag $version does not match project(VERSION) $project" >&2; exit 1; }
else
    version=$project-dev.$(git -C "$root" rev-parse --short=8 HEAD)
fi
echo "FULL_VERSION=$version"
