#!/usr/bin/env bash
# Three rounds of cases 3 and 4 of docs/BENCHMARK_METHOD.md (traffic.sh), the systems by turns, 1 phone and then 10.
#   traffic-rounds.sh <Release build> <free5gc-prepare.py folder http> <the same https> <UERANSIM build> <results directory>
# A run that ends with an error is kept as <name>-invalid-<n> and done again, at most 3 times.
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
build=$1 http=$2 https=$3 ransim=$4 results=$5
mkdir -p "$results"
once() { # name, system, its build or folder, phones
    local to="$results/$1"
    [ ! -e "$to/done" ] || return 0
    for attempt in 1 2 3; do
        "$here/traffic.sh" "$2" "$3" "$ransim" "$4" "$to" > "$results/$1.log" 2>&1 && touch "$to/done" && return 0
        mv "$to" "$to-invalid-$attempt"
        mv "$results/$1.log" "$to-invalid-$attempt/run.log"
    done
    echo "$to: no valid run"
}
for round in 1 2 3; do
    for phones in 1 10; do
        once "traffic$phones-ours-$round" ours "$build" "$phones"
        once "traffic$phones-free5gc-http-$round" free5gc "$http" "$phones"
        once "traffic$phones-free5gc-https-$round" free5gc "$https" "$phones"
    done
done
echo "rounds done"
