#!/usr/bin/env bash
# Gap ADV-01 of ADR-0860 (ADR-0885): the charging records of a phone's own traffic change its policy.
# The real CHF writes the records of UERANSIM's phone to Doris, the NWDAF makes usage per window of
# them, trains a model and judges the phone with it, the PCF lowers the session's speed, and the
# phone's traffic gets slower. Then the NWDAF is killed: the limit ends all the same.
# The history of 20 other subscribers, on which the model learns too, is written to Doris here.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog \
#       balance-management adrf nwdaf
#   scripts/test/analytics-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1 DATA_MB=10000 # one price for 10 GB; the CHF grants 2 MB of it at a time (ADR-0970), each with a record. MAX_GRANT_MB=0: fails
limit=4000 hold=15 # kbit/s, seconds
change_configs() {
    python3 - "$out" "$home" "$limit" "$hold" "${MAX_GRANT_MB:-2}" <<'EOF'
import json, sys
out, home, limit, hold, max_grant = sys.argv[1:]
c = json.load(open(f"{out}/pcf.json"))
rate = {"uplink": f"{limit} Kbps", "downlink": f"{limit} Kbps"}
c["analytics_actions"] = [{"excepId": "UNEXPECTED_LARGE_RATE_FLOW", "minLevel": 5, "minConfidence": 60,
                           "dnns": ["internet"], "holdSeconds": int(hold), "maxSessionAmbr": rate}]
json.dump(c, open(f"{out}/pcf.json", "w"), indent=1)
c = json.load(open(f"{out}/chf.json"))
c["max_volume_grant_megabytes"] = int(max_grant)
json.dump(c, open(f"{out}/chf.json", "w"), indent=1)
c = json.load(open(f"{home}/config/nwdaf.json"))
c["usage_model"].update(window_seconds=10, refresh_seconds=2, lookback_seconds=60, history_days=1,
                        training_max_rows=5000000, floor_octets=1000000, min_inferences=1000000)
c["notification_interval_seconds"] = 2
c["data_collection"]["via_dccf"] = False
c["ml_model_provision"].update(events=["ABNORMAL_BEHAVIOUR"], retry_seconds=2)
c["mtlf"].update(events=["ABNORMAL_BEHAVIOUR"], check_interval_seconds=2)
c["training"].update(python="/opt/nwdaf-training/.venv/bin/python3",
                     script=f"{home}/nfs/nwdaf/training/train_nf_load.py", workdir="/tmp/training")
json.dump(c, open(f"{out}/nwdaf.json", "w"), indent=1)
c.update(role="mtlf", port=7797, metrics_bind_address="0.0.0.0:9486", self_base_url="https://127.0.0.1:7797")
json.dump(c, open(f"{out}/nwdaf-mtlf.json", "w"), indent=1)
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
trap 'docker rm -f "$id-anlf" "$id-mtlf" "$id-pg-adrf" >/dev/null 2>&1 || true; cleanup' EXIT

# The trainer's Python as in deploy/docker/nwdaf.Dockerfile.
docker build -q -t 5gc-analytics-test:26.04 -f - "$src/nfs/nwdaf/training" > "$out/image.log" 2>&1 <<EOD || fail "the trainer's image"
FROM $image
RUN apt-get update && apt-get install -y --no-install-recommends python3 python3-venv ca-certificates && rm -rf /var/lib/apt/lists/*
COPY requirements.txt /opt/nwdaf-training/
RUN python3 -m venv /opt/nwdaf-training/.venv && /opt/nwdaf-training/.venv/bin/pip install --no-cache-dir -q -r /opt/nwdaf-training/requirements.txt
EOD
for db in chf_features:nfs/chf/schema.features.doris.sql adrf_data:nfs/adrf/schema.doris.sql; do
    cdrs "CREATE DATABASE IF NOT EXISTS ${db%%:*}"
    docker exec -i "$doris" mysql -h 127.0.0.1 -P 9030 -u root "${db%%:*}" < "$src/${db#*:}" > "$out/doris-schema.log" 2>&1 ||
        fail "Doris schema ${db%%:*}"
done

now=$(cdrs 'SELECT UNIX_TIMESTAMP(NOW())')
python3 - "$now" > "$out/history.sql" <<'EOF'
import sys
now, rows, totals = int(sys.argv[1]), [], [0] * 20
info = '{"PDUSession":{"pduSessionInformation":{"dnnId":"internet"}}}'
for w in range(180):
    for i in range(20):
        totals[i] += 1500000 + 100000 * ((w * 7 + i * 3) % 10)
        at = f"FROM_UNIXTIME({now - (180 - w) * 10})"
        rows.append(f"(DATE({at}),'imsi-9997008860{i:05}','adv01-{now}-{i}',{w + 1},'PDU','Update',1,{totals[i]},{at},'PDUSession','{info}')")
print("DELETE FROM chf_cdr.cdr WHERE subscriber_identifier LIKE 'imsi-9997008860%' AND recorded_date >= DATE_SUB(CURDATE(), INTERVAL 1 DAY);")
# The phone of this test: what an earlier test did with its number would be reported as abnormal.
print("DELETE FROM chf_features.subscriber_features WHERE subscriber_identifier = 'imsi-999700000000001' AND feature_date >= DATE_SUB(CURDATE(), INTERVAL 1 DAY);")
print("DELETE FROM chf_cdr.cdr WHERE subscriber_identifier = 'imsi-999700000000001' AND recorded_date >= DATE_SUB(CURDATE(), INTERVAL 1 DAY);")
print("DELETE FROM chf_features.subscriber_usage WHERE window_seconds = 10 AND window_start >= DATE_SUB(CURDATE(), INTERVAL 2 DAY);")
print("INSERT INTO chf_cdr.cdr (recorded_date, subscriber_identifier, charging_data_ref, invocation_sequence_number, service_type,"
      " operation, rating_group, used_total_volume, recorded_at, charging_information_type, service_charging_information) VALUES")
print(",\n".join(rows) + ";")
EOF
docker exec -i "$doris" mysql -h 127.0.0.1 -P 9030 -u root < "$out/history.sql" || fail "history"

docker run -d --name "$id-pg-adrf" --network "container:$id-core" -e PGPORT=5438 \
    -e POSTGRES_USER=adrf -e POSTGRES_PASSWORD=adrf -e POSTGRES_DB=adrf \
    -v "$src/nfs/adrf/schema.sql:/docker-entrypoint-initdb.d/schema.sql:ro" postgres:16-alpine >/dev/null
for _ in $(seq 100); do
    docker exec "$id-pg-adrf" psql -U adrf -h 127.0.0.1 -p 5438 -c 'select 1' >/dev/null 2>&1 && break
    sleep 0.2
done
run() { # container, program, environment
    docker run -d --init --name "$id-$1" --network "container:$id-core" -v "$home:$home:ro" -v "$build/nfs:$build/nfs:ro" \
        -v "$build/libs:$build/libs:ro" -v "$out:/out" "${@:3}" 5gc-analytics-test:26.04 \
        sh -c "exec '$build/nfs/$2/$2' > /out/$1.log 2>&1" >/dev/null
}
docker exec -d -e ADRF_DORIS_HOST="$doris" "$id-core" sh -c "sed 's/\"host\": \"127.0.0.1\"/\"host\": \"$doris\"/' $home/config/adrf.json > /out/adrf.json
    ADRF_CONFIG_FILE=/out/adrf.json exec '$build/nfs/adrf/adrf' > /out/adrf.log 2>&1"
wait_for 20 "$out/adrf.log" 'registered with NRF \(HTTP 20[01]\)'
run anlf nwdaf -e NWDAF_CONFIG_FILE=/out/nwdaf.json -e NWDAF_FEATURE_STORE_HOST="$doris"
run mtlf nwdaf -e NWDAF_CONFIG_FILE=/out/nwdaf-mtlf.json -e NWDAF_FEATURE_STORE_HOST="$doris"
wait_for 30 "$out/pcf.log" 'subscribed to ABNORMAL_BEHAVIOUR at the NWDAF'

# A little traffic in every window, while the model is trained.
docker exec -d "$id-dn" iperf3 -s
sleep 0.5
speed() { # name, iperf3 arguments: kbit/s received
    docker exec "$id-ran" timeout 40 iperf3 -c "$dn" -B "$ue_ip" -R -f k "${@:2}" > "$out/$1.txt" || fail "iperf3 $1"
    awk '/receiver/ {for (i = 2; i <= NF; i++) if ($i == "Kbits/sec") print int($(i - 1))}' "$out/$1.txt"
}
for i in 1 2 3 4 5 6; do speed "light-$i" -b 2M -t 8 >/dev/null; sleep 2; done
wait_for 60 "$out/anlf.log" 'ML model [0-9]+ for ABNORMAL_BEHAVIOUR (provisioned|updated)'
grep -oE 'model [0-9]+ for ABNORMAL_BEHAVIOUR stored.*data_source=[a-z_]+' "$out/mtlf.log"
! grep -q 'the NWDAF reports' "$out/pcf.log" || fail "reported before anything abnormal happened"

fast=$(speed burst -b 60M -t 8)
echo "burst: $fast kbit/s"
[ "$fast" -gt $((limit * 5)) ] || fail "the phone was slow before any limit"
wait_for 30 "$out/pcf.log" 'the NWDAF reports UNEXPECTED_LARGE_RATE_FLOW .* for imsi-999700000000001 on internet -- its sessions are limited'
grep -oE 'the NWDAF reports.*' "$out/pcf.log" | head -1
grep -q 'imsi-9997008860' "$out/pcf.log" && fail "a subscriber with usual usage was reported"
wait_for 10 "$out/upf.log" 'applied Update QER for TEID 0x1'
docker kill "$id-anlf" "$id-mtlf" >/dev/null
echo "the NWDAF is killed"
slow=$(speed limited -t 6 -O 2)
echo "limited: $slow kbit/s, the limit is $limit"
[ "$slow" -le $((limit * 105 / 100)) ] && [ "$slow" -ge $((limit * 70 / 100)) ] || fail "the phone is not held to the limit"
wait_for $((hold + 20)) "$out/pcf.log" 'nothing abnormal of imsi-999700000000001 on internet any more'
sleep 1
again=$(speed after -b 60M -t 3)
echo "after the limit: $again kbit/s"
[ "$again" -gt $((limit * 5)) ] || fail "the phone did not get its speed back"
echo "PASS: the phone's charging records changed its policy, and the change ended without the NWDAF  logs: $out"
