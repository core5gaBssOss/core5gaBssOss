#!/usr/bin/env bash
# ADR-0863 and ADR-0865, gap NET-03 of ADR-0860: a phone goes idle, a packet from the data network
# wakes it, and every packet arrives once. The containers: phone-in-containers.sh.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf
#   scripts/test/idle-phone-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"

gnb() { docker exec "$id-ran" /ransim/nr-cli "$gnb_name" -e "$1"; }
gnb_name=$(docker exec "$id-ran" /ransim/nr-cli --dump | grep -v imsi | head -1)
[ -n "$gnb_name" ] || fail "nr-cli does not see the gNB"
for round in 1 2 3; do
    gnb_ue=$(gnb ue-list | grep -oE 'ue-id: [0-9]+' | grep -oE '[0-9]+' | head -1) || true
    paged=$(count "$out/amf.log" 'answered paging')
    [ -n "$gnb_ue" ] || fail "round $round: the gNB has no UE to release"
    idles=$(count "$out/ue.log" 'CM-IDLE')
    gnb "ue-release $gnb_ue" >/dev/null
    for _ in $(seq 50); do [ "$(count "$out/ue.log" 'CM-IDLE')" -gt "$idles" ] && break; sleep 0.1; done
    [ "$(count "$out/ue.log" 'CM-IDLE')" -gt "$idles" ] || fail "round $round: the phone did not go idle"
    sleep 1
    [ "$(tail -n 1 "$out/ue.log" | grep -c 'CM-IDLE')" = 1 ] || fail "round $round: the phone did not stay idle"
    # Five packets, 0.2 s apart, starting while the phone is idle: all five must be answered.
    docker exec "$id-dn" ping -c 5 -i 0.2 -W 5 "$ue_ip" > "$out/ping-idle-$round.txt" || true
    grep -E 'packets transmitted|rtt' "$out/ping-idle-$round.txt" | sed "s/^/round $round: /"
    grep -q '5 packets transmitted, 5 received' "$out/ping-idle-$round.txt" || fail "round $round: packets lost"
    [ "$(count "$out/amf.log" 'answered paging')" -gt "$paged" ] || fail "round $round: not woken by paging"
    grep -q 'DUP' "$out/ping-idle-$round.txt" && fail "round $round: a packet came twice"
done
echo "PASS  logs: $out"
