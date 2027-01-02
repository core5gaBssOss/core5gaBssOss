#!/usr/bin/env bash
# ADR-1003: every product of docs/PRODUCT_IDEAS.md on the real CHF, product catalogue, provisioning, balances and Doris, once for
# a consumer and once for an enterprise: its price, who pays, who gets a share, and what is left of a purse.
#
#   [TIMES=1] scripts/test/ideas-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1 bss=1 phone=0
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
tools="$src/scripts/e2e-voice"
docker cp -q "$tools" "$id-core:/tmp/tools"
now=$(($(date +%s) % 10000 * 50000)) # other customers in each run, when Doris is reused
first=$((999703000000000 + now)) start=$(date -u '+%F %T')
code=0
docker exec -e CERT_DIR="$home/certs" "$id-core" python3 /tmp/tools/idea_products.py run --first-imsi "$first" \
    --first-msisdn $((99973000000000 + now)) --state /out/state.json --wait 4 --times "${TIMES:-1}" --threads "${THREADS:-12}" 2>&1 | tee "$out/result.txt" || code=1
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
python3 "$tools/idea_products.py" check --state "$out/state.json" --cdrs "$out/cdrs.tsv" --balances "$out/balances.tsv" |
    tee -a "$out/result.txt" || code=1
# Every second time the people are postpaid: each of them gets a bill (ADR-1071).
docker exec -e CERT_DIR="$home/certs" "$id-core" python3 /tmp/tools/idea_products.py bills --state /out/state.json \
    --period-start "$start" --period-end "$(date -u -d '+1 hour' '+%F %T')" 2>&1 | tee -a "$out/result.txt" || code=1
[ "$code" = 0 ] && echo "PASS  logs: $out"
exit "$code"
