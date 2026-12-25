#!/usr/bin/env bash
# N41 (ADR-0895) with UERANSIM's phone: its registration and its deregistration each make a CDR in Doris.
# The CHF is away while the phone switches off; the AMF tells it once it is back.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management
#   scripts/test/registration-charging-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
# shellcheck disable=SC2034 # for the sourced script
charging=1
since=$(date -u '+%Y-%m-%d %H:%M:%S')
change_configs() {
    python3 - "$out/amf.json" <<'EOF'
import json, sys
c = json.load(open(sys.argv[1]))
c["registration_charging"].update(enabled=True, retry_interval_ms=500)
json.dump(c, open(sys.argv[1], "w"), indent=1)
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"

supi=$(grep -oE '^supi: .*imsi-[0-9]+' "$out/ue.yaml" | grep -oE 'imsi-[0-9]+')
amf_cdrs() { # one line per CDR: type, operation, rating group, cost, network, cell
    cdrs "SELECT json_extract_string(service_charging_information, '\$.Registration.registrationMessagetype'),
                 operation, rating_group, reserved_cost, serving_plmn,
                 json_extract_string(service_charging_information,
                                     '\$.Registration.userLocationinfo.nrLocation.ncgi.nrCellId')
          FROM chf_cdr.cdr WHERE nf_consumer_node_functionality = 'AMF'
            AND subscriber_identifier = '$supi' AND recorded_at >= '$since' ORDER BY invocation_time_stamp"
}
expect() { # number of CDRs, what is in the last one
    for _ in $(seq 100); do
        amf_cdrs > "$out/cdrs.txt"
        [ "$(wc -l < "$out/cdrs.txt")" -ge "$1" ] && break
        sleep 0.2
    done
    cat "$out/cdrs.txt"
    [ "$(wc -l < "$out/cdrs.txt")" = "$1" ] || fail "$1 CDRs of the AMF expected"
    [[ "$(tail -n 1 "$out/cdrs.txt" | tr '\t' ' ')" =~ ^$2\ Event\ NULL\ NULL\ 999-70\ [0-9A-F]{9}$ ]] || fail "not the CDR of a $2"
}
expect 1 INITIAL

docker exec "$id-core" sh -c 'kill $(pidof chf)'
sleep 1
docker exec "$id-ran" /ransim/nr-cli "$supi" --exec 'deregister normal' > "$out/deregister.txt"
wait_for 20 "$out/amf.log" 'registration of .* not taken by'
[ "$(amf_cdrs | wc -l)" = 1 ] || fail "a CDR without a CHF"
start_nf chf
expect 2 DEREGISTRATION
sleep 3 # a repeated request would make another one now
expect 2 DEREGISTRATION
echo "PASS: a CDR for the registration, one for the deregistration though the CHF was away"
