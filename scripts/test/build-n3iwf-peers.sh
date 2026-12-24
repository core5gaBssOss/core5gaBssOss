#!/usr/bin/env bash
# Builds free5GC's N3IWF and its phone for non-3GPP access (both Apache-2.0) for n3iwf-in-containers.sh.
#   scripts/test/build-n3iwf-peers.sh <directory>
set -euo pipefail
dir="${1:?directory for the two programs}"
mkdir -p "$dir"; dir="$(cd "$dir" && pwd)"
fetch() { # name, tag, commit
    [ -d "$dir/src/$1" ] || git -c advice.detachedHead=false clone -q --depth 1 -b "$2" "https://github.com/free5gc/$1.git" "$dir/src/$1"
    [ "$(git -C "$dir/src/$1" rev-parse HEAD)" = "$3" ] || { echo "$1 $2 is not at $3"; exit 1; }
}
fetch n3iwf v1.3.7 3824bd829847e543ebee9144e7aa63a21abb4015
fetch n3iwue v1.0.1 b0c644c71ebce930d3f6f2c3eb40f711a4cf094e
mkdir -p "$dir/cache"
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -e GOCACHE=/w/cache/build -e GOMODCACHE=/w/cache/modules -e CGO_ENABLED=0 \
    -v "$dir:/w" golang:1.26 sh -c 'cd /w/src/n3iwf && go build -o /w/n3iwf ./cmd && cd /w/src/n3iwue && go build -o /w/n3iwue .'
ls -l "$dir/n3iwf" "$dir/n3iwue"
