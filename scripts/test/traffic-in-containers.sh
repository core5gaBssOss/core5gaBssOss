#!/usr/bin/env bash
# Gap NET-01 of ADR-0860: ICMP, TCP and UDP in both directions between a phone and a data network, and
# the octets counted by the phone's own interface, by the UPF's usage report and by the charging
# records are the same number. One machine: NET-01 also asks for two (ADR-0866).
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management
#   scripts/test/traffic-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"

started=$(cdrs "SELECT NOW()")
tcp_mb="${TCP_MB:-20}" udp_rate="${UDP_RATE:-20M}" udp_s="${UDP_SECONDS:-3}"
phone() { docker exec "$id-ran" "$@"; }
# Downlink user packets as they arrive at the gNB's host on N3, before any program can lose them.
phone iptables -t raw -A PREROUTING -s "$core" -p udp --dport 2152 -j ACCEPT
data=$(data_if)
before=$(phone cat "/sys/class/net/$data/statistics/rx_bytes")
phone ping -q -c 50 -i 0.02 -s 1000 -W 2 -I "$data" "$dn" > "$out/icmp-up.txt" || fail "ICMP from the phone"
docker exec "$id-dn" ping -q -c 50 -i 0.02 -s 1000 -W 2 "$ue_ip" > "$out/icmp-down.txt" || fail "ICMP to the phone"
grep -h 'packets transmitted' "$out"/icmp-*.txt
grep -L '50 packets transmitted, 50 received' "$out"/icmp-*.txt | grep . && fail "ICMP lost"

docker exec -d "$id-dn" iperf3 -s
sleep 0.5
perf() { # name, iperf3 arguments
    local name="$1"; shift
    phone timeout 40 iperf3 -c "$dn" --bind-dev "$data" -J "$@" > "$out/$name.json" || fail "$name: $(grep error "$out/$name.json")"
    python3 - "$name" "$out/$name.json" <<'EOF'
import json, sys
end = json.load(open(sys.argv[2]))["end"]
s = end.get("sum_received") or end["sum"]
udp = end.get("sum", {})
lost = f", lost {udp['lost_packets']}/{udp['packets']}" if "lost_packets" in udp else ""
print(f"{sys.argv[1]}: {s['bytes']} octets received, {s['bits_per_second'] / 1e6:.0f} Mbit/s{lost}")
EOF
}
perf tcp-up -n "${tcp_mb}M"
perf tcp-down -n "${tcp_mb}M" -R
perf udp-up -u -b "$udp_rate" -t "$udp_s" -l 1200
perf udp-down -u -b "$udp_rate" -t "$udp_s" -l 1200 -R
sleep 0.5

# Packets lost before the UPF counts them: a full UDP receive buffer in the simulator or in the core.
for c in core ran; do
    docker exec "$id-$c" awk -v c="$c" '/^Udp:/ && $2 ~ /^[0-9]/ {print "receive buffer drops, " c ": " $6}' /proc/net/snmp
done | tee "$out/udp-drops.txt"

# The phone's interface carries IP packets without a link header: its counters are user octets.
up=$(phone cat "/sys/class/net/$data/statistics/tx_bytes")
down=$(phone cat "/sys/class/net/$data/statistics/rx_bytes")
read -r n3_packets n3_octets < <(phone iptables -t raw -vnxL PREROUTING | awk '/dpt:2152/ {print $1, $2}')
# Off each: IPv4 20, UDP 8, GTP-U 16 with the PDU Session Container (TS 29.281 5.1, 5.2.1). The packets
# before the rule was added are the ones the phone had then.
n3_down=$((n3_octets - n3_packets * 44 + before))
phone /ransim/nr-cli imsi-999700000000001 -e 'ps-release 1' >/dev/null
wait_for 10 "$out/upf.log" 'Session Deletion for TEID 0x1 '
sleep 1
read -r r_total r_up r_down < <(sed -nE 's/.*Session Deletion for TEID 0x1 reporting final usage: ([0-9]+) octets \(([0-9]+) uplink, ([0-9]+) downlink\).*/\1 \2 \3/p' "$out/upf.log")
# Every charging session of this phone's data (rating group 1) since the start of this run.
cdr_sum="SELECT COALESCE(SUM(used_total_volume), 0), COUNT(*) FROM chf_cdr.cdr WHERE rating_group = 1
    AND subscriber_identifier = 'imsi-999700000000001' AND recorded_at >= '$started'"
for _ in $(seq 50); do
    read -r c_total c_rows < <(cdrs "$cdr_sum")
    [ "$c_total" = "$r_total" ] && break
    sleep 0.2
done
cdrs "${cdr_sum/COALESCE(SUM(used_total_volume), 0), COUNT(*)/*}" > "$out/cdr.tsv"
echo "phone interface: $((up + down)) octets ($up uplink, $down downlink)"
echo "N3 at the gNB: $n3_down octets downlink"
echo "UPF usage report: $r_total octets ($r_up uplink, $r_down downlink)"
echo "charging records: $c_total octets in $c_rows records"
[ "$r_up" = "$up" ] || fail "uplink: the usage report differs from the phone's counter"
[ "$r_down" = "$n3_down" ] || fail "downlink: the usage report differs from what arrived on N3"
# The phone has less only when the simulator itself lost packets, which its kernel counts.
[ "$down" = "$n3_down" ] || ! grep -q 'ran: 0$' "$out/udp-drops.txt" || fail "downlink: packets lost at the phone"
[ "$c_total" = "$r_total" ] || fail "the charging records differ from the usage report"
echo "PASS  logs: $out"
