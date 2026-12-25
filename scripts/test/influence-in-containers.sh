#!/usr/bin/env bash
# Gap SBI-02 of ADR-0860 (ADR-0883) with UERANSIM's phone and gNB: an application function asks the NEF
# that the traffic with its server leaves at a UPF near it, while numbered packets go both ways. For one
# phone the NEF finds the PCF at the BSF; for any phone the request goes over the UDR. The path changes
# during the session and back again, for an idle phone when it wakes up, and for a new session at once.
# Lost, doubled and late packets are counted, and the bill has what the servers saw, once.
# indirect=1 in the environment: everything over the SCP, and the NEF does not know where the BSF is.
# It needs the new uplink tunnel of github.com/core5gaBssOss/UERANSIM.
#
#   cmake --build build --target nrf scp udr udm ausf pcf amf smf upf bsf nef chf product-catalog balance-management
#   scripts/test/influence-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
phone=0 charging=1
export DATA_MB="${DATA_MB:-1}" # small grants, so that both UPFs report and get new quota
change_configs() {
    docker run -d --init --name "$id-local" --network "$id" --cap-add NET_ADMIN -v "$out:/out" \
        "$image" sleep infinity >/dev/null
    [ "${indirect:-0}" = 0 ] || sed -i 's#"bsf_base_url": "[^"]*"#"bsf_base_url": "https://127.0.0.1:7791"#' "$out/nef.json"
    python3 - "$out" <<'EOF'
import json, re, sys
out = sys.argv[1]
ue = open(f"{out}/ue.yaml").read() # one session: the test counts sessions and their octets
ue, n = re.subn(r"  - type: 'IPv4'\n    apn: 'ims'\n.*?(?=\nconfigured-nssai)", "", ue, flags=re.S)
assert n == 1
open(f"{out}/ue.yaml", "w").write(ue)
# Small grants at a high rate: half of one lasts until the CHF's answer to the usage report is there (ADR-0891).
smf = json.load(open(f"{out}/smf.json"))
smf["quota_threshold_percent"] = 50
json.dump(smf, open(f"{out}/smf.json", "w"), indent=1)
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
upf2=$(ip_of upf2) near=$(ip_of local)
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
start_nf bsf; start_nf nef
for nf in upf2 bsf nef; do wait_for 20 "$out/$nf.log" 'registered with NRF \(HTTP 20[01]\)'; done
wait_for 30 "$out/smf.log" "PFCP Sx Association established with UPF at $upf2 "

started=$(cdrs "SELECT NOW()")
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"
replies_through() { docker exec "$id-local" ip route replace 10.45.0.0/16 via "$1"; }
replies_through "$core"
for server in dn local; do
    docker exec "$id-$server" sh -c "iptables -A INPUT -s 10.45.0.0/16 && iptables -A OUTPUT -d 10.45.0.0/16"
done
for c in ran local; do docker cp -q "$src/scripts/test/udp_stream.py" "$id-$c:/udp_stream.py"; done
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1'
wait_for 30 "$out/ue.log" 'TUN interface\[uesimtun0.*is up'
phone() { docker exec "$id-ran" "$@"; }
phone_ip() { phone ip -4 -o addr show uesimtun0 | grep -oE '10\.45\.[0-9.]+' | head -1; }
ping_from_phone() { phone ping -c 3 -W 2 -I uesimtun0 "$1" > "$out/ping-$2.txt" || fail "$2: no traffic"; }
ping_from_phone "$dn" central; ping_from_phone "$near" near
[ "$(count "$out/smf.log" 'uplink classifier at UPF')" = 0 ] || fail "a classifier before anybody asked"

# The application function's requests, with a token of the NRF.
http() { # method, URL, curl arguments; sets $status, the answer is in $out/answer.txt
    status=$(docker exec "$id-core" curl -s -o /out/answer.txt -D /out/headers.txt -w '%{http_code}' --http2 -X "$1" \
        --cacert "$home/certs/ca/ca.crt" --cert "$home/certs/smf/cert.pem" --key "$home/certs/smf/key.pem" "$2" "${@:3}")
}
consumer=$(python3 -c 'import uuid; print(uuid.uuid4())')
http PUT "https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/$consumer" -H 'content-type: application/json' \
    -d "{\"nfInstanceId\": \"$consumer\", \"nfType\": \"SMF\", \"nfStatus\": \"REGISTERED\", \"ipv4Addresses\": [\"127.0.0.1\"]}"
http POST https://127.0.0.1:7777/oauth2/token -d "grant_type=client_credentials&nfInstanceId=$consumer&nfType=SMF&targetNfType=NEF&scope=nnef-eventexposure"
[ "$status" = 200 ] || fail "no token: $status"
token=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["access_token"])' "$out/answer.txt")
nef() { # expected status, method, path below the AF, JSON
    local type=application/json
    [ "$2" = PATCH ] && type=application/merge-patch+json
    http "$2" "https://127.0.0.1:7790/3gpp-traffic-influence/v1/edge-app/subscriptions$3" \
        -H "authorization: Bearer $token" -H "content-type: $type" ${4:+-d "$4"}
    [ "$status" = "$1" ] || fail "the NEF answers $status to $2, not $1: $(cat "$out/answer.txt")"
}
subscription_id() { tr -d '\r' < "$out/headers.txt" | sed -nE 's#^location: .*/([^/]+)$#/\1#p'; }
filters() { echo "[{\"flowId\": 1, \"flowDescriptions\": [\"permit out $1 from $near to assigned\"]}]"; }
routes='[{"dnai": "site-1", "routeProfId": "n6"}]'
slice='"dnn": "internet", "snssai": {"sst": 1, "sd": "000001"}'

rate=1000 seconds=6 octets=1000
packets=$((rate * seconds))
# Numbered packets both ways between the phone and the near server, and a command after 2 s.
during() { # name, command
    docker exec "$id-local" python3 /udp_stream.py receive "$near" 5400 "$packets" > "$out/$1-up.json" & local a=$!
    phone python3 /udp_stream.py receive "$(phone_ip)" 5400 "$packets" > "$out/$1-down.json" & local b=$!
    sleep 0.3
    phone python3 /udp_stream.py send "$(phone_ip)" "$near" 5400 "$packets" "$rate" "$octets" &
    docker exec "$id-local" python3 /udp_stream.py send "$near" "$(phone_ip)" 5400 "$packets" "$rate" "$octets" &
    sleep 2
    "${@:2}"
    wait $a $b
    for way in up down; do
        echo "$1, $way: $(cat "$out/$1-$way.json")"
        # A flow that is replaced ends first: for a few milliseconds the near UPF has no rule for what
        # comes from its server.
        python3 -c 'import json, sys; r = json.load(open(sys.argv[1])); sys.exit(r["lost"] > int(sys.argv[2]) or r["twice"] > 0)' \
            "$out/$1-$way.json" "$([ "$1-$way" = narrower-down ] && echo 10 || echo 0)" || fail "$1, $way: packets lost or doubled"
    done
}
at_near_upf() { sed -nE 's/.*reporting SDF URR [0-9]+: ([0-9]+) octets.*/\1/p' "$out/upf2.log" | tail -1; }
seen() { docker exec "$id-$1" iptables -vnxL | awk '/10\.45\.0\.0/ {n += $2} END {print n + 0}'; }

echo "== for one phone, by its address: NEF, BSF, PCF, SMF, both UPFs and the gNB"
nef 403 POST "" "{\"afServiceId\": \"edge\", \"ipv4Addr\": \"$(phone_ip)\", $slice, \"trafficFilters\": $(filters ip),
    \"trafficRoutes\": [{\"dnai\": \"elsewhere\", \"routeProfId\": \"n6\"}]}"
echo "a location that the operator does not allow: 403"
near_for_one() {
    nef 201 POST "" "{\"afServiceId\": \"edge\", \"ipv4Addr\": \"$(phone_ip)\", $slice, \"trafficFilters\": $(filters ip),
        \"trafficRoutes\": $routes}"
    one=$(subscription_id)
    wait_for 5 "$out/gnb.log" 'New uplink tunnel for UE'
    wait_for 5 "$out/smf.log" 'new SDF QoS flow\(s\) installed'
    sleep 1; replies_through "$upf2" # the server near the phone uses the shorter way too
}
during there near_for_one
wait_for 1 "$out/nef.log" 'the BSF says the PCF of UE address'
[ "$(count "$out/smf.log" "uplink classifier at UPF $upf2, 1 flow")" = 1 ] || fail "no classifier"

echo "== the filter changes, the path does not"
narrower() {
    nef 200 PATCH "$one" "{\"trafficFilters\": $(filters 17)}"
    wait_for 5 "$out/smf.log" 'sent via the AMF -- 1 new QoS flow\(s\), 1 released'
}
during narrower narrower
[ "$(count "$out/smf.log" 'uplink classifier at UPF')" = 1 ] || fail "the classifier was made again"
[ "$(count "$out/upf2.log" 'SDF PDR 1[0-9] \(uplink')" = 2 ] || fail "the new flow has no uplink rule at the near UPF"

echo "== the request ends, the traffic takes the central way again"
back() {
    replies_through "$core"
    nef 204 DELETE "$one"
    wait_for 5 "$out/smf.log" 'no uplink classifier any more'
}
during back back
[ "$(count "$out/gnb.log" 'New uplink tunnel for UE')" = 2 ] || fail "the gNB was not told"

echo "== for any phone, over the UDR, while this one is idle"
gnb_name=$(phone /ransim/nr-cli --dump | grep -v imsi | head -1)
gnb_ue=$(phone /ransim/nr-cli "$gnb_name" -e ue-list | grep -oE 'ue-id: [0-9]+' | grep -oE '[0-9]+' | tail -1)
phone /ransim/nr-cli "$gnb_name" -e "ue-release $gnb_ue" >/dev/null
wait_for 10 "$out/ue.log" 'CM-IDLE'
sleep 1
nef 201 POST "" "{\"afServiceId\": \"edge\", \"anyUeInd\": true, $slice, \"trafficFilters\": $(filters ip), \"trafficRoutes\": $routes}"
all=$(subscription_id)
wait_for 10 "$out/smf.log" 'PCC rules for smContextRef .* wait: the UE is idle'
ping_from_phone "$dn" woken

for _ in $(seq 25); do [ "$(count "$out/smf.log" 'uplink classifier at UPF')" = 2 ] && break; sleep 0.2; done
[ "$(count "$out/smf.log" 'uplink classifier at UPF')" = 2 ] || fail "nothing changed when the phone woke up"
sleep 0.5; replies_through "$upf2"
during any true

echo "== the bill of the session"
sessions=$(count "$out/ue.log" 'TUN interface\[.*is up')
phone /ransim/nr-cli imsi-999700000000001 -e 'ps-release 1' >/dev/null
wait_for 15 "$out/upf.log" 'reporting final usage'; wait_for 15 "$out/upf2.log" 'reporting SDF URR'
lost=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["lost"])' "$out/narrower-down.json")
servers=$(($(seen dn) + $(seen local) - lost * (octets + 28))) # with the IP and UDP headers
echo "near UPF, last flow: $(at_near_upf) octets; both servers, without the $lost lost packets: $servers octets"
for _ in $(seq 50); do
    read -r charged rows < <(cdrs "SELECT COALESCE(SUM(used_total_volume), 0), COUNT(*) FROM chf_cdr.cdr
        WHERE subscriber_identifier = 'imsi-999700000000001' AND recorded_at >= '$started' AND operation = 'Release'")
    [ "$rows" -gt 0 ] && break
    sleep 0.2
done
echo "Release charging record: $charged octets"
[ "$charged" = "$servers" ] || fail "charged is not what the servers saw"

echo "== a new session has the near way from the start"
for _ in $(seq 150); do [ "$(count "$out/ue.log" 'TUN interface\[.*is up')" -gt "$sessions" ] && break; sleep 0.2; done
[ "$(count "$out/smf.log" 'uplink classifier at UPF')" = 3 ] || fail "the second session has no uplink classifier"
ping_from_phone "$dn" second-central; ping_from_phone "$near" second-near
replies_through "$core"
during gone nef 204 DELETE "$all"
wait_for 5 "$out/smf.log" 'no uplink classifier any more'
[ "$(count "$out/smf.log" 'no uplink classifier any more')" = 2 ] || fail "the second session kept its classifier"
if [ "$indirect" = 1 ]; then
    relayed=$(docker exec "$id-core" curl -s http://127.0.0.1:9479/metrics | awk '/^scp_relayed_total/ {n += $NF} END {print n + 0}')
    echo "relayed by the SCP: $relayed requests"
    [ "$relayed" -gt 50 ] || fail "the requests did not go through the SCP"
fi
echo "PASS: the application's request changes the path during the session, nothing is lost  logs: $out"
