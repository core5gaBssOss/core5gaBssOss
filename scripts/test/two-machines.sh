#!/usr/bin/env bash
# Gaps NET-01 and NET-02 of ADR-0860 on two machines: here the core, the gNB and the phone; the UPF
# (ours or another vendor's) and the data network are on the second machine, started there first with
# scripts/test/second-machine-upf.sh. N4 and N3 cross the network between the machines. ICMP, TCP and
# UDP both ways; the octets at the phone, on N3 and in the charging records, which come from the UPF's
# usage reports, are the same number except for packets that were lost on the way.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf chf product-catalog balance-management
#   scripts/test/two-machines.sh <build dir> <UERANSIM build dir> <address here> <address there> [output dir]
#
# Our UPF is not told where the NRF is, because the machines have certificates of their own: this script
# registers the UPF, whichever it is.
set -euo pipefail
here="$3" there="$4" charging=1 phone=0 own_upf=0 dn2=10.233.77.3
set -- "$1" "$2" ${5:+"$5"}
# The simulator's phone sends packets of up to 1400 octets; 44 more are the headers of N3.
if ! ping -q -c 2 -W 2 -M "do" -s 1416 "$there" >/dev/null; then
    ! ping -q -c 2 -W 2 "$there" >/dev/null || {
        echo "FAIL: IP packets of 1444 octets do not get to $there (a VPN with a smaller MTU?)"; exit 1; }
    echo "note: $there answers no ping (a firewall?), so the packet size is not checked"
fi
# shellcheck disable=SC2034 # used by phone-in-containers.sh
publish_core=(-p "$here:8805:8805/udp") publish_ran=(-p "$here:2152:2152/udp")
change_configs() {
    python3 - "$out/smf.json" "$here" <<'PY'
import json, sys
c = json.load(open(sys.argv[1]))
c.update(pfcp_bind_port=8805, pfcp_advertised_ipv4=sys.argv[2])
json.dump(c, open(sys.argv[1], "w"), indent=1)
PY
    echo "gtpAdvertiseIp: $here" >> "$out/gnb.yaml"
}
other_upf() {
    python3 -c "import json; json.dump({'nfInstanceId': '7a1f0c52-2f0e-4b8b-9d5e-0a2b6c1d2e3f', 'nfType': 'UPF',
        'nfStatus': 'REGISTERED', 'ipv4Addresses': ['$there']}, open('$out/upf-profile.json', 'w'))"
    local status
    status=$(docker exec "$id-core" curl -sS --http2 --cacert "$home/certs/ca/ca.crt" --cert "$home/certs/upf/cert.pem" \
        --key "$home/certs/upf/key.pem" -X PUT -H 'content-type: application/json' -d @/out/upf-profile.json \
        -o /out/upf-registered.json -w '%{http_code}' \
        https://127.0.0.1:7777/nnrf-nfm/v1/nf-instances/7a1f0c52-2f0e-4b8b-9d5e-0a2b6c1d2e3f)
    [ "$status" = 201 ] || fail "the NRF refused the UPF's profile"
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
grep -oE 'PFCP Sx Association established with UPF at [0-9.]+' "$out/smf.log" | head -n 1

started=$(cdrs "SELECT NOW()")
sim() { docker exec "$id-ran" "$@"; }
sim iptables -t raw -A PREROUTING -p udp --dport 2152 -j ACCEPT # what arrives on N3, before any program can lose it
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1'
wait_for 30 "$out/ue.log" 'TUN interface\[uesimtun[0-9]+, 10\.45\..*is up'
data=$(data_if)
sim ping -q -c 50 -i 0.02 -s 1000 -W 2 -I "$data" "$dn2" > "$out/icmp-up.txt" || fail "ICMP from the phone"
sim curl -sS -m 20 --interface "$data" "http://$dn2:8000/" > "$out/icmp-down.txt" || fail "ICMP to the phone"
grep -h 'packets transmitted' "$out"/icmp-*.txt
grep -L '50 packets transmitted, 50 received' "$out"/icmp-*.txt | grep . && fail "ICMP lost"
perf() { # name, iperf3 arguments
    local name="$1"; shift
    sim timeout 40 iperf3 -c "$dn2" --bind-dev "$data" -J "$@" > "$out/$name.json" || fail "$name: $(grep error "$out/$name.json")"
    python3 - "$name" "$out/$name.json" <<'PY'
import json, sys
end = json.load(open(sys.argv[2]))["end"]
s, udp = end.get("sum_received") or end["sum"], end.get("sum", {})
lost = f", lost {udp['lost_packets']}/{udp['packets']}" if "lost_packets" in udp else ""
print(f"{sys.argv[1]}: {s['bytes']} octets received, {s['bits_per_second'] / 1e6:.0f} Mbit/s{lost}")
PY
}
# At a steady rate: a burst can overflow the other UPF's receive buffer, and what is lost before the
# UPF is in the phone's counter only.
perf tcp-up -n "${TCP_MB:-10}M" -b 30M
perf tcp-down -n "${TCP_MB:-10}M" -R
perf udp-up -u -b "${UDP_RATE:-10M}" -t 3 -l 1200
perf udp-down -u -b "${UDP_RATE:-10M}" -t 3 -l 1200 -R
sleep 1

# The phone's interface carries IP packets without a link header: its counters are user octets.
up=$(sim cat "/sys/class/net/$data/statistics/tx_bytes") down=$(sim cat "/sys/class/net/$data/statistics/rx_bytes")
read -r packets octets < <(sim iptables -t raw -vnxL PREROUTING | awk '/dpt:2152/ {print $1, $2}')
sim /ransim/nr-cli imsi-999700000000001 -e 'ps-release 1' >/dev/null
sum="FROM chf_cdr.cdr WHERE rating_group = 1 AND subscriber_identifier = 'imsi-999700000000001' AND recorded_at >= '$started'"
for _ in $(seq 75); do
    read -r total rows < <(cdrs "SELECT COALESCE(SUM(used_total_volume), 0), COUNT(*) $sum")
    [ "$total" = $((up + down)) ] && break
    sleep 0.2
done
cdrs "SELECT * $sum" > "$out/cdr.tsv"
echo "phone interface: $((up + down)) octets ($up uplink, $down downlink)"
echo "N3 at the gNB: $packets packets, $octets octets with headers"
echo "charging records: $total octets in $rows records"
# What was lost before the UPF is in the phone's counter only, what was lost after it in the UPF's only.
# With no loss the numbers are equal; otherwise they may differ by the packets that iperf3 saw lost.
read -r lost_up lost_down < <(python3 - "$out" <<'PY'
import json, sys
end = {n: json.load(open(f"{sys.argv[1]}/{n}.json"))["end"] for n in ("tcp-up", "tcp-down", "udp-up", "udp-down")}
lost = lambda way: end[f"tcp-{way}"]["sum_sent"]["retransmits"] * 1500 + end[f"udp-{way}"]["sum"]["lost_packets"] * 1228
print(lost("up"), lost("down"))
PY
)
difference=$((total - up - down))
echo "difference: $difference octets, explained by lost packets: -$lost_up to $lost_down"
[ "$difference" -ge "-$lost_up" ] && [ "$difference" -le "$lost_down" ] || fail "the charging records differ from the phone's counters"
echo "PASS: UPF at $there, core at $here  logs: $out"
