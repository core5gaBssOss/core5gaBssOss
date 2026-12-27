#!/usr/bin/env bash
# Cases 3 and 4 of docs/BENCHMARK_METHOD.md: data through the user plane. A fresh start with 1 or 10 phones, then TCP and UDP,
# each down and up, one after the other. Every phone has its own iperf3 pair.
#   traffic.sh <ours|free5gc> <as for run.sh> <UERANSIM build> <phones> <output directory>
# SECONDS_EACH (60), UDP_MBIT (300, all phones together).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
system=$1 phones=$4 out=$(realpath -m "$5") each=${SECONDS_EACH:-60} udp=${UDP_MBIT:-300}
image=${BENCH_IMAGE:-5gc-idle-phone-test:26.04}
[ "$system" = ours ] && n=ours5bench || n=f5bench
trap '"$here/$system-down.sh"' EXIT
HOLD=1 "$here/run.sh" "$system" "$2" "$3" "$phones" "$out"
[ "$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["session"]["done"])' "$out/figures.json")" = "$phones" ] ||
    { echo "FAIL: the phones are not all connected"; exit 1; }

docker run -d --init --name "$n-dn" --network "$n" --cap-add NET_ADMIN "$image" sleep infinity >/dev/null
ip_of() { docker inspect -f '{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}' "$n-$1"; }
dn=$(ip_of dn)
# Ours routes the phones' addresses; free5GC's UPF hides them behind its own (its upf-iptables.sh).
[ "$system" = ours ] && docker exec "$n-dn" ip route add 10.45.0.0/16 via "$(ip_of upf)"
mapfile -t addresses < <(grep -oE 'uesimtun[0-9]+, [0-9.]+' "$out/ue.log" | grep -oE '[0-9.]+$')
[ "${#addresses[@]}" = "$phones" ] || { echo "FAIL: ${#addresses[@]} addresses"; exit 1; }
for i in "${!addresses[@]}"; do docker exec -d "$n-dn" iperf3 -s -p $((5201 + i)); done
sleep 1
docker exec "$n-ran" ping -c 3 -W 2 -I "${addresses[0]}" "$dn" > "$out/ping.txt" || { echo "FAIL: no way to the data network"; exit 1; }

cpu() { # microseconds of the user plane's container; of the whole machine, all kernel work included
    local id; id=$(docker inspect -f '{{.Id}}' "$n-upf")
    awk '/^usage_usec/ {printf "%s ", $2}' "/sys/fs/cgroup/system.slice/docker-$id.scope/cpu.stat"
    awk -v hz="$(getconf CLK_TCK)" '/^cpu / {print ($2 + $3 + $4 + $7 + $8) * 1000000 / hz}' /proc/stat
}
flow() { # name, iperf3 arguments
    local name=$1; shift
    cpu > "$out/$name.cpu"
    for i in "${!addresses[@]}"; do
        timeout $((each + 15)) docker exec "$n-ran" timeout $((each + 10)) iperf3 --connect-timeout 5000 -c "$dn" -B "${addresses[$i]}" -p $((5201 + i)) -t "$each" -J "$@" > "$out/$name-$i.json" 2> "$out/$name-$i.err" &
    done
    wait
    cpu >> "$out/$name.cpu"
    sleep 3
}
flow tcp-down -R
flow tcp-up
flow udp-down -R -u -l 1300 -b "$((udp / phones))M"
flow udp-up -u -l 1300 -b "$((udp / phones))M"
python3 "$here/traffic_figures.py" "$out"
