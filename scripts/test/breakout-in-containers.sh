#!/usr/bin/env bash
# Gap SLI-03 of ADR-0860 (ADR-0878) with UERANSIM's phone and gNB: a central UPF, and a local UPF near
# the gNB where the traffic of one server leaves. Two servers, one behind each UPF, count the phone's
# octets themselves (iptables), and the bill has to have the same figures, each flow once.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management
#   scripts/test/breakout-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
phone=0 charging=1 smf_port=7779
export DATA_MB="${DATA_MB:-1}" # small grants, so that both UPFs report and get new quota
change_configs() {
    docker run -d --init --name "$id-local" --network "$id" --cap-add NET_ADMIN -v "$out:/out" \
        "$image" sleep infinity >/dev/null
    local_server=$(ip_of local)
    python3 - "$out" "$local_server" <<'EOF'
import json, re, sys
out, server = sys.argv[1:]
def edit(name, change):
    c = json.load(open(f"{out}/{name}")); change(c); json.dump(c, open(f"{out}/{name}", "w"), indent=1)
ue = open(f"{out}/ue.yaml").read() # one session: the test counts sessions and their octets
ue, n = re.subn(r"  - type: 'IPv4'\n    apn: 'ims'\n.*?(?=\nconfigured-nssai)", "", ue, flags=re.S)
assert n == 1
open(f"{out}/ue.yaml", "w").write(ue)
# Small grants at a high rate: half of one lasts until the CHF's answer to the usage report is there (ADR-0891).
edit("smf.json", lambda c: c.update(upf_heartbeat_seconds=3, quota_threshold_percent=50))
edit("pcf.json", lambda c: c["dnn_policy_decisions"].append({"dnn": "internet", "smPolicyDecision": {
    "pccRules": {"near": {"pccRuleId": "near", "precedence": 20, "flowInfos": [
        {"flowDescription": f"permit out ip from {server} to assigned", "flowDirection": "BIDIRECTIONAL"}],
        "refQosData": ["qos-near"], "refChgData": ["chg-near"], "refTcData": ["tc-near"]}},
    "qosDecs": {"qos-near": {"qosId": "qos-near", "5qi": 8, "arp": {
        "priorityLevel": 8, "preemptCap": "NOT_PREEMPT", "preemptVuln": "PREEMPTABLE"}}},
    "chgDecs": {"chg-near": {"chgId": "chg-near", "ratingGroup": 2, "online": True, "meteringMethod": "VOLUME"}},
    "traffContDecs": {"tc-near": {"tcId": "tc-near", "routeToLocs": [{"dnai": "site-1", "routeProfId": "n6"}]}}}}))
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
trap 'docker rm -f "$id-upf2" "$id-local" >/dev/null 2>&1 || true; cleanup' EXIT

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
c.update(advertised_ipv4=address, priority=10, # after the central one, for a session's anchor
         served_slices=[{"sNssai": {"sst": 1, "sd": "000001"}, "dnns": ["internet"], "dnais": ["site-1"]}])
json.dump(c, open(f"{out}/upf2.json", "w"), indent=1)
EOF
docker exec -d -e UPF_CONFIG_FILE=/out/upf2.json "$id-upf2" sh -c "exec '$build/nfs/upf/upf' > /out/upf2.log 2>&1"
wait_for 20 "$out/upf2.log" 'registered with NRF \(HTTP 20[01]\)'
wait_for 30 "$out/smf.log" "PFCP Sx Association established with UPF at $upf2 "

started=$(cdrs "SELECT NOW()")
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"
docker exec "$id-local" ip route add 10.45.0.0/16 via "$upf2"
for server in dn local; do
    # No bundles of TCP segments: iptables would count the headers of a bundle once.
    docker exec "$id-$server" ip link set eth0 gso_max_segs 1
    docker exec "$id-$server" sh -c "iptables -A INPUT -s 10.45.0.0/16 && iptables -A OUTPUT -d 10.45.0.0/16"
    docker exec -d "$id-$server" iperf3 -s
done
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1'
wait_for 30 "$out/ue.log" 'TUN interface\[uesimtun0.*is up'
wait_for 5 "$out/smf.log" "uplink classifier at UPF $upf2, 1 flow"
phone_ip() { docker exec "$id-ran" ip -4 -o addr show uesimtun0 | grep -oE '10\.45\.[0-9.]+' | head -1; }
ping_from_phone() { docker exec "$id-ran" ping -c 3 -W 2 -I uesimtun0 "$1" > "$out/ping-$2.txt" || fail "$2: no traffic"; }
ping_from_phone "$dn" central
ping_from_phone "$local_server" near
echo "both paths answer: the central server over N9, the near one at the local UPF"

echo "== both at the same time, up and down"
transfer() { # server, name, iperf3 arguments
    docker exec "$id-ran" iperf3 -c "$1" -B "$(phone_ip)" -b 25M -n 4M "${@:3}" > "$out/iperf-$2.txt" 2>&1 || fail "$2: iperf3"
}
for way in "" -R; do
    # shellcheck disable=SC2086
    { transfer "$dn" "central$way" $way & a=$!; transfer "$local_server" "near$way" $way & b=$!; wait "$a"; wait "$b"; }
done
grep -hE 'receiver' "$out"/iperf-*.txt

echo "== an idle phone, called from both sides"
gnb_name=$(docker exec "$id-ran" /ransim/nr-cli --dump | grep -v imsi | head -1)
for server in dn local; do
    idles=$(count "$out/ue.log" 'CM-IDLE')
    gnb_ue=$(docker exec "$id-ran" /ransim/nr-cli "$gnb_name" -e ue-list | grep -oE 'ue-id: [0-9]+' | grep -oE '[0-9]+' | tail -1)
    docker exec "$id-ran" /ransim/nr-cli "$gnb_name" -e "ue-release $gnb_ue" >/dev/null
    for _ in $(seq 50); do [ "$(count "$out/ue.log" 'CM-IDLE')" -gt "$idles" ] && break; sleep 0.1; done
    [ "$(count "$out/ue.log" 'CM-IDLE')" -gt "$idles" ] || fail "the phone did not go idle"
    docker exec "$id-$server" ping -c 5 -i 0.2 -W 3 "$(phone_ip)" > "$out/ping-idle-$server.txt" || fail "$server: the idle phone does not answer"
    grep -q ' 5 received' "$out/ping-idle-$server.txt" || fail "$server: packets for the idle phone are lost"
done
echo "woken from both sides, no packet lost"

echo "== the bill"
sessions=$(count "$out/ue.log" 'TUN interface\[.*is up')
docker exec "$id-ran" /ransim/nr-cli imsi-999700000000001 -e 'ps-release 1' >/dev/null
# What a server saw of the phone, in IP packets, the way a UPF counts.
seen() { docker exec "$id-$1" iptables -vnxL | awk '/10\.45\.0\.0/ {n += $2} END {print n + 0}'; }
wait_for 15 "$out/upf.log" 'reporting final usage'; wait_for 15 "$out/upf2.log" 'reporting SDF URR'
central=$(sed -nE 's/.*reporting final usage: ([0-9]+) octets.*/\1/p' "$out/upf.log")
near=$(sed -nE 's/.*reporting SDF URR [0-9]+: ([0-9]+) octets.*/\1/p' "$out/upf2.log")
echo "central server: $(seen dn) octets, central UPF: $central"
echo "near server: $(seen local) octets, local UPF: $near"
[ "$central" = "$(seen dn)" ] && [ "$near" = "$(seen local)" ] || fail "a UPF did not count what the server saw"
[ "$central" -gt 8000000 ] && [ "$near" -gt 8000000 ] || fail "too little traffic"
for _ in $(seq 50); do # the CHF writes one record for the Release, with the sum of its rating groups
    read -r charged rows < <(cdrs "SELECT COALESCE(SUM(used_total_volume), 0), COUNT(*) FROM chf_cdr.cdr
        WHERE subscriber_identifier = 'imsi-999700000000001' AND recorded_at >= '$started' AND operation = 'Release'")
    [ "$rows" -gt 0 ] && break
    sleep 0.2
done
echo "Release charging record: $charged octets"
[ "$charged" = $((central + near)) ] || fail "charged is not what both UPFs counted"

wait_session() { # seconds: one more than `sessions`
    for _ in $(seq $(($1 * 5))); do [ "$(count "$out/ue.log" 'TUN interface\[.*is up')" -gt "$sessions" ] && return 0; sleep 0.2; done
    fail "the phone has no session after $1 s"
}
wait_session 30
[ "$(count "$out/smf.log" 'uplink classifier at UPF')" = 2 ] || fail "the second session has no uplink classifier"

echo "== 10 Mbit/s for the session, both paths together (TS 23.501 5.7.1.8)"
context=smctx-2 # the SMF numbers them; the first session is released
status=$(docker exec "$id-core" curl -s -o /out/notify.txt -w '%{http_code}' --http2 --cacert "$home/certs/ca/ca.crt" \
    --cert "$home/certs/hello-nf/cert.pem" --key "$home/certs/hello-nf/key.pem" -H 'content-type: application/json' \
    -d "{\"resourceUri\": \"https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies/x\", \"smPolicyDecision\": {\"sessRules\":
        {\"r\": {\"sessRuleId\": \"r\", \"authSessAmbr\": {\"uplink\": \"10 Mbps\", \"downlink\": \"10 Mbps\"}}}}}" \
    "https://127.0.0.1:$smf_port/nsmf-pdusession/v1/sm-contexts/$context/pcf-notify/update")
[ "$status" = 204 ] || fail "the SMF answers $status to the PCF's notification"
[ "$(count "$out/smf.log" 'UPF accepted QER 1 re-authorisation.*ul=10000 kbps dl=10000 kbps')" = 2 ] ||
    fail "not both UPFs have the new speed"
for way in "" -R; do # each path is offered 10 Mbit/s; without the first 2 s, as the UPF allows a burst of 1 s
    for server in "$dn" "$local_server"; do
        docker exec "$id-ran" iperf3 -c "$server" -B "$(phone_ip)" -u -b 10M -l 1200 -O 2 -t 3 -f k $way > "$out/limit-$server$way.txt" 2>&1 &
    done
    wait
    kbps=$(cat "$out/limit-$dn$way.txt" "$out/limit-$local_server$way.txt" | awk '/receiver/ {for (i = 2; i <= NF; i++) if ($i == "Kbits/sec") n += $(i - 1)} END {print int(n)}')
    echo "${way:-up}: $kbps kbit/s of 20000 arrive"
    [ "$kbps" -gt 7000 ] && [ "$kbps" -lt 10200 ] || fail "the speed limit is not kept"
done

echo "== the local UPF stops answering"
sessions=$(count "$out/ue.log" 'TUN interface\[.*is up')
lost=$(date +%s.%N)
docker pause "$id-upf2" >/dev/null
wait_session 50
echo "the phone has its session again after $(python3 -c "import time; print(round(time.time() - $lost, 1))") s"
docker exec "$id-local" ip route replace 10.45.0.0/16 via "$core"
ping_from_phone "$dn" central-without-local
ping_from_phone "$local_server" near-without-local
echo "PASS: both paths carry traffic, each flow is counted once  logs: $out"
