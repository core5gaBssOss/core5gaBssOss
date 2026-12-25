#!/usr/bin/env bash
# Gap BSS-04 of ADR-0860 (ADR-0862), with the real CHF, balance management, PostgreSQL, Valkey and Doris: 200 SMS are charged
# while answers get lost and the CHF and the balance management are killed (SIGKILL) and started by turns. At the end each
# delivered SMS is paid once, no other one is, and no money is held.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management
#   scripts/test/sms-charging-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1 phone=0
export SUBSCRIBERS=10
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
first=999700000000001 count=200
api() { docker exec "$id-core" curl -sf --http2 --cacert "$home/certs/ca/ca.crt" --cert "$home/certs/smsf/cert.pem" \
    --key "$home/certs/smsf/key.pem" -H 'content-type: application/json' "$@"; }
catalog=https://127.0.0.1:7785/tmf-api/productCatalogManagement/v4
price=$(api -X POST $catalog/productOfferingPrice -d '{"name": "SMS", "priceType": "usage", "lifecycleStatus": "Active",
    "unitOfMeasure": {"amount": 1, "units": "unit"}, "price": {"unit": "EUR", "value": 0.05},
    "prodSpecCharValueUse": [{"id": "rg-sms", "name": "ratingGroup", "productSpecCharacteristicValue": [{"value": 5}]}]}' |
    python3 -c 'import json, sys; print(json.load(sys.stdin)["id"])')
api -X POST $catalog/productOffering -d '{"name": "SMS", "lifecycleStatus": "Active", "isSellable": true,
    "productOfferingPrice": [{"id": "'"$price"'"}]}' >/dev/null
sleep 2 # the CHF reads the prices every second
started=$(cdrs "SELECT NOW()")
cp "$src/scripts/test/sms_charging_client.py" "$out/"
docker exec "$id-core" python3 /out/sms_charging_client.py "$home/certs" $first $SUBSCRIBERS $count 25 > "$out/client.json" 2> "$out/client.err" &
client=$!
kills=0
again() { # program, directory: killed, and back after a second
    docker exec "$id-core" pkill -9 -x "${1:0:15}" || fail "$1 does not run"
    mv "$out/$1.log" "$out/$1.$kills.log"; kills=$((kills + 1))
    sleep 1; start_nf "$1" "$2"
}
sleep 2
while kill -0 $client 2>/dev/null && [ $kills -lt 10 ]; do
    again chf nfs; sleep 2.3
    again balance-management bss; sleep 1.7
done
wait $client || { cat "$out/client.err"; fail "the client gave up"; }
cat "$out/client.json"
echo "the CHF and the balance management were killed $kills times"
[ $kills -ge 6 ] || fail "too few to say anything"
for _ in $(seq 60); do # what was open is settled every settlement_retry_seconds
    held=$(db -d charging -t -A -c "SELECT COALESCE(SUM(reserved_value_amount), 0) FROM balance_mgmt.bucket WHERE id LIKE 'imsi-%'")
    [ "$(python3 -c "print($held < 0.000001)")" = True ] && break
    sleep 0.5
done
db -d charging -t -A -F ' ' -c "SELECT id, 1000000 - remaining_value_amount, reserved_value_amount FROM balance_mgmt.bucket WHERE id LIKE 'imsi-%' ORDER BY id" > "$out/balances.txt"
python3 - "$out" <<'PY' || fail "the money is not right"
import decimal, json, sys
out, bad = sys.argv[1], 0
wanted = json.loads(open(out + "/client.json").read())["delivered"]
paid = held = decimal.Decimal(0)
for line in open(out + "/balances.txt"):
    supi, p, h = line.split()
    p, h = decimal.Decimal(p), decimal.Decimal(h)
    paid += p; held += h
    if p != wanted.get(supi, 0) * decimal.Decimal("0.05") or h != 0:
        bad += 1
        print(f"{supi}: {wanted.get(supi, 0)} SMS delivered, paid {p}, held {h}")
print(f"{sum(wanted.values())} SMS delivered at 0.05 EUR; the balances paid {paid.normalize()} EUR, held {held.normalize()}")
sys.exit(bad > 0)
PY
for _ in $(seq 50); do
    read -r records sessions < <(cdrs "SELECT COUNT(*), COUNT(DISTINCT charging_data_ref) FROM chf_cdr.cdr WHERE recorded_at >= '$started'
        AND nf_consumer_node_functionality = 'SMSF' AND operation = 'Release' AND subscriber_identifier LIKE 'imsi-99970%'")
    [ "$sessions" -ge $count ] && break
    sleep 0.3
done
echo "charging records of ended SMS: $records, different ones $sessions"
[ "$records" = "$sessions" ] && [ "$sessions" -ge $count ] || fail "records are missing or double"
echo "PASS  logs: $out"
