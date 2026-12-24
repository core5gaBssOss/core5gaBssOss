#!/usr/bin/env bash
# Three rounds of the registrations and sessions of docs/BENCHMARK_METHOD.md, the systems by turns.
#   rounds.sh <Release build> <free5gc-prepare.py folder http> <the same https> <UERANSIM build> <results directory>
# A run that does not count is kept as <name>-invalid-<n> and done again, at most 5 times.
# WITH_UPF=0: free5GC without its user plane, so without sessions.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
build=$1 http=$2 https=$3 ransim=$4 results=$5
once() { # name, sessions, arguments of run.sh
    local to="$results/$1" sessions=$2; shift 2
    [ ! -e "$to/figures.json" ] || return 0
    for attempt in 1 2 3 4 5; do
        SESSIONS=$sessions "$here/run.sh" "$@" "$ransim" 100 "$to" || true
        grep -q '"valid": true' "$to/figures.json" 2>/dev/null && return 0
        mv "$to" "$to-invalid-$attempt"
    done
    echo "$to: no valid run"
}
for round in 1 2 3; do
    for sessions in 0 1; do
        name=$([ $sessions = 1 ] && echo session || echo register)
        once "$name-ours-$round" $sessions ours "$build"
        [ "$sessions" = 1 ] && [ "${WITH_UPF:-1}" = 0 ] && continue
        once "$name-free5gc-http-$round" $sessions free5gc "$http"
        once "$name-free5gc-https-$round" $sessions free5gc "$https"
    done
done
echo "rounds done"
