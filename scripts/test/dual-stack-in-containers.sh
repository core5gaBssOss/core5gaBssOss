#!/usr/bin/env bash
# Gap IPV-01 of ADR-0860 (ADR-0881) with UERANSIM's phone and gNB: one IPv4v6 session carries both, in
# both directions; the phone forms its IPv6 address from the SMF's Router Advertisement; the session's
# speed limit holds for both together and a flow's limit for an IPv6 flow; the UPF's usage report, the
# charging records and the phone's own counters agree. A second session has IPv6 only. The phone needs
# the IPv6 change of github.com/core5gaBssOss/UERANSIM.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management
#   scripts/test/dual-stack-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1 ipv6=1
change_configs() {
    python3 - "$out" "$dn6" <<'EOF'
import json, re, sys
out, dn6 = sys.argv[1:]
ue = open(f"{out}/ue.yaml").read()
ue, n = re.subn(r"- type: 'IPv4'(\n    apn: 'internet')", r"- type: 'IPv4v6'\1", ue)
ue, m = re.subn(r"- type: 'IPv4'(\n    apn: 'ims')", r"- type: 'IPv6'\1", ue)
assert (n, m) == (1, 1)
open(f"{out}/ue.yaml", "w").write(ue)
smf = json.load(open(f"{out}/smf.json"))
smf["ue_ipv6_prefix_pools"] = {"internet": "2001:db8:45::/48", "ims": "2001:db8:46::/48"}
# The UPF has port 2152 of the container's address.
smf["n4u"].update(bind_address="127.0.0.1", advertised_ipv4="127.0.0.1", advertisement_interval_seconds=20)
json.dump(smf, open(f"{out}/smf.json", "w"), indent=1)
upf = json.load(open(f"{out}/upf.json"))
upf["n6"]["ue_pools"] = ["10.45.0.0/16", "2001:db8:45::/48", "2001:db8:46::/48"]
json.dump(upf, open(f"{out}/upf.json", "w"), indent=1)
pcf = json.load(open(f"{out}/pcf.json"))
arp = {"priorityLevel": 8, "preemptCap": "NOT_PREEMPT", "preemptVuln": "PREEMPTABLE"}
pcf["dnn_policy_decisions"].append({"dnn": "internet", "smPolicyDecision": {
    "pccRules": {"near6": {"pccRuleId": "near6", "precedence": 20, "refQosData": ["q6"], "flowInfos": [
        {"flowDescription": f"permit out ip from {dn6}/128 5301 to assigned", "flowDirection": "BIDIRECTIONAL"}]}},
    "qosDecs": {"q6": {"qosId": "q6", "5qi": 8, "arp": arp, "maxbrUl": "6 Mbps", "maxbrDl": "6 Mbps"}}}})
json.dump(pcf, open(f"{out}/pcf.json", "w"), indent=1)
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
started=$(cdrs "SELECT NOW()")
phone() { docker exec "$id-ran" "$@"; }
data=$(data_if)
address_of() { phone ip -6 -o addr show scope global | awk -v p="$1" 'index($4, p) == 1 {sub("/.*", "", $4); print $2, $4; exit}'; }
for _ in $(seq 100); do [ -n "$(address_of 2001:db8:45:)" ] && [ -n "$(address_of 2001:db8:46:)" ] && break; sleep 0.2; done
read -r data6 ue6 < <(address_of 2001:db8:45:) || fail "no IPv6 address from a Router Advertisement in the dual-stack session"
read -r only6 ue66 < <(address_of 2001:db8:46:) || fail "no IPv6 address in the IPv6-only session"
[ "$data6" = "$data" ] || fail "IPv4 is on $data, IPv6 on $data6: not one session"
# What the phone sends from these addresses goes through their session, as UERANSIM arranges for IPv4.
phone ip -6 route add default dev "$data" table 645; phone ip -6 rule add from "$ue6" table 645
phone ip -6 route add default dev "$only6" table 646; phone ip -6 rule add from "$ue66" table 646
phone ip addr show > "$out/addresses.txt"
echo "one session, $data: $ue_ip and $ue6; IPv6 only, $only6: $ue66"
# Downlink as it arrives at the phone. By address, for router solicitations and the like have others.
phone iptables -t raw -A PREROUTING -i "$data" -d "$ue_ip" -j ACCEPT
phone ip6tables -t raw -A PREROUTING -i "$data" -d "$ue6" -j ACCEPT
# Uplink as it arrives at the data network: the UPF drops what is over the limit, and does not count it.
docker exec "$id-dn" iptables -t raw -A PREROUTING -s "$ue_ip" -j ACCEPT; docker exec "$id-dn" ip6tables -t raw -A PREROUTING -s "$ue6" -j ACCEPT
octets() { # container, iptables or ip6tables
    docker exec "$id-$1" "$2" -t raw -vnxL PREROUTING | awk '/ACCEPT  / {print $2}'
}
docker exec "$id-dn" ip -6 route add 2001:db8:44::/46 via "$core6"
phone ping -6 -q -c 20 -i 0.02 -W 2 -I "$data" "$dn6" > "$out/icmp6-up.txt" || fail "ICMPv6 from the phone"
docker exec "$id-dn" ping -6 -q -c 20 -i 0.02 -W 2 "$ue6" > "$out/icmp6-down.txt" || fail "ICMPv6 to the phone"
phone ping -6 -q -c 20 -i 0.02 -W 2 -I "$only6" "$dn6" > "$out/icmp6-only.txt" || fail "ICMPv6 in the IPv6-only session"
grep -L '20 packets transmitted, 20 received' "$out"/icmp6-*.txt | grep . && fail "ICMPv6 lost"
echo "ICMPv6: nothing lost in either direction, nor in the IPv6-only session"

for port in 5300 5301 5304; do docker exec -d "$id-dn" iperf3 -s -p "$port"; done
sleep 0.5
offer() { # name, server, port, iperf3 arguments: 30 Mbit/s; the first 2 s do not count (a burst of 1 s is allowed)
    phone timeout 30 iperf3 -c "$2" -p "$3" --bind-dev "$data" -u -b 30M -l 1200 -O 2 -t 3 -f k "${@:4}" > "$out/$1.txt" 2>&1
}
got() { # name, IP and UDP header octets: the IP packets' kbit/s that arrive
    awk -v h="$2" '/receiver/ {for (i = 2; i <= NF; i++) if ($i == "Kbits/sec") print int($(i - 1) * (1200 + h) / 1200)}' "$out/$1.txt"
}
for context in smctx-1 smctx-2; do # both sessions: they come up at the same time, in any order
    status=$(docker exec "$id-core" curl -s -o /out/notify.txt -w '%{http_code}' --http2 --cacert "$home/certs/ca/ca.crt" \
        --cert "$home/certs/hello-nf/cert.pem" --key "$home/certs/hello-nf/key.pem" -H 'content-type: application/json' \
        -d '{"resourceUri": "https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies/x", "smPolicyDecision":
            {"sessRules": {"r": {"sessRuleId": "r", "authSessAmbr": {"uplink": "20 Mbps", "downlink": "20 Mbps"}}}}}' \
        "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/$context/pcf-notify/update")
    [ "$status" = 204 ] || fail "the SMF answers $status to the PCF's notification for $context"
done
for way in up down; do
    args=(); [ "$way" = down ] && args=(-R)
    offer "v4-$way" "$dn" 5304 "${args[@]}" & a=$!
    offer "v6-$way" "$dn6" 5300 -6 "${args[@]}" & b=$!
    wait $a || fail "iperf3 IPv4 $way"; wait $b || fail "iperf3 IPv6 $way"
    offer "flow6-$way" "$dn6" 5301 -6 "${args[@]}" || fail "iperf3 IPv6 flow $way"
    v4=$(got "v4-$way" 28) v6=$(got "v6-$way" 48) flow=$(got "flow6-$way" 48)
    echo "$way: IPv4 $v4 + IPv6 $v6 = $((v4 + v6)) kbit/s of 20000; the IPv6 flow $flow of 6000"
    [ "$v4" -gt 1000 ] && [ "$v6" -gt 1000 ] || fail "one family gets nothing"
    [ $((v4 + v6)) -ge 18800 ] && [ $((v4 + v6)) -le 20400 ] || fail "both together are not held to the session's limit"
    [ "$flow" -ge 5640 ] && [ "$flow" -le 6120 ] || fail "the IPv6 flow is not held to its limit"
done
sleep 0.5
psi=$(sed -nE 's/.*PDU session\[([0-9]+)\].*, 10\.45\..*/\1/p' "$out/ue.log" | head -1)
# 504: the three requests and three answers of the first test, each way, before the rules were there.
up4=$(($(octets dn iptables) + 504)) down4=$(($(octets ran iptables) + 504))
up6=$(octets dn ip6tables) down6=$(octets ran ip6tables)
drops=$(docker exec "$id-ran" awk '/^Udp:/ && $2 ~ /^[0-9]/ {print $6}' /proc/net/snmp)
phone /ransim/nr-cli imsi-999700000000001 -e "ps-release $psi" >/dev/null
wait_for 10 "$out/upf.log" 'reporting final usage: [0-9]+ octets'
read -r r_total r_up r_down < <(sed -nE 's/.*reporting final usage: ([0-9]+) octets \(([0-9]+) uplink, ([0-9]+) downlink\).*/\1 \2 \3/p' "$out/upf.log" | head -1)
for _ in $(seq 50); do
    read -r c_total c_rows < <(cdrs "SELECT COALESCE(SUM(used_total_volume), 0), COUNT(*) FROM chf_cdr.cdr WHERE rating_group = 1
        AND subscriber_identifier = 'imsi-999700000000001' AND recorded_at >= '$started'")
    [ "$c_total" = "$r_total" ] && break
    sleep 0.2
done
echo "received: uplink IPv4 $up4 + IPv6 $up6, downlink IPv4 $down4 + IPv6 $down6 octets (lost in the simulator's sockets: $drops)"
echo "UPF usage report: $r_total octets ($r_up uplink, $r_down downlink); charging records: $c_total in $c_rows records"
[ "$c_total" = "$r_total" ] || fail "the charging records differ from the usage report"
[ "$r_down" = $((down4 + down6)) ] || [ "$drops" != 0 ] || fail "downlink: the usage report differs from the phone's count"
[ "$r_up" = $((up4 + up6)) ] || fail "uplink: the usage report differs from what the data network got"
echo "PASS  logs: $out"
