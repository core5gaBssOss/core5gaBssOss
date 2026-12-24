#!/usr/bin/env bash
# Gap MOB-01 of ADR-0860 (ADR-0882) with UERANSIM's phone and two of its gNBs: the phone changes its base
# station while numbered packets go both ways, over N2 (through the AMF) and over Xn (path switch), with
# and without forwarding of what still reaches the old one, and a prepared handover is cancelled. Lost,
# doubled and late packets are counted, the longest silence is measured, and the usage report, the
# charging records and the octets sent agree. The simulator's link between the gNBs is not XnAP. It needs
# the handover change of github.com/core5gaBssOss/UERANSIM.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management
#   scripts/test/handover-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1
change_configs() {
    # The second gNB has an address of its own in the phone's container.
    ran2="${ran%.*}.200"
    docker exec "$id-ran" ip addr add "$ran2/16" dev eth0
    sed -E "s/^(linkIp|ngapIp|gtpIp): .*/\1: $ran2/; s/^nci: *'?0x[0-9a-f]+'?/nci: '0x000000020'/" \
        "$out/gnb.yaml" > "$out/gnb-b.yaml"
    grep -q "0x000000020" "$out/gnb-b.yaml" || fail "no second cell"
    sed -i "s/^  - $ran\$/  - $ran\n  - $ran2/" "$out/ue.yaml"
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
started=$(cdrs "SELECT NOW()")
phone() { docker exec "$id-ran" "$@"; }
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb-b.yaml > /out/gnb-b.log 2>&1'
wait_for 20 "$out/gnb-b.log" 'NG Setup procedure is successful'
sleep 2 # the phone finds the second cell
for c in ran dn; do docker cp -q "$src/scripts/test/udp_stream.py" "$id-$c:/udp_stream.py"; done
rate=1000 seconds=6 octets=1200
packets=$((rate * seconds))
runs=0 now=a
node() { [ "$1" = a ] && echo UERANSIM-gnb-999-70-1 || echo UERANSIM-gnb-999-70-2; }
nci() { [ "$1" = a ] && echo 0x000000010 || echo 0x000000020; }
address() { [ "$1" = a ] && echo "$ran" || echo "$ran2"; }
log() { [ "$1" = a ] && echo "$out/gnb.log" || echo "$out/gnb-b.log"; }
cli() { phone /ransim/nr-cli "$(node "$1")" -e "$2"; }

stream() { # name, command to run after 2 s: packets both ways for 6 s
    local name="$1"; shift
    runs=$((runs + 1))
    docker exec "$id-dn" python3 /udp_stream.py receive "$dn" 5400 "$packets" > "$out/$name-up.json" & local a=$!
    phone python3 /udp_stream.py receive "$ue_ip" 5400 "$packets" > "$out/$name-down.json" & local b=$!
    sleep 0.3
    phone python3 /udp_stream.py send "$ue_ip" "$dn" 5400 "$packets" "$rate" "$octets" &
    docker exec "$id-dn" python3 /udp_stream.py send "$dn" "$ue_ip" 5400 "$packets" "$rate" "$octets" &
    sleep 2
    "$@"
    wait $a $b
    sleep 0.2
    for way in up down; do echo "$name, $way: $(cat "$out/$name-$way.json")"; done
}
of() { python3 -c 'import json,sys; print(json.load(open(sys.argv[1]))[sys.argv[2]])' "$out/$1.json" "$2"; }
whole() { # name-way: every packet once and in order
    for f in lost twice out_of_order; do [ "$(of "$1" $f)" = 0 ] || fail "$1: $f $(of "$1" $f)"; done
}
hand_over() { # options
    local to=b arrivals; [ "$now" = b ] && to=a
    arrivals=$(count "$(log "$to")" 'arrived from another cell')
    cli "$now" "handover $(cli "$now" ue-list | sed -nE 's/.*ue-id: *([0-9]+).*/\1/p' | head -1) $(nci "$to") $*"
    for _ in $(seq 50); do [ "$(count "$(log "$to")" 'arrived from another cell')" -gt "$arrivals" ] && break; sleep 0.1; done
    [ "$(count "$(log "$to")" 'arrived from another cell')" -gt "$arrivals" ] || fail "the phone never came to gNB $to"
    now=$to
}
cancelled() {
    local ue; ue=$(cli "$now" ue-list | sed -nE 's/.*ue-id: *([0-9]+).*/\1/p' | head -1)
    cli "$now" "handover $ue $(nci b) --prepare-only"
    wait_for 10 "$(log "$now")" "Handover of UE\[$ue\] prepared"
    sleep 0.5
    cli "$now" "handover-cancel $ue"
    wait_for 10 "$(log "$now")" "Handover of UE\[$ue\] cancelled"
}
alone() { # exactly the gNB the phone is at has its context
    local other=b; [ "$now" = b ] && other=a
    for _ in $(seq 40); do [ "$(cli "$other" ue-count)" = 0 ] && break; sleep 0.2; done
    [ "$(cli "$now" ue-count) $(cli "$other" ue-count)" = "1 0" ] || fail "the old gNB still has the phone's context"
}

quiet() { cli "$now" ue-count > /dev/null; } # what the test's own command costs, without a handover
stream quiet quiet; whole quiet-up; whole quiet-down
stream cancelled cancelled; whole cancelled-up; whole cancelled-down; alone
stream n2-forwarding hand_over; whole n2-forwarding-up; whole n2-forwarding-down; alone
stream n2-without hand_over --no-forwarding; whole n2-without-up; alone
stream n2-direct hand_over --direct; whole n2-direct-up; whole n2-direct-down; alone
stream xn-forwarding hand_over --xn "$ran"; whole xn-forwarding-up; whole xn-forwarding-down; alone
stream xn-without hand_over --xn "$ran2" --no-forwarding; whole xn-without-up; alone
for name in n2-without n2-direct xn-forwarding xn-without; do
    [ "$(of $name-down twice)$(of $name-down out_of_order)" = 00 ] || fail "$name: packets twice or late"
done
[ "$(count "$out/upf.log" 'End Marker on the old tunnel')" = 10 ] || fail "not one End Marker for each of the two sessions in the five handovers"

docker exec "$id-ran" ping -c 3 -W 2 -I "$(data_if)" "$dn" > "$out/after-up.txt" || fail "no way up after the handovers"
docker exec "$id-dn" ping -c 3 -W 2 "$ue_ip" > "$out/after-down.txt" || fail "no way down after the handovers"

psi=$(sed -nE 's/.*PDU session\[([0-9]+)\].*, 10\.45\..*/\1/p' "$out/ue.log" | head -1)
phone /ransim/nr-cli imsi-999700000000001 -e "ps-release $psi" > /dev/null # NAS through the new gNB
wait_for 10 "$out/upf.log" 'reporting final usage: [1-9][0-9]+ octets'
read -r r_total r_up r_down < <(sed -nE 's/.*reporting final usage: ([0-9]+) octets \(([0-9]+) uplink, ([0-9]+) downlink\).*/\1 \2 \3/p' "$out/upf.log" | head -1)
# Each record has the usage since the session started (usage_reporting_mode cumulative): the last counts.
for _ in $(seq 50); do
    read -r c_total c_rows < <(cdrs "SELECT COALESCE(MAX(used_total_volume), 0), COUNT(*) FROM chf_cdr.cdr WHERE rating_group = 1
        AND subscriber_identifier = 'imsi-999700000000001' AND recorded_at >= '$started'")
    [ "$c_total" = "$r_total" ] && break
    sleep 0.2
done
# IPv4 20 and UDP 8 on each packet; twelve pings of 84 octets went each way.
sent=$((runs * packets * (octets + 28) + 12 * 84))
echo "sent each way: $sent octets; UPF usage report: $r_up uplink, $r_down downlink; last of $c_rows charging records: $c_total"
[ "$r_up" = "$sent" ] && [ "$r_down" = "$sent" ] || fail "the usage report differs from what was sent"
[ "$c_total" = "$r_total" ] || fail "the charging records differ from the usage report"
echo "PASS  logs: $out"
