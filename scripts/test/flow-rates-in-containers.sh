#!/usr/bin/env bash
# Gap QOS-01 of ADR-0860 (ADR-0879) with UERANSIM's phone and gNB: a session of 20 Mbit/s with two
# service data flows, "near" (non-GBR, at most 6 Mbit/s) and "sure" (GBR 4, at most 8 Mbit/s). Each is
# held to its maximum in both directions while the rest of the session is overloaded, the GBR flow
# is not part of the session's 20 Mbit/s, and new rates from the PCF hold in the running session.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf
#   scripts/test/flow-rates-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
change_configs() {
    python3 - "$out" <<'EOF'
import json, re, sys
out = sys.argv[1]
ue = open(f"{out}/ue.yaml").read() # one session, so that its SM context is smctx-1
ue, n = re.subn(r"  - type: 'IPv4'\n    apn: 'ims'\n.*?(?=\nconfigured-nssai)", "", ue, flags=re.S)
assert n == 1
open(f"{out}/ue.yaml", "w").write(ue)
c = json.load(open(f"{out}/pcf.json"))
arp = {"priorityLevel": 8, "preemptCap": "NOT_PREEMPT", "preemptVuln": "PREEMPTABLE"}
def rule(name, port, precedence):
    return {"pccRuleId": name, "precedence": precedence, "refQosData": [f"qos-{name}"], "flowInfos": [
        {"flowDescription": f"permit out ip from any {port} to assigned", "flowDirection": "BIDIRECTIONAL"}]}
c["dnn_policy_decisions"].append({"dnn": "internet", "smPolicyDecision": {
    "pccRules": {"near": rule("near", 5301, 20), "sure": rule("sure", 5302, 21)},
    "qosDecs": {
        "qos-near": {"qosId": "qos-near", "5qi": 8, "arp": arp, "maxbrUl": "6 Mbps", "maxbrDl": "6 Mbps"},
        "qos-sure": {"qosId": "qos-sure", "5qi": 4, "arp": arp, "maxbrUl": "8 Mbps", "maxbrDl": "8 Mbps",
                     "gbrUl": "4 Mbps", "gbrDl": "4 Mbps"}}}})
json.dump(c, open(f"{out}/pcf.json", "w"), indent=1)
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"

notify() { # what: an SmPolicyDecision, as the PCF sends it (TS 29.512 4.2.3)
    local status
    status=$(docker exec "$id-core" curl -s -o /out/notify.txt -w '%{http_code}' --http2 --cacert "$home/certs/ca/ca.crt" \
        --cert "$home/certs/hello-nf/cert.pem" --key "$home/certs/hello-nf/key.pem" -H 'content-type: application/json' \
        -d "{\"resourceUri\": \"https://127.0.0.1:7783/npcf-smpolicycontrol/v1/sm-policies/x\", \"smPolicyDecision\": $1}" \
        "https://127.0.0.1:7779/nsmf-pdusession/v1/sm-contexts/smctx-1/pcf-notify/update")
    [ "$status" = 204 ] || fail "the SMF answers $status to the PCF's notification"
}
for port in 5300 5301 5302; do docker exec -d "$id-dn" iperf3 -s -p "$port"; done
sleep 0.5
offer() { # port, name, iperf3 arguments: 30 Mbit/s; the first 2 s do not count, a UPF allows a burst of 1 s
    docker exec "$id-ran" iperf3 -c "$dn" -p "$1" -B "$ue_ip" -u -b 30M -l 1200 -O 2 -t 3 -f k "${@:3}" > "$out/$2.txt" 2>&1
}
got() { # name: the payload that arrives, as the IP packets' kbit/s
    awk '/receiver/ {for (i = 2; i <= NF; i++) if ($i == "Kbits/sec") print int($(i - 1) * 1228 / 1200)}' "$out/$1.txt"
}
within() { # name, expected kbit/s, what
    local kbps; kbps=$(got "$1"); echo "$1: ${kbps:-nothing} kbit/s, $3"
    [ -n "$kbps" ] && [ "$kbps" -ge $(($2 * 94 / 100)) ] && [ "$kbps" -le $(($2 * 102 / 100)) ] || fail "$1 is not held to $2"
}
check() { # name, near, sure, rest: all three at once, both ways
    local way
    for way in up down; do
        local args=(); [ "$way" = down ] && args=(-R)
        offer 5301 "$1-near-$way" "${args[@]}" & local a=$!
        offer 5302 "$1-sure-$way" "${args[@]}" & local b=$!
        offer 5300 "$1-rest-$way" "${args[@]}" & local c=$!
        wait $a || fail "iperf3 near"; wait $b || fail "iperf3 sure"; wait $c || fail "iperf3 rest"
        within "$1-sure-$way" "$3" "the GBR flow"
        local near rest; near=$(got "$1-near-$way"); rest=$(got "$1-rest-$way")
        echo "$1-$way: near $near + rest $rest kbit/s, the session's limit is $4"
        [ "$near" -le $(($2 * 102 / 100)) ] || fail "$1: the non-GBR flow is over $2"
        [ $((near + rest)) -ge $(($4 * 94 / 100)) ] && [ $((near + rest)) -le $(($4 * 102 / 100)) ] ||
            fail "$1: the non-GBR flows are not held to the session's limit"
    done
}
alone() { # name, kbit/s: the non-GBR flow without other traffic
    offer 5301 "$1-near-alone-up" || fail iperf3; within "$1-near-alone-up" "$2" "the non-GBR flow alone"
    offer 5301 "$1-near-alone-down" -R || fail iperf3; within "$1-near-alone-down" "$2" "the non-GBR flow alone"
}
notify '{"sessRules": {"r": {"sessRuleId": "r", "authSessAmbr": {"uplink": "20 Mbps", "downlink": "20 Mbps"}}}}'
echo "== before"
alone before 6000
check before 6000 8000 20000
echo "== the PCF changes both flows"
arp='"arp": {"priorityLevel": 8, "preemptCap": "NOT_PREEMPT", "preemptVuln": "PREEMPTABLE"}'
notify "{\"qosDecs\": {\"qos-near\": {\"qosId\": \"qos-near\", \"5qi\": 8, $arp, \"maxbrUl\": \"3 Mbps\", \"maxbrDl\": \"3 Mbps\"},
    \"qos-sure\": {\"qosId\": \"qos-sure\", \"5qi\": 4, $arp, \"maxbrUl\": \"12 Mbps\", \"maxbrDl\": \"12 Mbps\", \"gbrUl\": \"6 Mbps\", \"gbrDl\": \"6 Mbps\"}}}"
wait_for 5 "$out/upf.log" 'applied Update QER 10 .*mbr_ul_kbps=3000 mbr_dl_kbps=3000'
wait_for 5 "$out/upf.log" 'applied Update QER 11 .*mbr_ul_kbps=12000 mbr_dl_kbps=12000'
alone after 3000
check after 3000 12000 20000
echo "PASS: both flows are held to their limits, before and after the change  logs: $out"
