#!/usr/bin/env bash
# ADR-0969: a small run with equal shares for every product case, on the real CHF, product catalogue, provisioning,
# balances and Doris. The load run does the same with 100,000 customers.
#
#   scripts/test/equal-traffic-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
#   TOTAL: CDR rows (52750), CUSTOMERS (1080): scripts/e2e-voice/equal_plan.py says whether every case fits
set -euo pipefail
charging=1 bss=1 phone=0
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
tools="$src/scripts/e2e-voice"
docker cp -q "$tools" "$id-core:/tmp/tools"
equal() { docker exec -e CERT_DIR="$home/certs" "$id-core" python3 /tmp/tools/equal_traffic.py "$@"; }
now=$(($(date +%s) % 10000 * 50000)) # other customers in each run, when Doris is reused
first=$((999701000000000 + now))
size=(--total "${TOTAL:-52750}" --customers "${CUSTOMERS:-1080}" --first-imsi "$first")

equal shared-balances "${size[@]}" > "$out/shared.sql"
docker exec -i "$id-pg-chf" psql -q -v ON_ERROR_STOP=1 -U postgres -h 127.0.0.1 -p 5434 -d charging < "$out/shared.sql"
start=$(date -u -d '-1 minute' '+%F %T')
equal run "${size[@]}" --first-msisdn $((99971000000000 + now)) --state /out/state.json --wait 4 | tee "$out/run.txt"
planned=$(python3 -c 'import json, sys; print(json.load(open(sys.argv[1]))["requests"])' "$out/state.json")
for _ in $(seq 150); do
    cdrs "SELECT subscriber_identifier, COUNT(*), SUM(operation IN ('Release', 'Event')),
        SUM(IF(operation IN ('Release', 'Event'), CAST(IFNULL(reserved_cost, 0) AS DECIMAL(27, 9)), 0)) FROM chf_cdr.cdr
        WHERE subscriber_identifier BETWEEN 'imsi-$first' AND 'imsi-$((first + 49999))'
        GROUP BY subscriber_identifier" > "$out/cdrs.tsv"
    [ "$(awk '{n += $2} END {print n + 0}' "$out/cdrs.tsv")" -ge "$planned" ] && break
    sleep 0.2
done
db -d charging -tAF$'\t' -c 'SELECT id, remaining_value_amount, reserved_value_amount FROM balance_mgmt.bucket' > "$out/balances.tsv"
python3 "$tools/equal_traffic.py" check --state "$out/state.json" --cdrs "$out/cdrs.tsv" --balances "$out/balances.tsv" |
    tee "$out/result.txt"
equal bills --state /out/state.json --period-start "$start" --period-end "$(date -u -d '+1 hour' '+%F %T')" --bills "${BILLS:-1}" |
    tee -a "$out/result.txt"
echo "PASS  logs: $out"
