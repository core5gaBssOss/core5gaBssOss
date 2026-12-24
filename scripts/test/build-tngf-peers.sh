#!/usr/bin/env bash
# Builds free5GC's TNGF (Apache-2.0) and its phone for trusted Wi-Fi, a wpa_supplicant (BSD), for
# tngf-in-containers.sh. Neither is part of this repository.
#   scripts/test/build-tngf-peers.sh <directory>
set -euo pipefail
dir="${1:?directory for the two programs}"
mkdir -p "$dir"; dir="$(cd "$dir" && pwd)"
fetch() { # name, commit
    if [ ! -d "$dir/src/$1" ]; then
        git init -q "$dir/src/$1"
        git -C "$dir/src/$1" fetch -q --depth 1 "https://github.com/free5gc/$1.git" "$2"
        git -C "$dir/src/$1" -c advice.detachedHead=false checkout -q FETCH_HEAD
    fi
    [ "$(git -C "$dir/src/$1" rev-parse HEAD)" = "$2" ] || { echo "$1 is not at $2"; exit 1; }
}
fetch tngf a088506fd5f0cffb1f89118a84302c59e5962e15
fetch tngfue 4e8ad0720fac894858a07ba34d88a2be26ad3a44
mkdir -p "$dir/cache"
docker run --rm -u "$(id -u):$(id -g)" -e HOME=/tmp -e GOCACHE=/w/cache/build -e GOMODCACHE=/w/cache/modules -e CGO_ENABLED=0 \
    -v "$dir:/w" golang:1.26 sh -c 'cd /w/src/tngf && go build -o /w/tngf ./cmd'
# The phone's code is older than the compiler: what were warnings are errors now.
docker run --rm -e DEBIAN_FRONTEND=noninteractive -e OWNER="$(id -u):$(id -g)" -v "$dir:/w" \
    -e CFLAGS="-MMD -O2 -g -std=gnu17 -w -Wno-error=implicit-function-declaration -Wno-error=int-conversion -Wno-error=incompatible-pointer-types -Wno-error=return-mismatch" \
    ubuntu:26.04 sh -c '
    { apt-get update && apt-get install -y --no-install-recommends make gcc libc6-dev pkg-config libssl-dev \
        libdbus-1-dev libnl-3-dev libnl-genl-3-dev libnl-route-3-dev &&
      make -C /w/src/tngfue/wpa_supplicant -j4 wpa_supplicant; } > /w/phone-build.log 2>&1; status=$?
    chown -R "$OWNER" /w/src/tngfue /w/phone-build.log; exit $status' || { tail -20 "$dir/phone-build.log"; exit 1; }
cp "$dir/src/tngfue/wpa_supplicant/wpa_supplicant" "$dir/tngfue"
ls -l "$dir/tngf" "$dir/tngfue"
