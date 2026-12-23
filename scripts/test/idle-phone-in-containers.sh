#!/usr/bin/env bash
# ADR-0863, gap NET-03 of ADR-0860: a phone goes idle, a packet from the data network wakes it.
# Real NRF, UDR, UDM, AUSF, PCF, AMF, SMF and UPF in one container, UERANSIM's gNB and phone in a
# second, a data-network host in a third, on a Docker network of their own. No program on the host
# gets a capability. UERANSIM is not part of this repository: build it apart and name its directory.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf
#   scripts/test/idle-phone-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
src="$(cd "$(dirname "$0")/../.." && pwd)"
build="$(cd "$1" && pwd)"
ransim="$(cd "$2" && pwd)"
for p in nr-gnb nr-ue nr-cli; do [ -x "$ransim/$p" ] || { echo "no $p in $ransim"; exit 2; }; done
out="${3:-$(mktemp -d)}"
mkdir -p "$out"
out="$(cd "$out" && pwd)"
home="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$build/CMakeCache.txt")" # paths compiled in
id="idle-phone-$$"
image=5gc-idle-phone-test:26.04

cleanup() {
    docker rm -f "$id-dn" "$id-ran" "$id-valkey" "$id-pg" "$id-core" >/dev/null 2>&1 || true
    docker network rm "$id" >/dev/null 2>&1 || true
}
trap cleanup EXIT
fail() { echo "FAIL: $*"; echo "logs: $out"; exit 1; }
wait_for() { # seconds, file, pattern
    for _ in $(seq $(($1 * 5))); do grep -qE "$3" "$2" 2>/dev/null && return 0; sleep 0.2; done
    fail "no '$3' in $(basename "$2") after $1 s"
}
count() { grep -cE "$2" "$1" || true; }

docker build -q -t "$image" - >/dev/null <<'EOD'
FROM ubuntu:26.04
RUN apt-get update && apt-get install -y --no-install-recommends \
    libbpf1 libelf1t64 libcap2 libsctp1 libxml2-16 iproute2 iptables iputils-ping iperf3 tcpdump \
    && rm -rf /var/lib/apt/lists/* \
    && mkdir -p /etc/iproute2 && { cp -n /usr/share/iproute2/rt_tables /etc/iproute2/ || true; }
EOD

docker network create "$id" >/dev/null
docker run -d --init --name "$id-core" --network "$id" \
    --cap-add NET_ADMIN --cap-add SYS_ADMIN --cap-add DAC_OVERRIDE --cap-add BPF --cap-add PERFMON \
    --security-opt apparmor=unconfined --device /dev/net/tun \
    -v "$home:$home:ro" -v "$build/nfs:$build/nfs:ro" -v "$build/libs:$build/libs:ro" -v "$out:/out" \
    "$image" sleep infinity >/dev/null
docker run -d --name "$id-pg" --network "container:$id-core" -e PGPORT=5437 \
    -e POSTGRES_USER=udr -e POSTGRES_PASSWORD=udr -e POSTGRES_DB=udr \
    -v "$src/nfs/udr/schema.postgres.sql:/docker-entrypoint-initdb.d/schema.sql:ro" \
    postgres:16-alpine >/dev/null
docker run -d --name "$id-valkey" --network "container:$id-core" valkey/valkey:8-alpine >/dev/null
# No IPv6 at the phone: its own router solicitations would wake it, and the test would prove nothing.
docker run -d --init --name "$id-ran" --network "$id" --cap-add NET_ADMIN --device /dev/net/tun \
    --sysctl net.ipv6.conf.default.disable_ipv6=1 --sysctl net.ipv6.conf.all.disable_ipv6=1 \
    -v "$ransim:/ransim:ro" -v "$out:/out" "$image" sleep infinity >/dev/null
docker run -d --init --name "$id-dn" --network "$id" --cap-add NET_ADMIN -v "$out:/out" \
    "$image" sleep infinity >/dev/null
ip_of() { docker inspect -f '{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}' "$id-$1"; }
core=$(ip_of core); ran=$(ip_of ran); dn=$(ip_of dn)

sed "s/\"ngap_bind_address\": *\"[^\"]*\"/\"ngap_bind_address\": \"$core\"/" "$home/config/amf.json" \
    > "$out/amf.json"
sed "s/\"advertised_ipv4\": *\"auto\"/\"advertised_ipv4\": \"$core\"/" "$home/config/upf.json" > "$out/upf.json"
sed "s/\"pfcp_advertised_ipv4\": *\"auto\"/\"pfcp_advertised_ipv4\": \"$core\"/" "$home/config/smf.json" \
    > "$out/smf.json"
sed -E "s/^(linkIp|ngapIp|gtpIp): *[0-9.]+/\1: $ran/; s/address: 127\.0\.0\.5/address: $core/" \
    "$src/simulators/ransim/config/gnb.yaml" > "$out/gnb.yaml"
sed "s/^  - 127\.0\.0\.1/  - $ran/" "$src/simulators/ransim/config/ue.yaml" > "$out/ue.yaml"

for _ in $(seq 100); do
    docker exec "$id-pg" psql -U udr -h 127.0.0.1 -p 5437 -c 'select 1' >/dev/null 2>&1 && break
    sleep 0.2
done
start_nf() {
    docker exec -d -e AMF_CONFIG_FILE=/out/amf.json -e UPF_CONFIG_FILE=/out/upf.json \
        -e SMF_CONFIG_FILE=/out/smf.json "$id-core" \
        sh -c "exec '$build/nfs/$1/$1' > /out/$1.log 2>&1"
}
start_nf nrf; wait_for 20 "$out/nrf.log" 'starting'
for nf in udr udm ausf pcf upf smf amf; do start_nf $nf; done
for nf in udr udm ausf pcf upf smf amf; do wait_for 20 "$out/$nf.log" 'registered with NRF \(HTTP 20[01]\)'; done
wait_for 30 "$out/smf.log" 'PFCP Sx Association established'

docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1'
wait_for 30 "$out/ue.log" 'TUN interface\[uesimtun0.*is up'
ue_ip=$(grep -oE 'uesimtun0, [0-9.]+' "$out/ue.log" | head -1 | grep -oE '[0-9.]+$')
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"
echo "phone $ue_ip, core $core, gNB $ran, data network $dn"

docker exec "$id-ran" ping -c 3 -W 2 -I uesimtun0 "$dn" > "$out/ping-up.txt" || fail "the phone cannot reach the data network"
docker exec "$id-dn" ping -c 3 -W 2 "$ue_ip" > "$out/ping-down.txt" || fail "the data network cannot reach the connected phone"
echo "connected: both directions answer"

gnb() { docker exec "$id-ran" /ransim/nr-cli "$gnb_name" -e "$1"; }
gnb_name=$(docker exec "$id-ran" /ransim/nr-cli --dump | grep -v imsi | head -1)
[ -n "$gnb_name" ] || fail "nr-cli does not see the gNB"
for round in 1 2 3; do
    gnb_ue=$(gnb ue-list | grep -oE 'ue-id: [0-9]+' | grep -oE '[0-9]+' | head -1) || true
    paged=$(count "$out/amf.log" 'answered paging')
    [ -n "$gnb_ue" ] || fail "round $round: the gNB has no UE to release"
    idles=$(count "$out/ue.log" 'CM-IDLE')
    gnb "ue-release $gnb_ue" >/dev/null
    for _ in $(seq 50); do [ "$(count "$out/ue.log" 'CM-IDLE')" -gt "$idles" ] && break; sleep 0.1; done
    [ "$(count "$out/ue.log" 'CM-IDLE')" -gt "$idles" ] || fail "round $round: the phone did not go idle"
    sleep 1
    [ "$(tail -n 1 "$out/ue.log" | grep -c 'CM-IDLE')" = 1 ] || fail "round $round: the phone did not stay idle"
    # Five packets, 0.2 s apart, starting while the phone is idle: all five must be answered.
    docker exec "$id-dn" ping -c 5 -i 0.2 -W 5 "$ue_ip" > "$out/ping-idle-$round.txt" || true
    grep -E 'packets transmitted|rtt' "$out/ping-idle-$round.txt" | sed "s/^/round $round: /"
    grep -q '5 packets transmitted, 5 received' "$out/ping-idle-$round.txt" || fail "round $round: packets lost"
    [ "$(count "$out/amf.log" 'answered paging')" -gt "$paged" ] || fail "round $round: not woken by paging"
    grep -q 'DUP' "$out/ping-idle-$round.txt" && fail "round $round: a packet came twice"
done
echo "PASS  logs: $out"
