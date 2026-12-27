#!/usr/bin/env bash
# ADR-0929 (N19, TS 23.501 5.8.2.13) with two UERANSIM phones in a 5G VN group: first each at a UPF
# of its own, then, after one UPF is lost, both at one. The group has nothing on N6.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf
#   scripts/test/vn-group-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
phone=0
change_configs() {
    python3 - "$out" <<'EOF'
import json, re, sys
out = sys.argv[1]
def edit(name, change):
    c = json.load(open(f"{out}/{name}")); change(c); json.dump(c, open(f"{out}/{name}", "w"), indent=1)
# The phones' data network is the group's.
edit("smf.json", lambda c: c.update(upf_heartbeat_seconds=3, vn_groups=[
    {"network_instance": "plant-1", "dnn": "internet", "snssai": {"sst": 1, "sd": "000001"}, "n6": False}]))
ue = open(f"{out}/ue.yaml").read() # one session: the test counts sessions
ue, n = re.subn(r"  - type: 'IPv4'\n    apn: 'ims'\n.*?(?=\nconfigured-nssai)", "", ue, flags=re.S)
assert n == 1
open(f"{out}/ue.yaml", "w").write(ue)
second, n = re.subn("999700000000001", "999700000000002", ue)
assert n > 0
open(f"{out}/ue2.yaml", "w").write(second)
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
trap 'docker rm -f "$id-upf2" "$id-ran2" >/dev/null 2>&1 || true; cleanup' EXIT

docker run -d --init --name "$id-upf2" --network "$id" \
    --cap-add NET_ADMIN --cap-add SYS_ADMIN --cap-add DAC_OVERRIDE --cap-add BPF --cap-add PERFMON \
    --security-opt apparmor=unconfined --device /dev/net/tun \
    -v "$home:$home:ro" -v "$build/nfs:$build/nfs:ro" -v "$build/libs:$build/libs:ro" -v "$out:/out" \
    "$image" sleep infinity >/dev/null
upf2=$(ip_of upf2)
# Its programs reach the NRF at 127.0.0.1, the name in the lab's certificates.
docker exec -d "$id-upf2" python3 -c "
import socket, threading
def pump(a, b):
    try:
        while (d := a.recv(65536)): b.sendall(d)
    except OSError: pass
    finally: b.close()
s = socket.create_server(('127.0.0.1', 7777))
while True:
    a, _ = s.accept(); b = socket.create_connection(('$core', 7777))
    for x, y in ((a, b), (b, a)): threading.Thread(target=pump, args=(x, y), daemon=True).start()"
python3 - "$out" "$upf2" <<'EOF'
import json, sys
out, address = sys.argv[1:]
c = json.load(open(f"{out}/upf.json")); c.update(advertised_ipv4=address)
json.dump(c, open(f"{out}/upf2.json", "w"), indent=1)
EOF
docker exec -d -e UPF_CONFIG_FILE=/out/upf2.json "$id-upf2" sh -c "exec '$build/nfs/upf/upf' > /out/upf2.log 2>&1"
wait_for 20 "$out/upf2.log" 'registered with NRF \(HTTP 20[01]\)'
wait_for 30 "$out/smf.log" "PFCP Sx Association established with UPF at $upf2 "
# What arrives at the second UPF from the first: N19 only.
docker exec "$id-upf2" iptables -A INPUT -s "$core" -p udp --dport 2152

docker run -d --init --name "$id-ran2" --network "$id" --cap-add NET_ADMIN --device /dev/net/tun "${ipv6_ran[@]}" \
    -v "$ransim:/ransim:ro" -v "$out:/out" "$image" sleep infinity >/dev/null
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1'
wait_for 30 "$out/ue.log" 'TUN interface\[uesimtun0.*is up'
docker exec -d "$id-ran2" sh -c 'exec /ransim/nr-ue -c /out/ue2.yaml > /out/ue2.log 2>&1'
wait_for 30 "$out/ue2.log" 'TUN interface\[uesimtun0.*is up'
address_of() { docker exec "$id-$1" ip -4 -o addr show uesimtun0 | grep -oE '10\.45\.[0-9.]+' | head -1; }
wait_for 10 "$out/upf.log" '5G VN group session .* 1 member\(s\) at other UPFs'
wait_for 10 "$out/upf2.log" '5G VN group session .* 1 member\(s\) at other UPFs'

echo "== two phones at two UPFs"
one=$(address_of ran) two=$(address_of ran2)
between() { # name: both phones call each other
    docker exec "$id-ran" ping -c 5 -i 0.2 -W 2 -I uesimtun0 "$two" > "$out/ping-$1.txt" || fail "$1: no way from the first phone to the second"
    docker exec "$id-ran2" ping -c 5 -i 0.2 -W 2 -I uesimtun0 "$one" > "$out/ping-$1-back.txt" || fail "$1: no way from the second phone to the first"
    grep -q ' 5 received' "$out/ping-$1.txt" && grep -q ' 5 received' "$out/ping-$1-back.txt" || fail "$1: packets are lost"
}
between n19
n19=$(docker exec "$id-upf2" iptables -vnxL INPUT | awk '/dpt:2152/ {print $1; exit}')
[ "$n19" = 10 ] || fail "$n19 packets came over N19, not the 10 of the two pings"
docker exec -d "$id-ran2" iperf3 -s
docker exec "$id-ran" iperf3 -c "$two" -B "$one" -b 25M -n 4M > "$out/iperf.txt" 2>&1 || fail "iperf3 between the phones"
grep receiver "$out/iperf.txt"
echo "the phones reach each other over N19"

echo "== nobody else"
if docker exec "$id-ran" ping -c 2 -W 1 -I uesimtun0 "$dn" > "$out/ping-out.txt"; then fail "a phone of the group reaches the data network"; fi
if docker exec "$id-dn" ping -c 2 -W 1 "$one" > "$out/ping-in.txt"; then fail "the data network reaches a phone of the group"; fi
echo "no way out to the data network, and none in"

echo "== the second phone is idle"
gnb_name=$(docker exec "$id-ran" /ransim/nr-cli --dump | grep -v imsi | head -1)
gnb_ue=$(docker exec "$id-ran" /ransim/nr-cli "$gnb_name" -e ue-list | grep -oE 'ue-id: [0-9]+' | grep -oE '[0-9]+' | sort -n | tail -1)
idles=$(count "$out/ue2.log" 'CM-IDLE')
docker exec "$id-ran" /ransim/nr-cli "$gnb_name" -e "ue-release $gnb_ue" >/dev/null
for _ in $(seq 50); do [ "$(count "$out/ue2.log" 'CM-IDLE')" -gt "$idles" ] && break; sleep 0.1; done
[ "$(count "$out/ue2.log" 'CM-IDLE')" -gt "$idles" ] || fail "the phone did not go idle"
docker exec "$id-ran" ping -c 5 -i 0.2 -W 3 -I uesimtun0 "$two" > "$out/ping-idle.txt" || fail "the idle phone does not answer"
grep -q ' 5 received' "$out/ping-idle.txt" || fail "packets for the idle phone are lost"
echo "the other phone wakes it, no packet lost"

echo "== the second UPF is lost"
lost=$(date +%s.%N)
docker pause "$id-upf2" >/dev/null
for log in ue ue2; do # whichever phone was there
    [ "$(count "$out/$log.log" 'TUN interface\[.*is up')" = 1 ] || fail "more than one session before the loss"
done
for _ in $(seq 250); do [ $(($(count "$out/ue.log" 'TUN interface\[.*is up') + $(count "$out/ue2.log" 'TUN interface\[.*is up'))) -gt 2 ] && break; sleep 0.2; done
[ $(($(count "$out/ue.log" 'TUN interface\[.*is up') + $(count "$out/ue2.log" 'TUN interface\[.*is up'))) = 3 ] || fail "no new session after 50 s"
wait_for 10 "$out/upf.log" '5G VN group session .* 0 member\(s\) at other UPFs'
one=$(address_of ran) two=$(address_of ran2)
between local
echo "both phones are at the first UPF after $(python3 -c "import time; print(round(time.time() - $lost, 1))") s, and reach each other there"
echo "PASS: a 5G VN group over N19 and at one UPF, closed to everybody else  logs: $out"
