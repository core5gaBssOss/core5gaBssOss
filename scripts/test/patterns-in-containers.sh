#!/usr/bin/env bash
# ADR-1000: patterns of use on the real CHF, product catalogue, provisioning, balances and Doris: a whole day, random use,
# repeated requests, the last cent, a rush on one balance, a limit, a changed product, a pause, and a CHF that is killed.
#
#   scripts/test/patterns-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
#   EACH: customers of each segment for each pattern (10); SEED: repeats the random use of another run
set -euo pipefail
charging=1 bss=1 phone=0
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
tools="$src/scripts/e2e-voice"
docker cp -q "$tools" "$id-core:/tmp/tools"
patterns() { docker exec -e CERT_DIR="$home/certs" "$id-core" python3 /tmp/tools/usage_patterns.py "$@"; }
each=${EACH:-10}
now=$(($(date +%s) % 10000 * 50000)) # other customers in each run, when Doris is reused
first=$((999702000000000 + now))

patterns shared-balances --first-imsi "$first" --each "$each" > "$out/shared.sql"
docker exec -i "$id-pg-chf" psql -q -v ON_ERROR_STOP=1 -U postgres -h 127.0.0.1 -p 5434 -d charging < "$out/shared.sql"
patterns run --first-imsi "$first" --first-msisdn $((99972000000000 + now)) --state /out/state.json --each "$each" --wait 4 \
    ${SEED:+--seed "$SEED"} 2>&1 | tee "$out/result.txt"
docker exec "$id-core" sh -c 'kill -9 $(pidof chf)'
mv "$out/chf.log" "$out/chf-before.log"
start_nf chf; wait_for 20 "$out/chf.log" 'registered with NRF \(HTTP 20[01]\)'
patterns resume --state /out/state.json | tee -a "$out/result.txt"

charges=$(python3 -c 'import json, sys; print(sum(len(c["charges"]) for c in json.load(open(sys.argv[1]))["customers"]))' "$out/state.json")
for _ in $(seq 150); do
    cdrs "SELECT subscriber_identifier, rating_group, IFNULL(reserved_cost, 0), operation FROM chf_cdr.cdr
        WHERE operation IN ('Release', 'Event') AND subscriber_identifier BETWEEN 'imsi-$first' AND 'imsi-$((first + 49999))'" \
        > "$out/cdrs.tsv"
    [ "$(wc -l < "$out/cdrs.tsv")" -ge "$charges" ] && break
    sleep 0.2
done
sleep 2 # a second charge would come now
cdrs "SELECT subscriber_identifier, rating_group, IFNULL(reserved_cost, 0), operation FROM chf_cdr.cdr
    WHERE operation IN ('Release', 'Event') AND subscriber_identifier BETWEEN 'imsi-$first' AND 'imsi-$((first + 49999))'" > "$out/cdrs.tsv"
db -d charging -tAF$'\t' -c 'SELECT id, remaining_value_amount, reserved_value_amount FROM balance_mgmt.bucket' > "$out/balances.tsv"
python3 "$tools/usage_patterns.py" check --state "$out/state.json" --cdrs "$out/cdrs.tsv" --balances "$out/balances.tsv" |
    tee -a "$out/result.txt"
echo "PASS  logs: $out"
