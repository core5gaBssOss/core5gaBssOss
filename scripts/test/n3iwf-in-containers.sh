#!/usr/bin/env bash
# Gap NWA-01 of ADR-0860: a phone without a 3GPP radio, over an untrusted network. The phone is
# free5GC's, built from its own sources (Apache-2.0) and not part of this repository; the N3IWF is ours
# (ADR-0887), or free5GC's with GATEWAY=free5gc; the IPsec is the Linux kernel's. The phone registers, gets a PDU session and has traffic both ways, all
# of it encrypted between the phone and the N3IWF; then its access breaks, shortly and for long.
#
#   scripts/test/build-n3iwf-peers.sh <directory>          # needs Docker and the internet
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management n3iwf
#   scripts/test/n3iwf-in-containers.sh <build directory> <directory of the peers> [output dir]
set -euo pipefail
# shellcheck disable=SC2034 # for the sourced script
charging=1 phone=0 radio=0
peers="$(cd "$2" && pwd)"
gateway="${GATEWAY:-own}"
for p in n3iwf n3iwue; do [ -x "$peers/$p" ] || { echo "no $p in $peers"; exit 2; }; done
imsi="imsi-999700000000001"
change_configs() {
    # This phone can do NEA0 only: IPsec encrypts its messages.
    python3 - "$out" "$core" <<'EOF'
import json, sys
p = sys.argv[1] + "/amf.json"
c = json.load(open(p))
c["nas_security"]["ciphering_priority"].append("NEA0")
json.dump(c, open(p, "w"), indent=1)
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"

n3iwf=$ran
docker run -d --init --name "$id-ue" --network "$id" --cap-add NET_ADMIN --cap-add NET_RAW \
    --sysctl net.ipv4.conf.all.rp_filter=0 -v "$peers:/peers:ro" -v "$out:/out" "$image" sleep infinity >/dev/null
trap 'docker rm -f "$id-ue" >/dev/null 2>&1 || true; cleanup' EXIT
ue=$(ip_of ue)
openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj "/CN=n3iwf.test" -addext "subjectAltName=DNS:n3iwf.test" \
    -keyout "$out/n3iwf.key" -out "$out/n3iwf.pem" 2>/dev/null
if [ "$gateway" = own ]; then
    # What this phone offers, and nothing else: AES-CBC, HMAC-SHA1, group 14.
    python3 - "$out" "$core" "$n3iwf" "$src/config/n3iwf.json" <<'EOF'
import json, sys
_, out, core, own, path = sys.argv
c = json.load(open(path))
c.update(n3iwf_id=135, node_name="n3iwf-test", amf_hosts=[core], ike_address=own, n3_address=own,
         ike_identity="n3iwf.test", narrow_traffic_selectors=True, gre_protocol_type=True, certificate_path="/out/n3iwf.pem", private_key_path="/out/n3iwf.key",
         supported_areas=[{"tac": "000001", "slices": [{"sst": 1, "sd": "000001"}]}],
         ike_algorithms={"encryption": ["aes256-cbc"], "integrity": ["sha1"], "prf": ["sha1"], "groups": ["modp2048"]},
         esp_algorithms={"encryption": ["aes256-cbc"], "integrity": ["sha1"]},
         inner_network="10.0.0.0/24", max_phones=200, liveness_seconds=10, retransmissions=2)
json.dump(c, open(out + "/n3iwf.json", "w"), indent=1)
EOF
fi
cat > "$out/n3iwf.yaml" <<EOF
info: {version: 1.0.5}
configuration:
  n3iwfInformation:
    globalN3IWFID: {plmnID: {mcc: "999", mnc: "70"}, n3iwfID: 135}
    name: n3iwf-test
    supportedTAList:
      - tac: "000001"
        broadcastPlmnList:
          - plmnID: {mcc: "999", mnc: "70"}
            taiSliceSupportList: [{snssai: {sst: 1, sd: "000001"}}]
  amfSCTPAddresses: [{ip: ["$core"], port: 38412}]
  nasTcpPort: 20000
  ikeBindAddress: $n3iwf
  ipSecTunnelAddress: 10.0.0.1
  ueIpAddressRange: 10.0.0.0/24
  xfrmInterfaceName: xfrmi
  xfrmInterfaceID: 1
  n3iwfGtpBindAddress: $n3iwf
  fqdn: n3iwf.test
  privateKey: /out/n3iwf.key
  certificateAuthority: /out/n3iwf.pem
  certificate: /out/n3iwf.pem
  livenessCheck: {enable: true, transFreq: 25s, maxRetryTimes: 3}
logger: {enable: true, level: debug, reportCaller: false}
EOF
# The N3IWF probes the phone 25 s after its registration, then gives it up 6 s later. This version of
# the phone does not know the probe and would not answer it on a good access either, so the long break
# starts before that. To the core it is the release for a lost phone in both cases.
cat > "$out/n3ue.yaml" <<EOF
info: {version: 1.0.1, description: phone}
configuration:
  N3IWFInformation: {IPSecIfaceAddr: $n3iwf, IPsecInnerAddr: 10.0.0.1}
  N3UEInformation:
    IMSI: {PLMNID: {MCC: "999", MNC: "70"}, MSIN: "0000000001"}
    AMFID: "010041"
    IPSecIfaceName: eth0
    IPSecIfaceAddr: $ue
    DnIPAddr:
    XfrmiId: 1
    XfrmiName: ipsec
    GreIfaceName: gretun
    IkeSaSPI: 0x000000000006f708
    IPSecSA3gppControlPlaneSPI: 0x00000002
    SmPolicy: # this phone crashes with a single session (security.go, BuildEAP5GANParameters)
      - {DNN: internet, SNSSAI: {SST: 1, SD: "000001"}}
      - {DNN: ims, SNSSAI: {SST: 1, SD: "000001"}}
    Security:
      K: 465b5ce8b199b49faa5f0a2ee238a6bc
      RAND: 23553cbe9637a89d218ae64dae47bf35
      SQN: "000000000001"
      AMF: b9b9
      OP: cdc202d5123e20f62b6d676ac72cb318
      OPC: cd63cb71954a9f4e48a5994e37a02baf
logger: {N3UE: {debugLevel: debug, ReportCaller: false}}
EOF
if [ "$gateway" = own ]; then
    docker cp -q "$build/nfs/n3iwf/n3iwf" "$id-ran:/usr/local/bin/n3iwf"
    docker exec -d "$id-ran" sh -c 'N3IWF_CONFIG_FILE=/out/n3iwf.json exec n3iwf > /out/n3iwf.log 2>&1'
else
    docker cp -q "$peers/n3iwf" "$id-ran:/usr/local/bin/n3iwf"
    docker exec -d "$id-ran" sh -c 'cd /tmp && exec n3iwf -c /out/n3iwf.yaml > /out/n3iwf.log 2>&1'
fi
wait_for 20 "$out/amf.log" 'N3IWF 0087: untrusted non-3GPP access'
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"

start_phone() { # run number
    # This phone takes its keys from the SQN in its settings, not from the one in AUTN, and does not
    # check AUTN: it gets the number the UDM uses next. It reads its settings from a fixed place.
    local sqn
    sqn=$(docker exec "$id-pg" psql -U udr -h 127.0.0.1 -p 5437 -tA -c \
        "SELECT data->'sequenceNumber'->>'sqn' FROM udr_authentication_subscription WHERE ue_id = '$imsi'")
    sed "s/SQN: .*/SQN: \"$sqn\"/" "$out/n3ue.yaml" > "$out/n3ue-$1.yaml"
    docker exec "$id-ue" sh -c "mkdir -p /tmp/config && cp /out/n3ue-$1.yaml /tmp/config/n3ue.yaml"
    docker exec -d "$id-ue" sh -c "cd /tmp && exec /peers/n3iwue > /out/ue-$1.log 2>&1"
    wait_for 30 "$out/ue-$1.log" 'PduSession Created'
    ue_ip=$(sed -nE 's/.*PDU Address: ([0-9.]+).*/\1/p' "$out/ue-$1.log" | tail -1)
    echo "phone $1: $ue_ip"
}
stop_phone() {
    docker exec "$id-ue" sh -c 'pkill -9 n3iwue; for i in $(ip -o link | grep -oE "(gretun|ipsec)[-a-z0-9]*" | sort -u); do ip link del $i; done; ip xfrm state flush; ip xfrm policy flush' 2>/dev/null || true
}
phone() { docker exec "$id-ue" "$@"; }
tunnel() { phone ip -o -4 addr show | awk -v ip="$ue_ip" '$4 ~ "^" ip "/" {print $2; exit}'; }
both_ways() { # name
    local dev; dev=$(tunnel)
    phone ping -q -c 50 -i 0.02 -W 2 -I "$dev" "$dn" > "$out/$1-up.txt" || fail "$1: the phone does not reach the data network"
    docker exec "$id-dn" ping -q -c 50 -i 0.02 -W 2 "$ue_ip" > "$out/$1-down.txt" || fail "$1: the data network does not reach the phone"
    grep -L ' 0% packet loss' "$out/$1-up.txt" "$out/$1-down.txt" | grep . && fail "$1: packets lost"
    for way in up down; do
        local reverse=(); [ $way = down ] && reverse=(-R)
        phone timeout 20 iperf3 -c "$dn" --bind-dev "$dev" -u -b 10M -t 2 -l 1000 -J "${reverse[@]}" > "$out/$1-$way.json" ||
            fail "$1 $way: $(grep error "$out/$1-$way.json")"
        python3 - "$1 $way" "$out/$1-$way.json" <<'EOF'
import json, sys
end = json.load(open(sys.argv[2]))["end"]["sum"]
print(f"{sys.argv[1]}: {end['packets'] - end['lost_packets']} of {end['packets']} packets, 1000 octets each")
sys.exit(end["lost_packets"] > 0)
EOF
    done || fail "$1: packets lost"
}
access() { # on or off: everything between the phone and the N3IWF
    if [ "$1" = off ]; then phone iptables -I INPUT -i eth0 -j DROP; phone iptables -I OUTPUT -o eth0 -j DROP
    else phone iptables -F; fi
}
docker exec -d "$id-dn" iperf3 -s
started=$(cdrs "SELECT NOW()")

echo "== registration and a PDU session over the N3IWF"
docker exec -d "$id-ran" sh -c 'exec tcpdump -i eth0 -n -B 16384 -w /out/access.pcap host '"$ue"' > /out/tcpdump.log 2>&1'
start_phone 1
both_ways first
sleep 1; docker exec "$id-ran" pkill tcpdump; sleep 0.3
grep "packets dropped by kernel" "$out/tcpdump.log" | grep -v "^0 " && fail "the capture is not complete"
# What is on the wire between the phone and the N3IWF: IKE and ESP, nothing else of the phone's.
clear=$(docker exec "$id-ran" tcpdump -n -r /out/access.pcap 'not esp and not udp port 500 and not udp port 4500 and not arp' 2>/dev/null | grep -c . || true)
esp=$(docker exec "$id-ran" tcpdump -n -r /out/access.pcap esp 2>/dev/null | grep -c . || true)
echo "between phone and N3IWF: $esp ESP packets, $clear others"
[ "$esp" -gt 5000 ] && [ "$clear" = 0 ] || fail "traffic outside of IPsec"

echo "== the access is away for 3 s, the N3IWF waits longer"
access off; sleep 3; access on
both_ways short-break
[ "$(count "$out/amf.log" 'UEContextReleaseRequest for')" = 0 ] || fail "released too early"

echo "== the access is away until the N3IWF gives the phone up, then the phone comes back"
access off
wait_for 30 "$out/amf.log" 'user plane of PDU session 1 of SUPI .* deactivated'
docker exec "$id-dn" ping -c 1 -W 1 "$ue_ip" > /dev/null || true # nobody can page this phone
stop_phone; access on
start_phone 2
both_ways back
[ "$(count "$out/amf.log" 'encode_paging|sent Paging')" = 0 ] || fail "a phone without a radio was paged"

echo "== the bill"
# Two sessions: the first ended when the phone registered anew, the second is ended by a third
# registration. Each one's charging records must have what the UPF counted for it.
stop_phone
start_phone 3
for teid in 0x1 0x2; do wait_for 10 "$out/upf.log" "Session Deletion for TEID $teid "; done
counted=$(sed -nE 's/.*Session Deletion for TEID 0x[12] reporting final usage: ([0-9]+) octets.*/\1/p' "$out/upf.log" | awk '{s += $1} END {print s}')
sleep 1
for _ in $(seq 50); do
    billed=$(cdrs "SELECT COALESCE(SUM(used_total_volume), 0) FROM chf_cdr.cdr WHERE rating_group = 1
        AND subscriber_identifier = '$imsi' AND recorded_at >= '$started'")
    [ "$billed" = "$counted" ] && break
    sleep 0.2
done
echo "counted by the UPF $counted octets, in the charging records $billed"
[ "$counted" -gt 15000000 ] && [ "$billed" = "$counted" ] || fail "the charging records differ from the usage report"
echo "PASS: registered over the N3IWF, traffic both ways, back after a break  logs: $out"
