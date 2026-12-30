# shellcheck shell=bash
# Sourced by the tests that need a phone: starts the real NRF, UDR, UDM, AUSF, PCF, AMF, SMF and UPF
# in one container, UERANSIM's gNB and phone in a second and a data-network host in a third, on a
# Docker network of their own. With charging=1 also the CHF, the product catalogue, the balances and
# their database, with the prices and the balance of scripts/e2e-voice/seed-voice-data-offering.sh.
# bss=1 adds customers: subscriber management and provisioning, and the CHF rates each customer from
# their own products (customer_products); no prices are created. phone=0 stops before the gNB.
# certs=<folder> puts these certificates in the place of the tree's own, writable.
# own_upf=0: no UPF here; the caller's function other_upf tells the NRF about one elsewhere. The arrays
# publish_core and publish_ran are Docker arguments, for ports that another machine reaches.
# No program on the host gets a capability. Everything is removed when the caller exits.
#
# Arguments: <build directory> <UERANSIM build directory> [output directory]. UERANSIM is not part
# of this repository: build it apart and name its directory.
# After it: $id-core, $id-ran and $id-dn are the containers; $core, $ran, $dn their addresses;
# $ue_ip is the phone's address in the data session, $(data_if) that session's interface; $out has the logs.
src="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
build="$(cd "$1" && pwd)"
ransim="$(cd "$2" && pwd)"
# radio=0: the caller brings its own access and phone; the second directory is its own too.
[ "${radio:-1}" = 0 ] || for p in nr-gnb nr-ue nr-cli; do [ -x "$ransim/$p" ] || { echo "no $p in $ransim"; exit 2; }; done
out="${3:-$(mktemp -d)}"
mkdir -p "$out"
if [ -n "$(ls -A "$out")" ]; then # logs of another run would be read as this one's
    echo "$out is not empty" >&2
    exit 1
fi
# ipv6=1: the network, the core and the phone have IPv6 too; $core6 and $dn6 are their addresses.
# indirect=1: the NFs send their requests through the SCP (ADR-0883).
# keep_state=1: the NRF and the SMF keep their state in the Valkey, as the AMF does (ADR-0873).
charging="${charging:-0}" bss="${bss:-0}" phone="${phone:-1}" keep_state="${keep_state:-0}" ipv6="${ipv6:-0}" own_upf="${own_upf:-1}" indirect="${indirect:-0}"
out="$(cd "$out" && pwd)"
home="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$build/CMakeCache.txt")" # paths compiled in
id="phone-$$"
image=5gc-idle-phone-test:26.04
chf_db_image="${POSTGRES_CHF_IMAGE:-5gc-postgres-chf:test}" # deploy/docker/postgres-chf.Dockerfile

doris="${DORIS_CONTAINER:-$id-doris}" # an own one takes about a minute to start; name a running one to reuse it

cleanup() {
    if [ -n "${DORIS_CONTAINER:-}" ]; then docker network disconnect "$id" "$doris" >/dev/null 2>&1 || true
    else docker rm -f "$id-doris" >/dev/null 2>&1 || true; fi
    docker rm -f "$id-dn" "$id-ran" "$id-valkey" "$id-pg" "$id-pg-chf" "$id-core" >/dev/null 2>&1 || true
    docker network rm "$id" >/dev/null 2>&1 || true
}
trap cleanup EXIT
# HOLD=60: after a failure the containers stay for that many seconds.
fail() { echo "FAIL: $*"; echo "logs: $out"; sleep "${HOLD:-0}"; exit 1; }
wait_for() { # seconds, file, pattern
    for _ in $(seq $(($1 * 5))); do grep -qE "$3" "$2" 2>/dev/null && return 0; sleep 0.2; done
    fail "no '$3' in $(basename "$2") after $1 s"
}
count() { grep -cE "$2" "$1" || true; }
# The phone numbers its interfaces as its sessions come up, and the AMF sets them up at the same time.
data_if() { docker exec "$id-ran" ip -4 -o addr show | awk '$4 ~ /^10\.45\./ {print $2; exit}'; }

docker build -q -t "$image" - >/dev/null <<'EOD'
FROM ubuntu:26.04
RUN apt-get update && apt-get install -y --no-install-recommends \
    libbpf1 libelf1t64 libcap2 libsctp1 libxml2-16 iproute2 iptables iputils-ping iperf3 tcpdump curl python3-minimal \
    && rm -rf /var/lib/apt/lists/* \
    && mkdir -p /etc/iproute2 && { cp -n /usr/share/iproute2/rt_tables /etc/iproute2/ || true; }
EOD

ipv6_net=() ipv6_core=() ipv6_host=()
[ -n "${publish_core+x}" ] || publish_core=()
[ -n "${publish_ran+x}" ] || publish_ran=()
# No IPv6 at the phone: its own router solicitations would wake it, and the idle test would prove nothing.
ipv6_ran=(--sysctl net.ipv6.conf.default.disable_ipv6=1 --sysctl net.ipv6.conf.all.disable_ipv6=1)
if [ "$ipv6" = 1 ]; then
    ipv6_net=(--ipv6 --subnet "$(printf 'fd00:5:%x::/64' $(($$ % 65536)))")
    ipv6_host=(--sysctl net.ipv6.conf.default.disable_ipv6=0 --sysctl net.ipv6.conf.all.disable_ipv6=0)
    ipv6_core=("${ipv6_host[@]}" --sysctl net.ipv6.conf.all.forwarding=1) ipv6_ran=("${ipv6_host[@]}")
fi
docker network create "${ipv6_net[@]}" "$id" >/dev/null
docker run -d --init --name "$id-core" --network "$id" \
    --cap-add NET_ADMIN --cap-add SYS_ADMIN --cap-add DAC_OVERRIDE --cap-add BPF --cap-add PERFMON \
    --device /dev/net/tun "${ipv6_core[@]}" "${publish_core[@]}" \
    -v "$home:$home:ro" -v "$build/nfs:$build/nfs:ro" -v "$build/libs:$build/libs:ro" -v "$build/bss:$build/bss:ro" -v "$out:/out" \
    ${certs:+-v "$certs:$home/certs"} \
    "$image" sleep infinity >/dev/null
docker run -d --name "$id-pg" --network "container:$id-core" -e PGPORT=5437 \
    -e POSTGRES_USER=udr -e POSTGRES_PASSWORD=udr -e POSTGRES_DB=udr \
    -v "$src/nfs/udr/schema.postgres.sql:/docker-entrypoint-initdb.d/schema.sql:ro" \
    postgres:16-alpine >/dev/null
docker run -d --name "$id-valkey" --network "container:$id-core" valkey/valkey:8-alpine \
    valkey-server --appendonly yes --appendfsync everysec >/dev/null
if [ "$charging" = 1 ]; then
    docker image inspect "$chf_db_image" >/dev/null 2>&1 ||
        docker build -q -t "$chf_db_image" -f "$src/deploy/docker/postgres-chf.Dockerfile" "$src" >/dev/null
    if [ -n "${DORIS_CONTAINER:-}" ]; then docker network connect "$id" "$doris"
    else docker run -d --name "$doris" --network "$id" apache/doris:all-in-one-4.1.3 >/dev/null; fi
    docker run -d --name "$id-pg-chf" --network "container:$id-core" -e PGPORT=5434 \
        -e POSTGRES_HOST_AUTH_METHOD=trust -v "$src/deploy/db:/domain-ddl:ro" "$chf_db_image" \
        postgres -c max_connections=300 >/dev/null
fi
docker run -d --init --name "$id-ran" --network "$id" --cap-add NET_ADMIN --device /dev/net/tun \
    "${ipv6_ran[@]}" "${publish_ran[@]}" \
    -v "$ransim:/ransim:ro" -v "$out:/out" "$image" sleep infinity >/dev/null
docker run -d --init --name "$id-dn" --network "$id" --cap-add NET_ADMIN "${ipv6_host[@]}" -v "$out:/out" \
    "$image" sleep infinity >/dev/null
ip_of() { docker inspect -f '{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}' "$id-$1"; }
core=$(ip_of core); ran=$(ip_of ran); dn=$(ip_of dn)
ip6_of() { docker inspect -f '{{range .NetworkSettings.Networks}}{{.GlobalIPv6Address}}{{end}}' "$id-$1"; }
# shellcheck disable=SC2034 # for the caller
core6=$(ip6_of core) dn6=$(ip6_of dn)

sed "s/\"ngap_bind_address\": *\"[^\"]*\"/\"ngap_bind_address\": \"$core\"/" "$home/config/amf.json" \
    > "$out/amf.json"
sed "s/\"advertised_ipv4\": *\"auto\"/\"advertised_ipv4\": \"$core\"/" "$home/config/upf.json" > "$out/upf.json"
sed "s/\"pfcp_advertised_ipv4\": *\"auto\"/\"pfcp_advertised_ipv4\": \"$core\"/" "$home/config/smf.json" \
    > "$out/smf.json"
# ADR-0891: with charging, a session that no CHF answers for is refused.
[ "$charging" = 1 ] || sed -i 's/"charging_enabled": *true/"charging_enabled": false/' "$out/smf.json"
cp "$home/config/pcf.json" "$home/config/nef.json" "$out/"
python3 - "$home/config/chf.json" "$out/chf.json" "$bss" <<'EOF'
import json, sys
c = json.load(open(sys.argv[1]))
if sys.argv[3] == "1":
    c["customer_products"] = {"enabled": True, "default_offering_ids": [], "cache_seconds": 0}
c["catalog_snapshot_refresh_interval_seconds"] = 1  # prices are created while the CHF runs
json.dump(c, open(sys.argv[2], "w"), indent=1)
EOF
sed -E "s/^(linkIp|ngapIp|gtpIp): *[0-9.]+/\1: $ran/; s/address: 127\.0\.0\.5/address: $core/" \
    "$src/simulators/ransim/config/gnb.yaml" > "$out/gnb.yaml"
sed "s/^  - 127\.0\.0\.1/  - $ran/" "$src/simulators/ransim/config/ue.yaml" > "$out/ue.yaml"

for _ in $(seq 100); do
    docker exec "$id-pg" psql -U udr -h 127.0.0.1 -p 5437 -c 'select 1' >/dev/null 2>&1 && break
    sleep 0.2
done
start_nf() { # name, directory
    local state="" scp=""
    [ "$indirect" = 1 ] && scp=https://127.0.0.1:7791
    [ "$keep_state" = 1 ] && state="tcp://127.0.0.1:6379"
    docker exec -d ${scp:+-e SBI_SCP_API_ROOT=$scp} -e NEF_CONFIG_FILE=/out/nef.json -e SMF_REDIS_URL="$state" -e NRF_REDIS_URL="$state" -e AMF_CONFIG_FILE=/out/amf.json -e UPF_CONFIG_FILE=/out/upf.json \
        -e SMF_CONFIG_FILE=/out/smf.json -e PCF_CONFIG_FILE=/out/pcf.json -e CHF_CONFIG_FILE=/out/chf.json -e CHF_CDR_JOURNAL_DIR=/tmp/cdr -e CHF_DORIS_HOST="$doris" -e CHF_DORIS_LOAD_URLS="[\"http://$doris:8040\"]" "$id-core" \
        sh -c "exec '$build/${2:-nfs}/$1/$1' > /out/$1.log 2>&1"
}
if declare -F change_configs >/dev/null; then change_configs; fi # the caller may edit $out/*.json, gnb.yaml, ue.yaml
start_nf nrf; wait_for 20 "$out/nrf.log" 'starting'
if [ "$indirect" = 1 ]; then
    indirect=0 start_nf scp; wait_for 20 "$out/scp.log" 'registered with NRF \(HTTP 20[01]\)'
fi
if [ "$charging" = 1 ]; then
    cdrs() { docker exec "$doris" mysql -h 127.0.0.1 -P 9030 -u root -N -B -e "$1"; }
    db() { docker exec "$id-pg-chf" psql -q -v ON_ERROR_STOP=1 -U postgres -h 127.0.0.1 -p 5434 "$@"; }
    for _ in $(seq 100); do db -c 'select 1' >/dev/null 2>&1 && break; sleep 0.2; done
    db -c 'CREATE DATABASE charging'; db -c 'CREATE DATABASE orchestration'
    docker exec "$id-pg-chf" sh -c 'cat /domain-ddl/charging/*.sql' > "$out/charging.sql"
    docker exec -i "$id-pg-chf" psql -q -v ON_ERROR_STOP=1 -U postgres -h 127.0.0.1 -p 5434 -d charging \
        < "$out/charging.sql" > "$out/charging-db.log" 2>&1 || fail "charging database"
    docker exec -i "$id-pg-chf" psql -q -v ON_ERROR_STOP=1 -U postgres -h 127.0.0.1 -p 5434 -d orchestration \
        < <(cat "$src/deploy/db/orchestration/schema.sql" "$src/deploy/db/orchestration/80-owner.sql") > "$out/orchestration-db.log" 2>&1 || fail "orchestration database"
    docker exec "$id-core" mkdir -p /tmp/cdr
    start_nf product-catalog bss; start_nf balance-management bss
    wait_for 20 "$out/product-catalog.log" 'listening'; wait_for 20 "$out/balance-management.log" 'listening'
    if [ "$bss" = 1 ]; then
        start_nf subscriber-management bss; start_nf provisioning bss
        wait_for 20 "$out/subscriber-management.log" 'listening'; wait_for 20 "$out/provisioning.log" 'listening'
    else docker exec -e DATA_MB="${DATA_MB:-100}" -w "$home" "$id-core" scripts/e2e-voice/seed-voice-data-offering.sh > "$out/seed.log" 2>&1 ||
        fail "prices and balance not created"; fi
    for _ in $(seq 600); do cdrs 'select 1' >/dev/null 2>&1 && break; sleep 0.2; done
    if [ -z "${DORIS_CONTAINER:-}" ]; then
        docker exec "$doris" mysql -h 127.0.0.1 -P 9030 -u root -e 'CREATE DATABASE chf_cdr'
        for _ in $(seq 60); do # the storage node registers a little after the query port opens
            docker exec -i "$doris" mysql -h 127.0.0.1 -P 9030 -u root chf_cdr < "$src/nfs/chf/schema.doris.sql" \
                > "$out/doris.log" 2>&1 && break
            sleep 1
        done
    fi
    start_nf chf; wait_for 20 "$out/chf.log" 'registered with NRF \(HTTP 20[01]\)'
fi
nfs="udr udm ausf pcf upf smf amf"
[ "$own_upf" = 1 ] || nfs="${nfs/upf /}"
for nf in $nfs; do start_nf "$nf"; done
[ "$own_upf" = 1 ] || other_upf
for nf in $nfs; do wait_for 20 "$out/$nf.log" 'registered with NRF \(HTTP 20[01]\)'; done
wait_for 30 "$out/smf.log" 'PFCP Sx Association established'

[ "$phone" = 1 ] || return 0
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1'
wait_for 30 "$out/ue.log" 'TUN interface\[uesimtun[0-9]+, 10\.45\..*is up'
ue_ip=$(grep -oE 'uesimtun[0-9]+, 10\.45\.[0-9.]+' "$out/ue.log" | head -1 | grep -oE '[0-9.]+$')
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"
echo "phone $ue_ip, core $core, gNB $ran, data network $dn"

docker exec "$id-ran" ping -c 3 -W 2 -I "$(data_if)" "$dn" > "$out/ping-up.txt" || fail "the phone cannot reach the data network"
docker exec "$id-dn" ping -c 3 -W 2 "$ue_ip" > "$out/ping-down.txt" || fail "the data network cannot reach the connected phone"
echo "connected: both directions answer"

