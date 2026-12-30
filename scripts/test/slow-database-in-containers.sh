#!/usr/bin/env bash
# ADR-0974: VoNR and VoLTE calls charged over four Diameter connections while the database of the balances is slow to
# commit for some seconds, as on a disk that is busy. Says how many calls got no answer within the five seconds that
# their client waits, and compares every charge with the calls.
#
#   scripts/test/slow-database-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
#   LANES=1: as before ADR-0974 (default: config/chf.json)  DELAY: seconds a commit takes in that time (1.0)
#   SLOW_SECONDS (15)  RATE: calls a second (20)  CALLS (700)
set -euo pipefail
charging=1 phone=0
delay="${DELAY:-1.0}" slow_seconds="${SLOW_SECONDS:-15}" first=999700000000001 subscribers=20000
change_configs() {
    [ -z "${LANES:-}" ] || sed -i -E "s/(\"diameter_lanes_per_connection\": )[0-9]+/\1$LANES/" "$out/chf.json"
    grep -o '"diameter_lanes_per_connection": [0-9]*' "$out/chf.json"
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
docker exec -i "$id-pg-chf" psql -q -v ON_ERROR_STOP=1 -U postgres -h 127.0.0.1 -p 5434 -d charging <<'SQL'
CREATE TABLE public.slow_commit (seconds double precision);
CREATE FUNCTION public.slow_commit() RETURNS trigger LANGUAGE plpgsql AS
$$BEGIN PERFORM pg_sleep(seconds) FROM public.slow_commit; RETURN NULL; END$$;
CREATE CONSTRAINT TRIGGER slow_commit AFTER INSERT ON balance_mgmt.idempotent_request
    DEFERRABLE INITIALLY DEFERRED FOR EACH ROW EXECUTE FUNCTION public.slow_commit();
SQL
db -d charging -c "INSERT INTO balance_mgmt.bucket(id, usage_type, remaining_value_unit, remaining_value_amount, status, is_shared)
    SELECT 'imsi-' || n, 'monetary', 'EUR', 1000, 'active', false
    FROM generate_series($first, $((first + subscribers - 1))) n ON CONFLICT (id) DO NOTHING"
started=$(cdrs "SELECT NOW()")
python3 - "$src/scripts/e2e-voice/service-traffic.json" "$out/service-traffic.json" "$subscribers" "${RATE:-20}" "${CALLS:-700}" <<'PY'
import json, sys
c = json.load(open(sys.argv[1]))
c["services"] = [dict(s, subscribers=int(sys.argv[3]), rating_group=12) for s in c["services"] if s["protocol"] == "ro"]
c.update(calls_per_second=float(sys.argv[4]), max_calls=int(sys.argv[5]), report_seconds=5)
del c["sms"]
json.dump(c, open(sys.argv[2], "w"), indent=1)
PY
docker cp -q "$build/tools/service-traffic-gen/service-traffic-gen" "$id-core:/tmp/"
docker exec -w "$home" "$id-core" /tmp/service-traffic-gen /out/service-traffic.json \
    > "$out/traffic.log" 2>&1 &
traffic=$!
sleep 5
db -d charging -c "INSERT INTO public.slow_commit VALUES ($delay)"
sleep "$slow_seconds"
db -d charging -c "DELETE FROM public.slow_commit"
wait "$traffic" || true # it says itself that calls failed
sleep 2
python3 - "$out/traffic.log" <<'PY' | tee "$out/result.txt"
import json, sys
r = [json.loads(l) for l in open(sys.argv[1]) if l.startswith("{")][-1]
print("calls started over 1 s late: %s" % r["late_calls"])
for name, s in r["services"].items():
    print(name, json.dumps(s))
PY
cdrs "SELECT COUNT(*), SUM(operation = 'Release') FROM chf_cdr.cdr WHERE rating_group = 12 AND recorded_at >= '$started'" |
    awk '{print "CDRs: " $1 ", final: " $2}' | tee -a "$out/result.txt"
echo "logs: $out"
