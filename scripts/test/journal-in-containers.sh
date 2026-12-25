#!/usr/bin/env bash
# Gap BSS-03 of ADR-0860 (ADR-0861): 16 phones have traffic. Doris is killed, the charging goes on without it, then the CHF is
# killed too. Both come back. At the end every charging record is in Doris once, without a hole in the numbers of any session,
# for exactly the octets that the UPF counted, and the balances paid that and hold nothing.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management
#   scripts/test/journal-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
#
# It starts a Doris of its own, because it kills it: about two minutes more.
set -euo pipefail
unset DORIS_CONTAINER
charging=1
export DATA_MB="${DATA_MB:-1}" SUBSCRIBERS=16
first=999700000000001 more=999700000000101
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
core_do() { docker exec "$id-core" sh -c "$1"; }

SKIP_CATALOG=1 docker exec -e SKIP_CATALOG=1 -e SUPI_FIRST=$more -e SUBSCRIBERS=$((SUBSCRIBERS - 1)) -w "$home" "$id-core" \
    scripts/e2e-voice/seed-voice-data-offering.sh > "$out/seed2.log" 2>&1 || fail "balances not created"
docker exec -i "$id-pg" psql -q -v ON_ERROR_STOP=1 -U udr -h 127.0.0.1 -p 5437 -d udr > "$out/subscribers.log" 2>&1 <<SQL || fail "subscribers not created"
DO \$\$
DECLARE t text; c text; cols text;
BEGIN
    FOR t, c IN SELECT table_name, column_name FROM information_schema.columns JOIN information_schema.tables USING (table_schema, table_name)
        WHERE table_schema = 'public' AND table_type = 'BASE TABLE' AND column_name IN ('ue_id', 'subscriber_id')
    LOOP
        SELECT string_agg(CASE WHEN column_name = c THEN '''imsi-'' || ($more + n)::text' ELSE quote_ident(column_name) END, ', ' ORDER BY ordinal_position) INTO cols
            FROM information_schema.columns WHERE table_schema = 'public' AND table_name = t;
        EXECUTE format('INSERT INTO %I SELECT %s FROM %I, generate_series(0, $((SUBSCRIBERS - 2))) n WHERE %I = ''imsi-$first'' ON CONFLICT DO NOTHING', t, cols, t, c);
    END LOOP;
END \$\$;
SQL
sed "s/imsi-$first/imsi-$more/" "$out/ue.yaml" > "$out/more.yaml"
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/more.yaml -n 15 > /out/more.log 2>&1'
up() { grep -oE 'uesimtun[0-9]+, 10\.45\.[0-9.]+' "$out/more.log" 2>/dev/null | grep -oE '[0-9.]+$' | sort -u; }
for _ in $(seq 200); do [ "$(up | wc -l)" -ge 15 ] && break; sleep 0.2; done
[ "$(up | wc -l)" -ge 15 ] || fail "only $(up | wc -l) of 15 phones have a session"

# 2.4 Mbit/s to each phone until the file goes away
# shellcheck disable=SC2046 # one argument for each address
docker exec -d "$id-dn" python3 -c "
import os, socket, sys, time
open('/tmp/load', 'w').close()
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
while os.path.exists('/tmp/load'):
    for a in sys.argv[1:]: s.sendto(b'x' * 1200, (a, 9))
    time.sleep(0.004)" "$ue_ip" $(up)
updates() { cat "$out"/smf*.log | grep -c 'Nchf_ConvergedCharging_Update succeeded' || true; }
more_updates() { # how many, seconds, what for
    local goal=$(($(updates) + $1))
    for _ in $(seq $(($2 * 5))); do [ "$(updates)" -ge $goal ] && return 0; sleep 0.2; done
    fail "$3: too few usage reports"
}
more_updates 20 20 "before the fault"

echo "== Doris is killed, charging goes on"
docker kill "$doris" >/dev/null
more_updates 40 40 "without Doris"
echo "usage reports charged so far: $(updates)"
echo "== the CHF is killed too"
waiting=$(core_do 'cat /tmp/cdr/*.rows 2>/dev/null | grep -c "ConvergedCharging" || true')
core_do 'pkill -9 -x chf'
mv "$out/chf.log" "$out/chf.before.log"
echo "records that only the CHF's journal has: $waiting"
[ "$waiting" -ge 40 ] || fail "the journal does not have them"
sleep 3
docker start "$doris" >/dev/null
for _ in $(seq 240); do [ "$(cdrs 'SELECT COUNT(*) FROM chf_cdr.cdr' 2>/dev/null || true)" != "" ] && break; sleep 0.5; done
start_nf chf; wait_for 60 "$out/chf.log" 'registered with NRF \(HTTP 20[01]\)'
echo "== both are back"
wait_for 60 "$out/chf.log" 'CDR\(s\) from the journal are in Doris'
grep -oE '[0-9]+ CDR\(s\) from the journal are in Doris' "$out/chf.log" | head -3
more_updates 16 60 "after both came back"

echo "== all phones leave, and what was charged"
docker exec "$id-dn" rm -f /tmp/load; sleep 1
for phone in $first $(seq $more $((more + SUBSCRIBERS - 2))); do
    docker exec "$id-ran" /ransim/nr-cli "imsi-$phone" -e 'deregister switch-off' >/dev/null || fail "imsi-$phone does not leave"
done
sessions=$(grep -hoE 'uesimtun[0-9]+, 10\.' "$out/ue.log" "$out/more.log" | wc -l)
for _ in $(seq 150); do
    upf_total=$(sed -nE 's/.*reporting final usage: ([0-9]+) octets.*/\1/p' "$out/upf.log" | awk '{s += $1} END {printf "%d", s}')
    read -r total rows refs < <(cdrs "SELECT COALESCE(SUM(used_total_volume), 0), COUNT(*), COUNT(DISTINCT charging_data_ref) FROM chf_cdr.cdr WHERE operation = 'Release'")
    [ "$total" = "$upf_total" ] && [ "$rows" -ge "$sessions" ] && break
    sleep 0.3
done
read -r all different holes < <(cdrs "SELECT SUM(n), SUM(d), SUM(hi - lo + 1 - numbers) FROM (SELECT COUNT(*) n, COUNT(DISTINCT invocation_sequence_number) numbers,
    COUNT(DISTINCT CONCAT(invocation_sequence_number, '/', COALESCE(rating_group, -1))) d, -- one for each service (ADR-0892)
    MIN(invocation_sequence_number) lo, MAX(invocation_sequence_number) hi FROM chf_cdr.cdr GROUP BY charging_data_ref) x")
cost=$(cdrs "SELECT ROUND(SUM(reserved_cost), 4) FROM chf_cdr.cdr WHERE operation = 'Release'")
read -r held paid < <(db -d charging -t -A -F ' ' -c "SELECT COALESCE(SUM(reserved_value_amount), 0), SUM(1000000 - remaining_value_amount) FROM balance_mgmt.bucket WHERE id LIKE 'imsi-%'")
echo "sessions: $sessions opened by the phones, $refs ended, in $rows records"
echo "all charging records: $all, different ones $different, missing in the numbering $holes"
echo "octets: the UPF counted $upf_total, the charging records have $total"
grep -c 'CDR SEQUENCE GAP' "$out/chf.log" > "$out/gaps.txt" || true
echo "money: the records cost $cost, the balances paid $paid, held $held"
[ "$total" = "$upf_total" ] && [ "$upf_total" -gt 0 ] || fail "charged is not what the UPF counted"
[ "$all" = "$different" ] || fail "a record is there twice"
[ "$holes" = 0 ] || fail "records are missing"
[ "$(cat "$out/gaps.txt")" = 0 ] || fail "the CHF raised a false alarm for missing records"
[ "$rows" = "$refs" ] && [ "$sessions" = "$refs" ] || fail "a session was not ended, or twice"
python3 -c "import sys; sys.exit(not (abs($held) < 0.001 and abs($cost - $paid) < 0.01 * $rows and $paid > 0))" || fail "the money does not agree"
echo "PASS  logs: $out"
