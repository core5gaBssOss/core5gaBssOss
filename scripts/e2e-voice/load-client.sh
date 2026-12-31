#!/usr/bin/env bash
# The place from which a load run reaches a Compose installation: a container in the lab's own network, with the
# tools of this folder, a client certificate of the lab and the addresses of the services. Nothing has to be opened
# on the machine for it.
#
#   export COMPOSE="docker compose -p <project> -f deploy/docker/docker-compose.yml -f deploy/docker/docker-compose.lab.yml"
#   scripts/e2e-voice/load-client.sh start [folder for the results]   # mounted as /run-data
#   scripts/e2e-voice/load-client.sh run python3 equal_traffic.py run ... --state /run-data/state.json
#   scripts/e2e-voice/load-client.sh sql charging 'SELECT 1'          # on the PostgreSQL server that leads
#   scripts/e2e-voice/load-client.sh sql charging < file.sql
#   scripts/e2e-voice/load-client.sh cdrs 'SELECT count(*) FROM chf_cdr.cdr'
#   scripts/e2e-voice/load-client.sh stop
#
# Phones and base stations: see scripts/lab/phone.sh, which works in the same network.
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."
: "${COMPOSE:=docker compose -f deploy/docker/docker-compose.yml -f deploy/docker/docker-compose.lab.yml}"
read -ra compose <<<"$COMPOSE"
project=$("${compose[@]}" config --format json | python3 -c 'import json,sys; print(json.load(sys.stdin)["name"])')
name="$project-load"
of() { docker ps -q --filter "label=com.docker.compose.project=$project" --filter "label=com.docker.compose.service=$1" | head -1; }

case "${1:-}" in
start)
    results=$(realpath "${2:-.}")
    # The tools are an application function and a test client: names of their own, signed by the lab's authority.
    docker run --rm -u 0 --entrypoint bash -v "${project}_certs_data:/build/certs" \
        -v "$PWD/scripts/gen-lab-pki.sh:/build/scripts/gen-lab-pki.sh:ro" "$project-nrf" \
        -c './scripts/gen-lab-pki.sh hello-nf af > /dev/null && chown -R 10001:0 certs/hello-nf certs/af'
    docker image inspect 5gc-lab-phone:local >/dev/null 2>&1 || { echo "run make lab-phone first: it makes the image"; exit 1; }
    docker run -d --init --name "$name" --network "${project}_lab" --cap-add NET_ADMIN --device /dev/net/tun \
        --sysctl net.ipv6.conf.all.disable_ipv6=1 --ulimit nofile=65536:65536 -w /tools \
        -v "$PWD/scripts/e2e-voice:/tools:ro" -v "${project}_certs_data:/certs:ro" -v "$results:/run-data" \
        -e CERT_DIR=/certs -e PYTHONDONTWRITEBYTECODE=1 \
        -e NRF_BASE=https://nrf:7777 -e CHF_BASE=https://chf:7784 -e PCF_URL=https://pcf:7783 \
        -e CATALOG_BASE=https://product-catalog:7785 -e BALANCE_BASE=https://balance-management:7786 \
        -e PROVISIONING_BASE=https://provisioning:7802 -e CHF_DIAMETER=chf:3868 -e CHF_CAP=chf:2905 \
        5gc-lab-phone:local sleep infinity > /dev/null
    echo "$name is ready"
    ;;
run)
    shift
    docker exec -i "$name" "$@"
    ;;
sql)
    database=${2:?which database}
    for server in postgres-chf postgres-chf-2; do
        id=$(of "$server")
        [ -n "$id" ] || continue
        [ "$(docker exec "$id" psql -U postgres -Atc 'SELECT pg_is_in_recovery()' 2>/dev/null)" = f ] || continue
        if [ $# -ge 3 ]; then
            docker exec "$id" psql -U postgres -d "$database" -v ON_ERROR_STOP=1 -tAF$'\t' -c "$3"
        else
            docker exec -i "$id" psql -U postgres -d "$database" -v ON_ERROR_STOP=1 -q
        fi
        exit 0
    done
    echo "no PostgreSQL server takes writes"; exit 1
    ;;
cdrs)
    exec docker exec "$(of doris)" mysql -h 127.0.0.1 -P 9030 -u root -N -B -e "${2:?which question}"
    ;;
stop)
    docker rm -f "$name" > /dev/null
    ;;
*)
    sed -n '2,15p' "$0"
    exit 2
    ;;
esac
