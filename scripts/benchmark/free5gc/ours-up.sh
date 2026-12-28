#!/usr/bin/env bash
# Our core for the comparison of docs/BENCHMARK_METHOD.md: each program in a container of its own, on one
# Docker network, with TLS, client certificates and OAuth2, and the settings that `make lab-up` uses.
#   ours-up.sh <Release build directory> <number of phones> <output directory>
# Sourced or run by run.sh; ours-down.sh removes everything again.
set -euo pipefail
src=$(cd "$(dirname "${BASH_SOURCE[0]}")/../../.." && pwd)
build=$(cd "$1" && pwd) phones=$2 out=$(realpath -m "$3") n=ours5bench
grep -q '^CMAKE_BUILD_TYPE:.*=Release$' "$build/CMakeCache.txt" || { echo "$build is not a Release build"; exit 2; }
home=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$build/CMakeCache.txt") # paths compiled in
image=${BENCH_IMAGE:-5gc-idle-phone-test:26.04}                              # made by scripts/test/phone-in-containers.sh
chf_db_image=${POSTGRES_CHF_IMAGE:-5gc-postgres-chf:test}
nfs="nrf udr udm ausf nssf bsf nsacf pcf upf chf smf amf" bss="product-catalog balance-management"
mkdir -p "$out/config"
fail() { echo "FAIL: $*"; exit 1; }
wait_for() { for _ in $(seq $(($1 * 10))); do grep -qE "$3" "$2" 2>/dev/null && return 0; sleep 0.1; done; fail "no '$3' in $2"; }

# shellcheck disable=SC2086
CERTS_DIR="$out/certs" "$src/scripts/gen-lab-pki.sh" hello-nf $nfs $bss > "$out/pki.log" 2>&1
docker network create --subnet 10.100.201.0/24 "$n" >/dev/null
python3 - "$src/deploy/docker/lab/config" "$out/config" <<'PY'
import glob, json, os, sys
for f in glob.glob(sys.argv[1] + "/*.json"):
    c = json.load(open(f))
    for key in ("redis_user", "redis_password_file"): c.pop(key, None)  # a Valkey of the test's own
    if f.endswith("/smf.json"): c["pfcp_advertised_ipv4"] = "auto"
    if f.endswith("/pcf.json"): c["analytics_actions"] = []  # no NWDAF here, as at free5GC
    if f.endswith("/pcf.json"): c["default_session_ambr"] = {"uplink": "100 Gbps", "downlink": "100 Gbps"}  # as free5GC's subscribers
    json.dump(c, open(os.path.join(sys.argv[2], os.path.basename(f)), "w"), indent=1)
PY
run() { local name=$1; shift; docker run -d --init --name "$n-$name" --network "$n" --network-alias "$name" "$@" >/dev/null; }
start() { # program, directory of the build
    local caps=()
    [ "$1" = upf ] && caps=(--cap-add NET_ADMIN --cap-add SYS_ADMIN --cap-add DAC_OVERRIDE --cap-add BPF --cap-add PERFMON --device /dev/net/tun)
    run "$1" "${caps[@]}" -v "$home:$home:ro" -v "$build:$build:ro" -v "$out/certs:$home/certs" -v "$out/config:$home/config:ro" \
        -v "$out:/out" -e CHF_CDR_JOURNAL_DIR=/tmp/cdr "$image" sh -c "mkdir -p /tmp/cdr; exec '$build/$2/$1/$1' > /out/$1.log 2>&1"
}
run valkey valkey/valkey:8-alpine valkey-server --appendonly yes --appendfsync everysec
run postgres-udr -e POSTGRES_USER=udr -e POSTGRES_PASSWORD=udr -e POSTGRES_DB=udr \
    -v "$src/nfs/udr/schema.postgres.sql:/docker-entrypoint-initdb.d/schema.sql:ro" postgres:16-alpine
run postgres-chf -e POSTGRES_HOST_AUTH_METHOD=trust -v "$src/deploy/db:/domain-ddl:ro" "$chf_db_image" postgres -c max_connections=300
if [ -n "${DORIS_CONTAINER:-}" ]; then docker network connect --alias doris "$n" "$DORIS_CONTAINER"; doris=$DORIS_CONTAINER
else run doris apache/doris:all-in-one-4.1.3; doris=$n-doris; fi

db() { docker exec -i "$n-postgres-chf" psql -q -v ON_ERROR_STOP=1 -U postgres -h 127.0.0.1 "$@"; }
for _ in $(seq 200); do db -c 'select 1' >/dev/null 2>&1 && break; sleep 0.2; done
db -c 'CREATE DATABASE charging'
docker exec "$n-postgres-chf" sh -c 'cat /domain-ddl/charging/*.sql' | db -d charging > "$out/charging-db.log" 2>&1 || fail "charging database"
udr_db() { docker exec -i "$n-postgres-udr" psql -q -v ON_ERROR_STOP=1 -U udr -h 127.0.0.1 -d udr "$@"; }
for _ in $(seq 200); do udr_db -c 'select 1' >/dev/null 2>&1 && break; sleep 0.2; done
if [ -z "${DORIS_CONTAINER:-}" ]; then
    for _ in $(seq 600); do docker exec "$doris" mysql -h 127.0.0.1 -P 9030 -u root -e 'CREATE DATABASE IF NOT EXISTS chf_cdr' >/dev/null 2>&1 && break; sleep 0.5; done
    for _ in $(seq 90); do # the storage node registers a little after the query port opens
        docker exec -i "$doris" mysql -h 127.0.0.1 -P 9030 -u root chf_cdr < "$src/nfs/chf/schema.doris.sql" > "$out/doris.log" 2>&1 && break; sleep 1
    done
fi

start nrf nfs; wait_for 20 "$out/nrf.log" starting
for p in $bss; do start "$p" bss; wait_for 20 "$out/$p.log" listening; done
first=999700000000001
docker run --rm --network "$n" -v "$src:$src:ro" -v "$out/certs:$src/certs:ro" -w "$src" -e CATALOG_BASE=https://product-catalog:7785 \
    -e BALANCE_BASE=https://balance-management:7786 -e "SUPI_FIRST=$first" -e "SUBSCRIBERS=$phones" "$image" \
    scripts/e2e-voice/seed-voice-data-offering.sh > "$out/seed.log" 2>&1 || fail "prices and balances not created"
for p in ${nfs#nrf }; do start "$p" nfs; done
for p in ${nfs#nrf }; do wait_for 20 "$out/$p.log" 'registered with NRF \(HTTP 20[01]\)'; done
wait_for 30 "$out/smf.log" 'PFCP Sx Association established'
# Phones 2 to N are copies of the first test subscriber, which the UDR creates (5G-AKA). That one starts at the sequence
# number of a published test vector, which a new SIM refuses; here all start at 0x23, as free5GC's do.
udr_db > "$out/subscribers.log" 2>&1 <<SQL || fail "subscribers not created"
DO \$\$
DECLARE t text; c text; cols text;
BEGIN
    FOR t, c IN SELECT table_name, column_name FROM information_schema.columns JOIN information_schema.tables USING (table_schema, table_name)
        WHERE table_schema = 'public' AND table_type = 'BASE TABLE' AND column_name IN ('ue_id', 'subscriber_id')
    LOOP
        EXECUTE format('DELETE FROM %I WHERE %I IN (SELECT ''imsi-'' || ($first + n)::text FROM generate_series(1, $phones) n)', t, c);
        SELECT string_agg(CASE WHEN column_name = c THEN '''imsi-'' || ($first + n)::text' ELSE quote_ident(column_name) END, ', ' ORDER BY ordinal_position) INTO cols
            FROM information_schema.columns WHERE table_schema = 'public' AND table_name = t;
        EXECUTE format('INSERT INTO %I SELECT %s FROM %I, generate_series(1, $((phones - 1))) n WHERE %I = ''imsi-$first''', t, cols, t, c);
    END LOOP;
END \$\$;
SQL
udr_db -c "UPDATE udr_authentication_subscription SET data = jsonb_set(data, '{sequenceNumber,sqn}', '\"000000000023\"') WHERE ue_id LIKE 'imsi-9997%'" ||
    fail "sequence numbers not set"
