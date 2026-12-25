#!/usr/bin/env bash
# Gap ADV-02 of ADR-0860: paid SMS between two phones whose SMS protocols are not ours. CP, RP and TP (TS 24.011, TS 23.040)
# are libosmocore's; UERANSIM carries their messages over NAS and the radio. The SMS go through the real AMF, SMSF and SMSC.
#
#   docker build -t 5gc-osmocom-sms-peer:local scripts/test/osmocom-sms
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management smsf smsc
#   scripts/test/sms-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1 phone=0
# shellcheck disable=SC2329 # called by the script below
change_configs() {
    python3 - "$home/config" "$out" <<'PY'
import json, sys
config, out = sys.argv[1:]
c = json.load(open(config + "/smsc.json"))
c["database_url"] = "postgresql://udr:udr@127.0.0.1:5437/smsc"
c["delivery"]["poll_interval_ms"] = 200
json.dump(c, open(out + "/smsc.json", "w"), indent=1)
PY
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
peer=5gc-osmocom-sms-peer:local sc=99970000000
first=999700000000001 a=999700000000111 b=999700000000112 number_a=99971000000111 number_b=99971000000112
trap 'exec 5>&- 6>&-; docker rm -f "$id-a" "$id-b" "$id-a-sms" "$id-b-sms" >/dev/null 2>&1 || true; cleanup' EXIT

api() { docker exec "$id-core" curl -sf --http2 --cacert "$home/certs/ca/ca.crt" --cert "$home/certs/smsf/cert.pem" \
    --key "$home/certs/smsf/key.pem" -H 'content-type: application/json' "$@"; }
catalog=https://127.0.0.1:7785/tmf-api/productCatalogManagement/v4
price=$(api -X POST $catalog/productOfferingPrice -d '{"name": "SMS", "priceType": "usage", "lifecycleStatus": "Active",
    "unitOfMeasure": {"amount": 1, "units": "unit"}, "price": {"unit": "EUR", "value": 0.05},
    "prodSpecCharValueUse": [{"id": "rg-sms", "name": "ratingGroup", "productSpecCharacteristicValue": [{"value": 5}]}]}' |
    python3 -c 'import json, sys; print(json.load(sys.stdin)["id"])')
api -X POST $catalog/productOffering -d '{"name": "SMS", "lifecycleStatus": "Active", "isSellable": true,
    "productOfferingPrice": [{"id": "'"$price"'"}]}' >/dev/null
docker exec -e SKIP_CATALOG=1 -e SUPI_FIRST=$a -e SUBSCRIBERS=2 -e FUND_AMOUNT=10 -w "$home" "$id-core" \
    scripts/e2e-voice/seed-voice-data-offering.sh > "$out/seed2.log" 2>&1 || fail "balances not created"
sql() { docker exec -i "$id-pg" psql -q -v ON_ERROR_STOP=1 -U udr -h 127.0.0.1 -p 5437 -d "$1"; }
sql udr > "$out/subscribers.log" 2>&1 <<SQL || fail "subscribers not created"
DO \$\$
DECLARE t text; c text; cols text;
BEGIN
    FOR t, c IN SELECT table_name, column_name FROM information_schema.columns JOIN information_schema.tables USING (table_schema, table_name)
        WHERE table_schema = 'public' AND table_type = 'BASE TABLE' AND column_name IN ('ue_id', 'subscriber_id')
    LOOP
        SELECT string_agg(CASE WHEN column_name = c THEN '''imsi-'' || ($a + n)::text' ELSE quote_ident(column_name) END, ', ' ORDER BY ordinal_position) INTO cols
            FROM information_schema.columns WHERE table_schema = 'public' AND table_name = t;
        EXECUTE format('INSERT INTO %I SELECT %s FROM %I, generate_series(0, 1) n WHERE %I = ''imsi-$first'' ON CONFLICT DO NOTHING', t, cols, t, c);
    END LOOP;
END \$\$;
UPDATE udr_provisioned_data SET am_data = jsonb_set(am_data::jsonb, '{gpsis}', jsonb_build_array('msisdn-' || CASE ue_id WHEN 'imsi-$a' THEN '$number_a' ELSE '$number_b' END))
    WHERE ue_id IN ('imsi-$a', 'imsi-$b') AND am_data IS NOT NULL;
INSERT INTO udr_identity_data VALUES ('msisdn-$number_a', '{"supiList": ["imsi-$a"]}'), ('msisdn-$number_b', '{"supiList": ["imsi-$b"]}');
CREATE DATABASE smsc;
SQL
start_nf smsf; wait_for 20 "$out/smsf.log" 'registered with NRF \(HTTP 20[01]\)'
docker exec -d -e SMSC_CONFIG_FILE=/out/smsc.json "$id-core" sh -c "exec '$build/nfs/smsc/smsc' > /out/smsc.log 2>&1"
wait_for 20 "$out/smsc.log" 'registered with NRF \(HTTP 20[01]\)'
sleep 1 # the CHF reads the prices every second
started=$(cdrs "SELECT NOW()")

docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
start_phone() { # a or b, IMSI
    docker run -d --init --name "$id-$1" --network "$id" --cap-add NET_ADMIN --device /dev/net/tun \
        -v "$ransim:/ransim:ro" -v "$out:/out" "$image" sleep infinity >/dev/null
    { sed "s/imsi-$first/imsi-$2/" "$out/ue.yaml"; echo "smsSocket: /out/$1.nas"; } > "$out/ue-$1.yaml"
    docker exec -d "$id-$1" sh -c "exec /ransim/nr-ue -c /out/ue-$1.yaml > /out/ue-$1.log 2>&1"
    wait_for 30 "$out/ue-$1.log" 'TUN interface\[uesimtun[0-9]+, 10\.45\..*is up'
    grep -q 'SMS over NAS is allowed' "$out/ue-$1.log" || fail "phone $1 may not use SMS"
    mkfifo "$out/$1.in"
    docker run -i --rm --name "$id-$1-sms" --network none -v "$out:/out" $peer \
        sms_phone "/out/$1.nas" $sc < "$out/$1.in" > "$out/sms-$1.txt" 2> "$out/sms-$1.err" &
}
start_phone a $a; exec 5> "$out/a.in"
start_phone b $b; exec 6> "$out/b.in"
wait_for 20 "$out/sms-a.txt" ready; wait_for 20 "$out/sms-b.txt" ready
echo "both phones registered, SMS over NAS allowed"

long=$(python3 -c "print(('The quick brown fox (1 of 2) @ 5 pounds: ' * 4)[:160].rstrip())")
echo "$number_b Hello from a" >&5
wait_for 20 "$out/sms-b.txt" "^received \+?$number_a Hello from a\$"
echo "$number_a Hello back, from b" >&6
wait_for 20 "$out/sms-a.txt" "^received \+?$number_b Hello back, from b\$"
echo "$number_b $long" >&5
wait_for 20 "$out/sms-b.txt" "^received \+?$number_a The quick"
grep -qF "$long" "$out/sms-b.txt" || fail "the text of 160 characters came with changes"
for n in 1 2 3 4 5; do echo "$number_b number $n" >&5; sleep 0.3; done
wait_for 20 "$out/sms-b.txt" 'number 5$'
wait_for 20 "$out/sms-a.txt" '^sent 6$'
echo "8 SMS arrived, with their text and the sender's number"
for p in a b; do # what the data sessions hold goes back
    docker exec "$id-$p" /ransim/nr-cli "imsi-${!p}" -e 'deregister switch-off' >/dev/null || fail "phone $p does not leave"
done
python3 "$src/scripts/test/sms_checks.py" "$id-core" "$id-pg-chf" "$doris" "$home/certs" "$started" imsi-$a 7 imsi-$b 1 | tee "$out/result.txt"
echo "PASS: two phones of another vendor text each other, and pay for it  logs: $out"
