#!/usr/bin/env bash
# Gap OPS-03 of ADR-0860 (ADR-0888): two CHFs share their state. 30 phones have traffic with small
# grants, so that the SMF asks for more many times a second. The first CHF is killed (SIGKILL) in the
# middle of that and while more phones connect. The second takes over. At the end each session is
# charged once, for exactly the octets that the UPF counted, and no money is held.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management
#   scripts/test/failover-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
#
# FAULT=hang: the first CHF is stopped (SIGSTOP) and goes on 12 s later, as a host that was away.
set -euo pipefail
charging=1
export DATA_MB="${DATA_MB:-1}" SUBSCRIBERS=31
fault="${FAULT:-kill}"
first=999700000000001 more=999700000000101 # the phone of phone-in-containers.sh, and the others
change_configs() {
    python3 - "$out" <<'PY'
import json, sys
out = sys.argv[1]
for nf in ("smf", "pcf"):
    c = json.load(open(f"{out}/{nf}.json"))
    c["sbi_alternatives"] = [{"api_root": "https://127.0.0.1:7784", "alternatives": ["https://127.0.0.1:7984"],
                              "answer_timeout_ms": 3000}]
    json.dump(c, open(f"{out}/{nf}.json", "w"), indent=1)
c = json.load(open(f"{out}/chf.json"))
c.update(port=7984, metrics_bind_address="0.0.0.0:9672", diameter_port=4068, cap_port=3105)
json.dump(c, open(f"{out}/chf2.json", "w"), indent=1)
PY
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
started=$(cdrs "SELECT NOW()")
core_do() { docker exec "$id-core" sh -c "$1"; }

core_do 'mkdir -p /tmp/cdr2'
docker exec -d -e CHF_CONFIG_FILE=/out/chf2.json -e CHF_CDR_JOURNAL_DIR=/tmp/cdr2 -e CHF_DORIS_HOST="$doris" "$id-core" \
    sh -c "exec '$build/nfs/chf/chf' > /out/chf2.log 2>&1"
wait_for 20 "$out/chf2.log" 'registered with NRF \(HTTP 20[01]\)'
SKIP_CATALOG=1 docker exec -e SKIP_CATALOG=1 -e SUPI_FIRST=$more -e SUBSCRIBERS=$((SUBSCRIBERS - 1)) -w "$home" "$id-core" \
    scripts/e2e-voice/seed-voice-data-offering.sh > "$out/seed2.log" 2>&1 || fail "balances not created"
# The others are copies of the second test subscriber that the UDR creates, but with 5G-AKA as the first one has.
docker exec -i "$id-pg" psql -q -v ON_ERROR_STOP=1 -U udr -h 127.0.0.1 -p 5437 -d udr > "$out/subscribers.log" 2>&1 <<SQL || fail "subscribers not created"
DO \$\$
DECLARE t text; c text; cols text; n int;
BEGIN
    FOR t, c IN SELECT table_name, column_name FROM information_schema.columns JOIN information_schema.tables USING (table_schema, table_name)
        WHERE table_schema = 'public' AND table_type = 'BASE TABLE' AND column_name IN ('ue_id', 'subscriber_id')
    LOOP
        SELECT string_agg(CASE WHEN column_name = c THEN '\$1' ELSE quote_ident(column_name) END, ', ' ORDER BY ordinal_position) INTO cols
            FROM information_schema.columns WHERE table_schema = 'public' AND table_name = t;
        FOR n IN 0..$((SUBSCRIBERS - 2)) LOOP
            EXECUTE format('INSERT INTO %I SELECT %s FROM %I WHERE %I = \$2 ON CONFLICT DO NOTHING', t, cols, t, c)
                USING 'imsi-' || ($more + n)::text,
                      CASE t WHEN 'udr_authentication_subscription' THEN 'imsi-$first' ELSE 'imsi-999700000000002' END;
        END LOOP;
    END LOOP;
    -- ADR-1018: the encrypted SIM keys of the first belong to it alone; these are the same in the clear (TS 35.207 test
    -- set 1), as a customer of an earlier release has them.
    UPDATE udr_authentication_subscription SET data = data - 'protectionParameterId' ||
        '{"encPermanentKey": "465b5ce8b199b49faa5f0a2ee238a6bc", "encOpcKey": "cd63cb71954a9f4e48a5994e37a02baf"}'
        WHERE ue_id >= 'imsi-$more' AND ue_id <= 'imsi-' || ($more + $((SUBSCRIBERS - 2)))::text;
END \$\$;
SQL
sed "s/imsi-$first/imsi-$more/" "$out/ue.yaml" > "$out/more.yaml"
sed "s/imsi-$first/imsi-$((more + 15))/" "$out/ue.yaml" > "$out/late.yaml"
up() { grep -oE 'uesimtun[0-9]+, 10\.45\.[0-9.]+' "$1" 2>/dev/null | grep -oE '[0-9.]+$' | sort -u; }
wait_up() { # log, phones, seconds
    for _ in $(seq $(($3 * 5))); do [ "$(up "$1" | wc -l)" -ge "$2" ] && return 0; sleep 0.2; done
    fail "only $(up "$1" | wc -l) of $2 phones have a session"
}
echo "== 15 more phones connect"
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/more.yaml -n 15 > /out/more.log 2>&1'
wait_up "$out/more.log" 15 40

load() { # seconds, addresses: 2.4 Mbit/s to each
    docker exec -d "$id-dn" python3 -c "
import socket, sys, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); end = time.time() + float(sys.argv[1])
while time.time() < end:
    for a in sys.argv[2:]: s.sendto(b'x' * 1200, (a, 9))
    time.sleep(0.004)" "$@"
}
# shellcheck disable=SC2046 # one argument for each address
load 24 "$ue_ip" $(up "$out/more.log")
updates() { count "$out/smf.log" 'Nchf_ConvergedCharging_Update succeeded'; }
for _ in $(seq 60); do [ "$(updates)" -gt 20 ] && break; sleep 0.2; done
before=$(updates)
[ "$before" -gt 20 ] || fail "only $before usage reports before the fault"
[ "$(count "$out/chf2.log" 'rating engine granted')" = 0 ] || fail "the second CHF was used before the fault"
echo "== $before usage reports at the first CHF; it is gone ($fault) while 15 more phones connect"
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/late.yaml -n 15 > /out/late.log 2>&1'
wait_for 10 "$out/late.log" 'Initial Registration is successful'
chf1=$(core_do "ps -eo pid,args 2>/dev/null | awk '/nfs\/chf\/chf\$/ {print \$1}' | sort -n | head -1; true")
[ -n "$chf1" ] || chf1=$(core_do 'pidof chf' | tr ' ' '\n' | sort -n | head -1)
t=$(date +%s.%N)
if [ "$fault" = hang ]; then core_do "kill -STOP $chf1; (sleep 12; kill -CONT $chf1) >/dev/null 2>&1 &"
else core_do "kill -9 $chf1"; fi
during=$(updates)
wait_for 40 "$out/smf.log" 'does not answer, requests go to https://127.0.0.1:7984'
echo "the SMF goes to the second CHF $(python3 -c "import time; print(round(time.time() - $t, 1))") s later"
wait_up "$out/late.log" 15 40
# shellcheck disable=SC2046
load 6 $(up "$out/late.log")
sleep 14
after=$(($(updates) - during))
echo "usage reports since then: $after"
grants=$(count "$out/chf2.log" 'rating engine granted')
echo "grants by the second CHF: $grants"
[ "$after" -gt 20 ] && [ "$grants" -gt 20 ] || fail "too few to say anything"

echo "== all phones leave, and what was charged"
for phone in $first $(seq $more $((more + 29))); do
    docker exec "$id-ran" /ransim/nr-cli "imsi-$phone" -e 'deregister switch-off' >/dev/null || fail "imsi-$phone does not leave"
done
who="(subscriber_identifier = 'imsi-$first' OR subscriber_identifier BETWEEN 'imsi-$more' AND 'imsi-$((more + 29))') AND recorded_at >= '$started'"
sessions=$(grep -hoE 'uesimtun[0-9]+, 10\.' "$out/ue.log" "$out/more.log" "$out/late.log" | wc -l)
for _ in $(seq 150); do
    upf_total=$(sed -nE 's/.*reporting final usage: ([0-9]+) octets.*/\1/p' "$out/upf.log" | awk '{s += $1} END {printf "%d", s}')
    read -r total rows refs < <(cdrs "SELECT COALESCE(SUM(used_total_volume), 0), COUNT(*), COUNT(DISTINCT charging_data_ref) FROM chf_cdr.cdr WHERE $who AND operation = 'Release'")
    [ "$total" = "$upf_total" ] && [ "$rows" -ge "$sessions" ] && break
    sleep 0.3
done
cost=$(cdrs "SELECT ROUND(SUM(reserved_cost), 4) FROM chf_cdr.cdr WHERE $who AND operation = 'Release'")
read -r held paid < <(db -d charging -t -A -F ' ' -c "SELECT COALESCE(SUM(reserved_value_amount), 0), SUM(1000000 - remaining_value_amount) FROM balance_mgmt.bucket WHERE id LIKE 'imsi-%'")
echo "sessions: $sessions opened by the phones, $refs ended at the CHFs, in $rows records"
echo "octets: the UPF counted $upf_total, the charging records have $total"
echo "money: the records cost $cost, the balances paid $paid, held $held"
[ "$total" = "$upf_total" ] && [ "$upf_total" -gt 0 ] || fail "charged is not what the UPF counted"
[ "$rows" = "$refs" ] || fail "a session was ended twice"
# ADR-0891, for each session: no more than its last grant above the usage that was reported for it.
read -r over most < <(cdrs "SELECT COUNT(*), COALESCE(MAX(used - allowed), 0) FROM (
    SELECT charging_data_ref, SUM(CASE WHEN operation = 'Release' THEN used_total_volume END) AS used,
           MAX(COALESCE(used_total_volume, 0) + COALESCE(granted_total_volume, 0)) AS allowed
    FROM chf_cdr.cdr WHERE $who GROUP BY charging_data_ref) s WHERE used > allowed")
echo "sessions with more data than granted: $over (at most $most octets)"
[ "$over" = 0 ] || fail "data beyond the granted amount"
[ "$sessions" = "$refs" ] || fail "a session was not ended"
python3 -c "import sys; sys.exit(not (abs($held) < 0.001 and abs($cost - $paid) < 0.01 * $rows and $paid > 0))" || fail "the money does not agree"
echo "PASS  logs: $out"
