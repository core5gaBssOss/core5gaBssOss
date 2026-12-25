#!/usr/bin/env bash
# One run of the comparison of docs/BENCHMARK_METHOD.md: a fresh start, memory at rest, N phones register at
# once and each sets up one session as soon as it is registered, memory again. figures.py reads the figures from the phones' own log.
#   run.sh <ours|free5gc> <Release build | folder of free5gc-prepare.py> <UERANSIM build> <phones> <output directory>
# SESSIONS=0: only registrations (case 1). WITH_UPF=0: also no user plane at free5GC. HOLD=1: everything stays up afterwards (for traffic.sh).
set -euo pipefail
here=$(cd "$(dirname "$0")" && pwd)
system=$1 from=$2 ransim=$(cd "$3" && pwd) phones=$4 out=$(realpath -m "$5")
if [ "$system" = free5gc ] && [ "${WITH_UPF:-1}" = 0 ]; then SESSIONS=0; fi
image=${BENCH_IMAGE:-5gc-idle-phone-test:26.04}
fail() { echo "FAIL: $*"; exit 1; }
[ ! -e "$out/ue.log" ] || fail "$out has a run already"
mkdir -p "$out"
case $system in
ours) n=ours5bench profile=(999 70 000001 imsi-999700000000001 465B5CE8B199B49FAA5F0A2EE238A6BC OP CDC202D5123E20F62B6D676AC72CB318 B9B9) ;;
free5gc) n=f5bench profile=(208 93 010203 imsi-208930000000001 8baf473f2f8fd09487cccbd7097c6862 OPC 8e27b6af0e692e750f32667a3b14605d 8000) ;;
*) fail "ours or free5gc" ;;
esac
"$here/$system-down.sh"
[ "${HOLD:-0}" = 1 ] || trap '"$here/$system-down.sh"' EXIT
"$here/$system-up.sh" "$from" "$phones" "$out"

ip_of() { docker inspect -f '{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}' "$n-$1"; }
docker run -d --init --name "$n-ran" --network $n --cap-add NET_ADMIN --device /dev/net/tun \
    --sysctl net.ipv6.conf.default.disable_ipv6=1 --sysctl net.ipv6.conf.all.disable_ipv6=1 \
    -v "$ransim:/ransim:ro" -v "$out:/out" "$image" sleep infinity >/dev/null
python3 "$here/phones.py" "$here/../../../simulators/ransim/config" "$out" "$(ip_of ran)" "$(ip_of amf)" "${SESSIONS:-1}" "${profile[@]}"

memory() { docker ps -q --filter "name=^/$n-" | xargs docker stats --no-stream --format '{{.Name}} {{.MemUsage}}' | sort > "$out/memory-$1.txt"; }
busy() { # per cent of the whole machine over one second
    python3 -c "
import time
def read(): v = list(map(int, open('/proc/stat').readline().split()[1:9])); return sum(v), v[3] + v[4]
a = read(); time.sleep(1); b = read()
print(round(100 * (1 - (b[1] - a[1]) / (b[0] - a[0])), 1))"
}
sleep 5
memory rest
docker exec -d "$n-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
for _ in $(seq 100); do grep -q "NG Setup procedure is successful" "$out/gnb.log" 2>/dev/null && break; sleep 0.2; done
grep -q "NG Setup procedure is successful" "$out/gnb.log" || fail "no NG set-up"
for _ in $(seq 20); do load=$(busy); python3 -c "import sys; sys.exit(not $load <= 5)" && break; done
echo "$load" > "$out/busy-before.txt"
if pgrep -f Runner.Worker >/dev/null; then echo "a CI job runs on this machine" > "$out/invalid.txt"; fi

docker exec -d "$n-ran" sh -c "exec /ransim/nr-ue -c /out/ue.yaml -n $phones > /out/ue.log 2>&1"
reached() { for _ in $(seq 300); do [ "$(grep -c "$1" "$out/ue.log" 2>/dev/null)" -ge "$phones" ] && return 0; sleep 0.2; done; return 0; }
reached 'Initial Registration is successful'
[ "${SESSIONS:-1}" = 0 ] || reached 'PDU Session establishment is successful'
sleep 5
memory after
for c in $(docker ps -aq --filter "name=^/$n-"); do docker inspect -f '{{.Name}} {{.Config.Image}} {{.Image}} running={{.State.Running}} restarts={{.RestartCount}}' "$c"; done | sort > "$out/programs.txt"
if [ "$system" = free5gc ]; then for c in $(docker ps -a --filter "name=^/$n-" --format '{{.Names}}'); do docker logs "$c" > "$out/$c.log" 2>&1; done; fi
python3 "$here/figures.py" "$out" "$phones" | tee "$out/figures.txt"
