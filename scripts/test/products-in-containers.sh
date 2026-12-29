#!/usr/bin/env bash
# ADR-0967: the products that the load run's main traffic does not have, on the real CHF, product catalogue,
# provisioning, balances and Doris: ordered, charged, compared with the price worked out by hand, and billed.
# No phone: scripts/e2e-voice/product_round.py sends the CHF what the SMF, a P-GW, the MMSC, the EES, the 5G DDNMF
# and the NEF send.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog \
#       balance-management subscriber-management provisioning
#   scripts/test/products-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1 bss=1 phone=0
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
tools="$src/scripts/e2e-voice"
docker cp -q "$tools" "$id-core:/tmp/tools"
round() { docker exec -e CERT_DIR="$home/certs" "$id-core" python3 /tmp/tools/product_round.py "$@"; }
each=${EACH:-3} # customers of each segment for each case; a load run has 100
now=$(($(date +%s) % 10000 * 50000)) # other customers in each run, when Doris is reused
first=$((999701000000000 + now)) start=$(date -u '+%F %T')
mine="operation IN ('Release', 'Event') AND subscriber_identifier BETWEEN 'imsi-$first' AND 'imsi-$((first + 49999))'"

round shared-balances --first-imsi "$first" --each "$each" > "$out/shared.sql"
docker exec -i "$id-pg-chf" psql -q -v ON_ERROR_STOP=1 -U postgres -h 127.0.0.1 -p 5434 -d charging < "$out/shared.sql"
round run --first-imsi "$first" --first-msisdn $((99971000000000 + now)) --out /out/expected.json --each "$each" --wait 4
people=$(grep -o '"supi"' "$out/expected.json" | wc -l)
for _ in $(seq 150); do
    cdrs "SELECT subscriber_identifier, rating_group, IFNULL(reserved_cost, 0), operation FROM chf_cdr.cdr WHERE $mine" > "$out/cdrs.tsv"
    [ "$(wc -l < "$out/cdrs.tsv")" -ge "$people" ] && break
    sleep 0.2
done
db -d charging -tAF$'\t' -c 'SELECT id, remaining_value_amount, reserved_value_amount FROM balance_mgmt.bucket' > "$out/balances.tsv"
python3 "$tools/product_round.py" check --expected "$out/expected.json" --cdrs "$out/cdrs.tsv" \
    --balances "$out/balances.tsv" | tee "$out/result.txt"

# The bills are for enterprise customers: here all are.
python3 -c 'import json, sys
d = json.load(open(sys.argv[1]))
for b in d["bundles"]: b["segment"] = "ENTERPRISE"
json.dump(d, open(sys.argv[2], "w"))' "$tools/bundles.json" "$out/bundles.json"
end=$(date -u -d '+1 hour' '+%F %T')
cdrs "SELECT subscriber_identifier, COUNT(*), SUM(CAST(reserved_cost AS DECIMAL(27, 9))) FROM chf_cdr.cdr WHERE $mine
    AND reserved_cost IS NOT NULL AND invocation_time_stamp >= '$start' AND invocation_time_stamp < '$end'
    GROUP BY subscriber_identifier" > "$out/bills.tsv"
round bills --bundles /out/bundles.json --first-imsi "$first" --count "$people" --cdrs /out/bills.tsv \
    --period-start "$start" --period-end "$end" --bills 100 | tee -a "$out/result.txt"
round shared-bills --expected /out/expected.json --period-start "$start" --period-end "$end" | tee -a "$out/result.txt"
echo "PASS  logs: $out"
