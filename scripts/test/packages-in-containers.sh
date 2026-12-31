#!/usr/bin/env bash
# ADR-1006: every package of docs/PRODUCT_PACKAGES.md on the real CHF, product catalogue, provisioning, balances and Doris: what it
# includes, to the last unit and beyond, alone and shared, and once more after its 30 days.
#
#   [TIMES=1] scripts/test/packages-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1 bss=1 phone=0
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
tools="$src/scripts/e2e-voice"
docker cp -q "$tools" "$id-core:/tmp/tools"
now=$(($(date +%s) % 10000 * 50000)) # other customers in each run, when Doris is reused
first=$((999703000000000 + now))
code=0
rm -f "$out/month-over"
docker exec -e CERT_DIR="$home/certs" "$id-core" python3 /tmp/tools/packages.py run --first-imsi "$first" \
    --first-msisdn $((99973000000000 + now)) --state /out/state.json --wait 4 --times "${TIMES:-1}" --threads "${THREADS:-12}" \
    --month-over /out/month-over ${ONLY:+--only "$ONLY"} > "$out/result.txt" 2>&1 &
running=$!
while kill -0 "$running" 2> /dev/null; do
    if [ -s "$out/month-over" ]; then # a month in a moment: only the end of what these customers bought is moved
        db -d charging -q -c "UPDATE subscriber_mgmt.product_subscription SET end_date = now() WHERE status = 'active' AND end_date
            IS NOT NULL AND substr(subscriber_id, 5)::bigint BETWEEN $first AND $((first + 49999))"
        docker exec "$id-core" rm -f /out/month-over
    fi
    sleep 0.3
done
wait "$running" || code=1
cat "$out/result.txt"
[ -s "$out/state.json" ] || exit 1

charges=$(python3 -c 'import json, sys
print(sum(eur > 0 for play in json.load(open(sys.argv[1])) for _, _, eur, _ in play["charges"]))' "$out/state.json")
for _ in $(seq 50); do
    cdrs "SELECT subscriber_identifier, rating_group, IFNULL(reserved_cost, 0), operation FROM chf_cdr.cdr
        WHERE operation IN ('Release', 'Event') AND reserved_cost > 0
        AND subscriber_identifier BETWEEN 'imsi-$first' AND 'imsi-$((first + 49999))'" > "$out/cdrs.tsv"
    [ "$(wc -l < "$out/cdrs.tsv")" -ge "$charges" ] && break
    sleep 0.2
done
db -d charging -tAF$'\t' -c 'SELECT id, remaining_value_amount, reserved_value_amount FROM balance_mgmt.bucket' > "$out/balances.tsv"
python3 "$tools/packages.py" check --state "$out/state.json" --cdrs "$out/cdrs.tsv" --balances "$out/balances.tsv" |
    tee -a "$out/result.txt" || code=1
[ "$code" = 0 ] && echo "PASS  logs: $out"
exit "$code"
