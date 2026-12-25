#!/usr/bin/env bash
# Gap NWA-02 of ADR-0860: a phone on trusted Wi-Fi. The phone is free5GC's, built from its own
# sources and not part of this repository; the TNGF is ours (ADR-0887), or free5GC's with GATEWAY=free5gc; the access points are hostapd, the radio is the
# Linux kernel's simulated one. The phone signs on to the Wi-Fi with its 5G subscription (EAP-5G, the
# Wi-Fi key comes from the core's), registers, gets a PDU session and has traffic both ways; then its
# access point goes away and it comes back at another one of the same network.
#
#   sudo modprobe mac80211_hwsim radios=0                 # once after each start of the machine
#   scripts/test/build-tngf-peers.sh <directory>          # needs Docker and the internet
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management tngf
#   scripts/test/tngf-in-containers.sh <build directory> <directory of the peers> [output dir]
set -euo pipefail
# shellcheck disable=SC2034 # for the sourced script
charging=1 phone=0 radio=0
peers="$(cd "$2" && pwd)"
gateway="${GATEWAY:-own}"
for p in tngf tngfue; do [ -x "$peers/$p" ] || { echo "no $p in $peers"; exit 2; }; done
[ -d /sys/module/mac80211_hwsim ] || { echo "no simulated Wi-Fi: sudo modprobe mac80211_hwsim radios=0"; exit 2; }
imsi="imsi-999700000000001"
ssid=core5g-trusted
change_configs() {
    # This phone can do NEA0 only, IPsec protects its messages; and it asks for slice 1-010203.
    python3 - "$out" <<'EOF'
import json, sys
p = sys.argv[1] + "/amf.json"
c = json.load(open(p))
c["nas_security"]["ciphering_priority"].append("NEA0")
c["supported_slices"] = [{"sst": 1, "sd": "010203"}]
json.dump(c, open(p, "w"), indent=1)
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
docker exec "$id-pg" psql -q -v ON_ERROR_STOP=1 -U udr -h 127.0.0.1 -p 5437 -c "UPDATE udr_provisioned_data
    SET am_data = replace(am_data::text, '\"000001\"', '\"010203\"')::jsonb,
        sm_data = replace(sm_data::text, '\"000001\"', '\"010203\"')::jsonb WHERE ue_id = '$imsi'"

tngf=$ran
docker build -q -t 5gc-trusted-access-test:26.04 - >/dev/null <<EOD
FROM $image
RUN apt-get update && apt-get install -y --no-install-recommends hostapd iw libssl3t64 libdbus-1-3 \
    libnl-3-200 libnl-genl-3-200 libnl-route-3-200 && rm -rf /var/lib/apt/lists/*
EOD
trap 'docker rm -f "$id-ue" "$id-ap" >/dev/null 2>&1 || true; cleanup' EXIT
docker run -d --init --name "$id-ap" --network "$id" --cap-add NET_ADMIN --cap-add NET_RAW \
    --sysctl net.ipv4.ip_forward=1 --sysctl net.ipv4.conf.all.rp_filter=0 -v "$src/scripts/test:/scripts:ro" -v "$out:/out" \
    5gc-trusted-access-test:26.04 sleep infinity >/dev/null
# The phone has the Wi-Fi and nothing else.
docker run -d --name "$id-ue" --network none --pid "container:$id-ap" --cap-add NET_ADMIN --cap-add NET_RAW \
    --sysctl net.ipv4.conf.all.rp_filter=0 --sysctl net.ipv4.conf.default.rp_filter=0 \
    -v "$peers:/peers:ro" -v "$out:/out" 5gc-trusted-access-test:26.04 sh -c 'echo $$ > /out/ue.pid; exec sleep infinity' >/dev/null
phone() { docker exec "$id-ue" "$@"; }
ap() { docker exec "$id-ap" "$@"; }
wait_for 10 "$out/ue.pid" '[0-9]'

echo "== a Wi-Fi network of two access points"
ap python3 /scripts/hwsim-radio.py 3
mapfile -t radios < <(ap sh -c 'ls -d /sys/class/ieee80211/*' | xargs -n1 basename | sort -V)
[ "${#radios[@]}" = 3 ] || fail "radios: ${radios[*]}"
interface_of() { ap ls "/sys/class/ieee80211/$1/device/net"; }
for n in 1 2; do
    old=$(interface_of "${radios[$n]}")
    ap sh -c "ip link set $old down; ip link set $old name ap$n; ip addr add 192.168.5$n.1/24 dev ap$n"
    cat > "$out/ap$n.conf" <<EOF
interface=ap$n
driver=nl80211
ssid=$ssid
hw_mode=g
channel=$((n * 5 - 4))
ieee8021x=1
wpa=2
wpa_key_mgmt=WPA-EAP
rsn_pairwise=CCMP
own_ip_addr=$(ip_of ap)
nas_identifier=ap$n
auth_server_addr=$tngf
auth_server_port=1812
auth_server_shared_secret=for-this-test-only
EOF
done
wlan=$(interface_of "${radios[0]}")
ap iw phy "${radios[0]}" set netns "$(cat "$out/ue.pid")"
phone sh -c "ip link set $wlan down; ip link set $wlan name wlan0"
start_ap() { ap sh -c "exec hostapd -t /out/ap$1.conf > /out/ap$1.log 2>&1 &"; wait_for 10 "$out/ap$1.log" 'AP-ENABLED'; }
start_ap 1

openssl req -x509 -newkey rsa:2048 -nodes -days 2 -subj "/CN=tngf.test" -addext "subjectAltName=DNS:tngf.test" \
    -keyout "$out/tngf.key" -out "$out/tngf.pem" 2>/dev/null
cat > "$out/tngf.yaml" <<EOF
info: {version: 1.0.3}
configuration:
  TNGFInformation:
    GlobalTNGFID: {PLMNID: {MCC: "999", MNC: "70"}, TNGFID: 135}
    Name: tngf-test
    SupportedTAList:
      - TAC: "000001"
        BroadcastPLMNList:
          - PLMNID: {MCC: "999", MNC: "70"}
            TAISliceSupportList: [{SNSSAI: {SST: "1", SD: "010203"}}]
  AMFSCTPAddresses: [{IP: ["$core"], Port: 38412}]
  NASTCPPort: 20000
  IKEBindAddress: $tngf
  RadiusBindAddress: $tngf
  IPSecInterfaceAddress: 10.0.0.1
  IPSecTunnelAddress: 10.0.0.1
  UEIPAddressRange: 10.0.0.0/24
  XFRMInterfaceName: xfrmi
  XFRMInterfaceID: 1
  GTPBindAddress: $tngf
  FQDN: tngf.test
  PrivateKey: /out/tngf.key
  CertificateAuthority: /out/tngf.pem
  Certificate: /out/tngf.pem
  RadiusSecret: for-this-test-only
logger: {enable: true, level: debug, reportCaller: false}
EOF
if [ "$gateway" = own ]; then
    # This phone offers HMAC-SHA1 and group 14 only.
    python3 - "$out" "$core" "$tngf" "$(ip_of ap)" "$src/config/tngf.json" <<'EOF'
import json, sys
_, out, core, own, ap, path = sys.argv
c = json.load(open(path))
c.update(tngf_id=135, node_name="tngf-test", amf_hosts=[core], ike_address=own, n3_address=own,
         ike_identity="tngf.test", narrow_traffic_selectors=True, gre_protocol_type=True,
         radius_bind_address=own, access_points=[{"address": ap, "secret_path": "/out/radius-secret"}],
         supported_areas=[{"tac": "000001", "slices": [{"sst": 1, "sd": "010203"}]}],
         ike_algorithms={"encryption": ["null"], "integrity": ["sha1"], "prf": ["sha1"], "groups": ["modp2048"]},
         esp_algorithms={"encryption": ["null"], "integrity": ["sha1"]},
         inner_network="10.0.0.0/24", max_phones=200, liveness_seconds=10, retransmissions=2)
json.dump(c, open(out + "/tngf.json", "w"), indent=1)
open(out + "/radius-secret", "w").write("for-this-test-only\n")
EOF
    docker cp -q "$build/nfs/tngf/tngf" "$id-ran:/usr/local/bin/tngf"
    start_tngf='TNGF_CONFIG_FILE=/out/tngf.json exec tngf > /out/tngf.log 2>&1'
else
    docker cp -q "$peers/tngf" "$id-ran:/usr/local/bin/tngf"
    start_tngf='cd /tmp && exec tngf -c /out/tngf.yaml > /out/tngf.log 2>&1'
fi
docker exec "$id-ran" ip route add 192.168.48.0/21 via "$(ip_of ap)"
docker exec -d "$id-ran" sh -c "$start_tngf"
wait_for 20 "$out/amf.log" 'TNGF [0-9a-f]+: trusted non-3GPP access'
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"

start_phone() { # run number, access point
    # This phone takes its keys from the SQN in its settings, not from the one in AUTN: it gets the
    # number the UDM uses next.
    local sqn
    sqn=$(docker exec "$id-pg" psql -U udr -h 127.0.0.1 -p 5437 -tA -c \
        "SELECT data->'sequenceNumber'->>'sqn' FROM udr_authentication_subscription WHERE ue_id = '$imsi'")
    cat > "$out/sec-$1.conf" <<EOF
wifiifname:wlan0
K:465b5ce8b199b49faa5f0a2ee238a6bc
imsi_identity:999700000000001
nai_username:type0.rid61695.schid0.userid0000000001
SQN:$sqn
AMF:8000
OPC:cd63cb71954a9f4e48a5994e37a02baf
EOF
    cat > "$out/phone-$1.conf" <<EOF
ctrl_interface=udp
network={
    ssid="$ssid"
    scan_freq=2412 2437
    key_mgmt=WPA-EAP
    eap=VENDOR-TEST IKEV2
    identity="type0.rid61695.schid0.userid0000000001"
    password="not-used"
}
EOF
    # The address is the access network's matter: fixed here, DHCP elsewhere.
    phone sh -c "mkdir -p /tmp/$1 && cp /out/sec-$1.conf /tmp/$1/sec.conf && ip addr flush dev wlan0 && ip link set wlan0 up &&
        ip addr add 192.168.5$2.2/24 dev wlan0 && ip route replace $tngf via 192.168.5$2.1"
    docker exec -d "$id-ue" sh -c "cd /tmp/$1 && exec /peers/tngfue -t -dd -i wlan0 -c /out/phone-$1.conf > /out/ue-$1.log 2>&1"
    for _ in $(seq 200); do
        ue_ip=$(phone ip -o -4 addr show dev greTun0 2>/dev/null | awk '{sub("/.*", "", $4); print $4}') || true # not there yet
        [ -n "$ue_ip" ] && break
        sleep 0.2
    done
    [ -n "$ue_ip" ] || fail "phone $1 has no PDU session"
    echo "phone $1 at access point $2: $ue_ip"
}
stop_phone() {
    phone sh -c 'pkill -9 tngfue; for i in $(ip -o link | grep -oE "(greTun|xfrm-)[0-9]+" | sort -u); do ip link del $i; done; ip xfrm state flush; ip xfrm policy flush' 2>/dev/null || true
}
both_ways() { # name
    phone ping -q -c 50 -i 0.02 -W 2 -I greTun0 "$dn" > "$out/$1-up.txt" || fail "$1: the phone does not reach the data network"
    docker exec "$id-dn" ping -q -c 50 -i 0.02 -W 2 "$ue_ip" > "$out/$1-down.txt" || fail "$1: the data network does not reach the phone"
    grep -L ' 0% packet loss' "$out/$1-up.txt" "$out/$1-down.txt" | grep . && fail "$1: packets lost"
    for way in up down; do
        local reverse=(); [ $way = down ] && reverse=(-R)
        phone timeout 20 iperf3 -c "$dn" --bind-dev greTun0 -u -b 5M -t 2 -l 1000 -J "${reverse[@]}" > "$out/$1-$way.json" ||
            fail "$1 $way: $(grep error "$out/$1-$way.json")"
        python3 - "$1 $way" "$out/$1-$way.json" <<'EOF'
import json, sys
end = json.load(open(sys.argv[2]))["end"]["sum"]
print(f"{sys.argv[1]}: {end['packets'] - end['lost_packets']} of {end['packets']} packets, 1000 octets each")
sys.exit(end["lost_packets"] > 0)
EOF
    done || fail "$1: packets lost"
}
docker exec -d "$id-dn" iperf3 -s
started=$(cdrs "SELECT NOW()")

echo "== the phone signs on to the Wi-Fi with its 5G subscription"
start_phone 1 1
grep -q 'EAP authentication completed successfully' "$out/ue-1.log" || fail "no EAP success"
grep -q 'pairwise key handshake completed (RSN)' "$out/ap1.log" || fail "the Wi-Fi key of the phone and of the access point differ"
both_ways first

echo "== its access point goes away, it comes back at the other one"
ap pkill -f ap1.conf
stop_phone
start_ap 2
start_phone 2 2
grep -q 'pairwise key handshake completed (RSN)' "$out/ap2.log" || fail "not at the second access point"
both_ways back
[ "$(count "$out/amf.log" 'encode_paging|sent Paging')" = 0 ] || fail "a phone without a 3GPP radio was paged"

echo "== the bill" # two sessions, each with 1250 packets of 1000 octets both ways
# The first session ended when the phone registered anew, the second is ended by a third registration.
stop_phone
start_phone 3 2
for teid in 0x1 0x2; do wait_for 10 "$out/upf.log" "Session Deletion for TEID $teid "; done
counted=$(sed -nE 's/.*Session Deletion for TEID 0x[12] reporting final usage: ([0-9]+) octets.*/\1/p' "$out/upf.log" | awk '{s += $1} END {print s}')
for _ in $(seq 50); do
    billed=$(cdrs "SELECT COALESCE(SUM(used_total_volume), 0) FROM chf_cdr.cdr WHERE rating_group = 1
        AND subscriber_identifier = '$imsi' AND recorded_at >= '$started'")
    [ "$billed" = "$counted" ] && break
    sleep 0.2
done
echo "counted by the UPF $counted octets, in the charging records $billed"
[ "$counted" -gt 5000000 ] && [ "$billed" = "$counted" ] || fail "the charging records differ from the usage report"
echo "PASS: registered over the TNGF, traffic both ways, back at another access point  logs: $out"
