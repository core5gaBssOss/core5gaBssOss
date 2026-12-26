#!/usr/bin/env bash
# ADR-0908: a phone whose subscription says EAP-AKA' logs in over the air, registers and has traffic
# (TS 33.501 6.1.3.1). The first challenge has a sequence number that its SIM knows already: the phone
# says so (AT_AUTS, RFC 4187 9.6), and the network asks once more with a new one.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf
#   scripts/test/eap-aka-prime-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
change_configs() { # the UDR's test subscriber with EAP-AKA'
    sed -i 's/999700000000001/999700000000002/' "$out/ue.yaml"
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"

[ "$(count "$out/amf.log" 'AUTHENTICATION REQUEST with an EAP message for imsi-999700000000002')" = 2 ] \
    || fail "not asked with two EAP messages"
docker exec "$id-dn" ping -c 5 -i 0.2 -W 5 "$ue_ip" > "$out/ping.txt" || true
grep -q '5 packets transmitted, 5 received' "$out/ping.txt" || fail "packets lost"
echo "PASS: registered with EAP-AKA' and has traffic  logs: $out"
