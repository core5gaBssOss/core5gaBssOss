#!/usr/bin/env bash
# ADR-1023: the two PostgreSQL servers of the Compose file, for real. Each program reaches only its own
# schema, and nobody comes in without a certificate. Then the primary is killed while a client writes:
# the standby takes over and has every row that the client was told is stored.
#
#   scripts/test/postgres-failover.sh        needs Docker; makes and removes its own project
set -euo pipefail
cd "$(dirname "$0")/../.."
project="pgfailover$$"
override="$(mktemp --suffix=.yml)"
printf 'services:\n  postgres-chf:\n    ports: !reset []\n' > "$override"
dc() { docker compose -p "$project" -f deploy/docker/docker-compose.yml -f "$override" "$@"; }
finish() { dc down -v --remove-orphans > /dev/null 2>&1; rm -f "$override"; }
trap finish EXIT
passed=0
ok() { passed=$((passed + 1)); echo "ok    $1"; }
fail() { echo "FAIL  $1"; dc logs --no-log-prefix --tail 30 postgres-chf postgres-chf-2; exit 1; }

# A server is ready when its databases are made, not before: whoever waits for it would meet them half made.
dc up -d --wait postgres-chf > /dev/null 2>&1 || fail "the first server starts"
dc logs --no-log-prefix postgres-chf 2>&1 | grep -q "initialized a new cluster" || fail "it is ready before its databases are made"
ok "the first server is ready when its databases are made"
dc up -d --wait postgres-chf-2 > /dev/null 2>&1 || fail "the servers start"
ok "the servers start"

dc up -d db-migrate > /dev/null 2>&1
[ "$(docker wait "$(dc ps -aq db-migrate)")" = 0 ] || { dc logs db-migrate | tail -20; fail "the migrations run"; }
ok "the migrations run"

# A client of its own, with all certificates, so that it can try what it must not.
network="${project}_default"
image="$(dc images -q postgres-chf | head -1)"
docker run -d --rm --name "$project-client" --network "$network" --user root \
    -v "${project}_certs_data:/certs:ro" --entrypoint sleep "$image" 600 > /dev/null
trap 'docker rm -f "$project-client" > /dev/null 2>&1; finish' EXIT
docker exec "$project-client" bash -c 'cp -r /certs /tmp/c && chown -R root:root /tmp/c && chmod -R go= /tmp/c'
sql() { # login, certificate, database, SQL
    docker exec "$project-client" psql -qAt -v ON_ERROR_STOP=1 \
        "postgresql://$1@postgres-chf:5432,postgres-chf-2:5432/$3?target_session_attrs=read-write&connect_timeout=3&sslmode=verify-full&sslrootcert=/tmp/c/ca/ca.crt&sslcert=/tmp/c/$2/cert.pem&sslkey=/tmp/c/$2/key.pem" \
        -c "$4" 2>&1
}
refused() { # what, then as sql
    local what="$1" out
    shift
    if out="$(sql "$@")"; then fail "$what: $out"; fi
    case "$out" in *"permission denied"* | *"authentication failed"* | *"no pg_hba.conf entry"*) ok "$what" ;; *) fail "$what: $out" ;; esac
}

sql chf chf charging 'SELECT count(*) FROM chf_rating.rating_decision' > /dev/null && ok "the CHF reads its own tables"
sql provisioning provisioning orchestration 'SELECT count(*) FROM orchestration.product_order' > /dev/null && ok "the provisioning reads its own tables"
sql keycloak keycloak keycloak 'CREATE TABLE t (i int); DROP TABLE t' > /dev/null && ok "Keycloak owns its database"
for own in udr adrf smsc; do
    sql "$own" "$own" "$own" 'SELECT count(*) FROM pg_tables WHERE tableowner = current_user' | grep -qE '^[1-9]' || fail "$own owns its tables"
done
ok "the UDR, the ADRF and the SMSC own their tables"
sql node_config node-config settings 'SELECT count(*) FROM amf.setting, common.node' > /dev/null || fail "node-config reads the settings"
ok "node-config owns the settings of the functions (ADR-1053)"
refused "the AMF does not read them" node_config amf settings 'SELECT 1'
refused "the CHF does not open the subscribers' database" chf chf udr 'SELECT 1'
refused "the CHF does not read the balances" chf chf charging 'SELECT 1 FROM balance_mgmt.bucket'
refused "the catalogue does not read the customers" product_catalog product-catalog charging 'SELECT 1 FROM party.individual'
refused "the certificate of the CHF does not open another login" balance_management chf charging 'SELECT 1'
refused "nor the administrator's" postgres chf charging 'SELECT 1'
refused "nor another database" chf chf operator_iam 'SELECT 1'
if docker exec "$project-client" psql "postgresql://postgres@postgres-chf/charging?sslmode=disable&connect_timeout=3" -c 'SELECT 1' > /dev/null 2>&1; then
    fail "without a certificate nobody comes in"
fi
ok "without a certificate nobody comes in"

members() { docker exec "$(dc ps -q "$1")" patronictl -c /etc/patroni.yml list -f json 2> /dev/null; }
role() { members "$1" | python3 -c 'import json,sys; print(" ".join(m["Member"] for m in json.load(sys.stdin) if m["Role"] == sys.argv[1]))' "$2"; }
for _ in $(seq 30); do
    primary="$(role postgres-chf Leader)"
    standby="$(role postgres-chf 'Sync Standby')"
    [ -n "$standby" ] && break
    sleep 1
done
[ -n "$standby" ] || fail "the standby has every change"
ok "the standby has every change ($primary, $standby)"

# One row after the other, each in a transaction; what psql confirms is written down.
sql postgres postgres-chf charging 'CREATE TABLE public.failover_test (i bigint primary key)' > /dev/null
cat << 'CLIENT' | docker exec -i "$project-client" tee /tmp/write.sh > /dev/null
url="postgresql://postgres@postgres-chf:5432,postgres-chf-2:5432/charging?target_session_attrs=read-write&connect_timeout=3&sslmode=verify-full&sslrootcert=/tmp/c/ca/ca.crt&sslcert=/tmp/c/postgres-chf/cert.pem&sslkey=/tmp/c/postgres-chf/key.pem"
i=0
while [ ! -f /tmp/stop ]; do
    i=$((i + 1))
    if psql -qAt "$url" -c "INSERT INTO public.failover_test VALUES ($i)" > /dev/null 2>&1; then echo "$i $(date +%s%3N)" >> /tmp/stored; fi
done
CLIENT
docker exec -d "$project-client" bash /tmp/write.sh
sleep 3
killed="$(date +%s%3N)"
docker kill "$(dc ps -q "$primary")" > /dev/null
for _ in $(seq 60); do
    last="$(docker exec "$project-client" tail -n 1 /tmp/stored | cut -d' ' -f2)"
    [ "$last" -gt $((killed + 500)) ] && [ "$(role "$standby" Leader)" = "$standby" ] && break
    sleep 1
done
[ "$(role "$standby" Leader)" = "$standby" ] || fail "the standby takes over"
sleep 2
docker exec "$project-client" bash -c 'touch /tmp/stop; sleep 1; cut -d" " -f1 /tmp/stored | sort > /tmp/told'
gap="$(docker exec "$project-client" awk 'NR > 1 && $2 - last > gap { gap = $2 - last } { last = $2 } END { printf "%.1f", gap / 1000 }' /tmp/stored)"
ok "the standby takes over; nothing could be written for $gap s"
lost="$(sql postgres postgres-chf charging 'SELECT i FROM public.failover_test' | docker exec -i "$project-client" bash -c 'sort | comm -13 - /tmp/told | wc -l')"
[ "$lost" = 0 ] || fail "$lost stored rows are lost"
ok "every stored row is there ($(docker exec "$project-client" bash -c 'wc -l < /tmp/told') rows)"

docker start "$(dc ps -aq "$primary")" > /dev/null
for _ in $(seq 60); do [ "$(role "$standby" 'Sync Standby')" = "$primary" ] && break; sleep 1; done
[ "$(role "$standby" 'Sync Standby')" = "$primary" ] || fail "the old primary comes back as the standby"
ok "the old primary comes back as the standby"
echo "$passed passed"
