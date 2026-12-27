#!/usr/bin/env bash
# ADR-0922 (N16a) with UERANSIM's phone and gNB: the SMF of the data network serves another tracking
# area, so an I-SMF with a UPF near the phone passes the session on to it. Traffic goes through both
# UPFs, the phone goes idle and is woken, and the end of the session reaches both SMFs.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf nssf
#   scripts/test/i-smf-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
phone=0
change_configs() {
    python3 - "$out" <<'EOD'
import json, sys
out = sys.argv[1]
def edit(source, target, **changes):
    c = json.load(open(f"{out}/{source}")); c.update(changes); json.dump(c, open(f"{out}/{target}", "w"), indent=1)
slice1 = {"sst": 1, "sd": "000001"}
def area(tac): return [{"plmnId": {"mcc": "999", "mnc": "70"}, "tac": tac}]
def serves(*dnns): return [{"sNssai": slice1, "dnns": dnns}]
edit("amf.json", "amf.json", smf_selection="nrf")
edit("upf.json", "upf.json", served_slices=serves("internet", "ims"), served_tais=area("0000ff"))
edit("smf.json", "smf2.json", port=7879, self_base_url="https://127.0.0.1:7879", pfcp_bind_port=8807,
     metrics_bind_address="0.0.0.0:9566", state_name="i-smf",
     served_slices=serves("local"), served_tais=area("000001"))
edit("smf.json", "smf.json", served_slices=serves("internet", "ims"), served_tais=area("0000ff"))
EOD
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
trap 'docker rm -f "$id-upf2" >/dev/null 2>&1 || true; cleanup' EXIT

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
c = json.load(open(f"{out}/upf.json"))
c["advertised_ipv4"] = address
c["served_slices"][0]["dnns"] = ["local"]
c["served_tais"][0]["tac"] = "000001"
json.dump(c, open(f"{out}/upf2.json", "w"), indent=1)
EOF
docker exec -d -e UPF_CONFIG_FILE=/out/upf2.json "$id-upf2" sh -c "exec '$build/nfs/upf/upf' > /out/upf2.log 2>&1"
wait_for 20 "$out/upf2.log" 'registered with NRF \(HTTP 20[01]\)'
start_nf nssf; wait_for 20 "$out/nssf.log" 'registered with NRF \(HTTP 20[01]\)'
docker exec -d -e SMF_CONFIG_FILE=/out/smf2.json "$id-core" sh -c "exec '$build/nfs/smf/smf' > /out/smf2.log 2>&1"
wait_for 20 "$out/smf2.log" 'registered with NRF \(HTTP 20[01]\)'
wait_for 30 "$out/smf2.log" "PFCP Sx Association established with UPF at $upf2 "

docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1'
wait_for 30 "$out/ue.log" 'TUN interface\[uesimtun[0-9]+, 10\.45\..*is up'
ue_ip=$(grep -oE 'uesimtun[0-9]+, 10\.45\.[0-9.]+' "$out/ue.log" | head -1 | grep -oE '[0-9.]+$')
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"
received_at_upf2() { docker exec "$id-upf2" cat /sys/class/net/eth0/statistics/rx_packets; }

before=$(received_at_upf2)
docker exec "$id-ran" ping -c 20 -i 0.05 -W 2 -I "$(data_if)" "$dn" > "$out/ping-up.txt" || true
docker exec "$id-dn" ping -c 20 -i 0.05 -W 2 "$ue_ip" > "$out/ping-down.txt" || true
for way in up down; do
    grep -q '20 packets transmitted, 20 received' "$out/ping-$way.txt" || fail "packets lost, see $out/ping-$way.txt"
done
through=$(($(received_at_upf2) - before))
[ "$through" -ge 80 ] || fail "only $through packets came to the UPF near the phone"
echo "phone $ue_ip: both directions answer, $through packets through the UPF near the phone"
docker exec "$id-ran" ping -c 3 -s 1372 -W 2 -I "$(data_if)" "$dn" > "$out/ping-large.txt" ||
    fail "a packet of 1400 octets does not pass"

gnb_name=$(docker exec "$id-ran" /ransim/nr-cli --dump | grep -v imsi | head -1)
gnb_ue=$(docker exec "$id-ran" /ransim/nr-cli "$gnb_name" -e ue-list | grep -oE 'ue-id: [0-9]+' | grep -oE '[0-9]+' | head -1)
paged=$(count "$out/amf.log" 'answered paging')
docker exec "$id-ran" /ransim/nr-cli "$gnb_name" -e "ue-release $gnb_ue" >/dev/null
sleep 1.5
[ "$(grep -oE 'CM-(IDLE|CONNECTED)' "$out/ue.log" | tail -1)" = CM-IDLE ] || fail "the phone did not go idle"
docker exec "$id-dn" ping -c 5 -i 0.2 -W 5 "$ue_ip" > "$out/ping-idle.txt" || true
grep -q '5 packets transmitted, 5 received' "$out/ping-idle.txt" || fail "packets for the idle phone lost"
[ "$(count "$out/amf.log" 'answered paging')" -gt "$paged" ] || fail "not woken by paging"
echo "idle: woken by a packet from the data network, none of 5 lost"

docker exec "$id-ran" /ransim/nr-cli imsi-999700000000001 -e 'ps-release-all' >/dev/null
for log in upf upf2; do wait_for 20 "$out/$log.log" 'Sx Session Deletion processed'; done
echo "PASS: a session through an I-SMF and its UPF, its end reaches both UPFs  logs: $out"
