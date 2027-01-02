#!/usr/bin/env bash
# A simulated phone on the running lab: registers, sends data, and the charging record must show the
# octets that the phone counted (ADR-0874, gap OPS-01). A public warning must reach the gNB. About half a minute.
#
#   make lab-phone                 with the UERANSIM of simulators/ransim/fetch-and-build.sh
#   make lab-phone RANSIM=<dir>    with another build: the folder of nr-gnb, nr-ue and nr-cli
#
# The first run on a lab without a price for data creates the prices and gives the test customer a balance
# (scripts/e2e-voice/seed-voice-data-offering.sh: test data, not a tariff).
set -euo pipefail
cd "$(dirname "$0")/../.."
: "${COMPOSE:=docker compose -f deploy/docker/docker-compose.yml -f deploy/docker/docker-compose.lab.yml}"
read -ra compose <<<"$COMPOSE"
ransim=$(cd "${RANSIM:-simulators/ransim/vendor/UERANSIM/build}" 2>/dev/null && pwd) ||
    { echo "no UERANSIM: run simulators/ransim/fetch-and-build.sh first, or set RANSIM"; exit 2; }
for p in nr-gnb nr-ue nr-cli; do [ -x "$ransim/$p" ] || { echo "no $p in $ransim"; exit 2; }; done
project=$("${compose[@]}" config --format json | python3 -c 'import json,sys; print(json.load(sys.stdin)["name"])')
net="${project}_lab" phone="$project-phone" image=5gc-lab-phone:local
out=$(mktemp -d); chmod 755 "$out"
trap 'docker rm -f "$phone" >/dev/null 2>&1 || true' EXIT
fail() { echo "FAIL: $1 (logs: $out)"; exit 1; }
container() { docker ps -q --filter "label=com.docker.compose.project=$project" --filter "label=com.docker.compose.service=$1" | head -1; }
address() { docker inspect -f "{{(index .NetworkSettings.Networks \"$net\").IPAddress}}" "$(container "$1")"; }
for s in amf upf valkey chf doris postgres-chf; do [ -n "$(container "$s")" ] || fail "$s is not running: make lab-status"; done
docker image inspect "$image" >/dev/null 2>&1 || docker build -q -t "$image" - >/dev/null <<'EOD'
FROM ubuntu:26.04
RUN apt-get update && apt-get install -y --no-install-recommends \
    libsctp1 iproute2 iputils-ping curl python3-minimal && rm -rf /var/lib/apt/lists/* \
    && mkdir -p /etc/iproute2 && { cp -n /usr/share/iproute2/rt_tables /etc/iproute2/ || true; }
EOD

# A public warning of the lab's warning centre (cbe) reaches the gNB, and is cancelled. UERANSIM does not know the
# message: it says so in its log, sends no answer, and shows nothing at the phone.
warning() {
    docker run --rm --network "$net" -v "${project}_certs_data:/c:ro" "$image" sh -ec '
        ask() { curl -sS --fail-with-body --max-time 10 --cacert /c/ca/ca.crt --cert /c/cbe/cert.pem --key /c/cbe/key.pem "$@"; }
        for _ in $(seq 70); do # the CBCF looks for new AMFs every 60 seconds
            ask https://cbcf:7836/cbcf/v1/amfs > /tmp/amfs
            grep -q "\"subscribed\":true" /tmp/amfs && break
            sleep 1
        done
        cat /tmp/amfs; echo
        grep -q "\"subscribed\":true" /tmp/amfs
        ask -D /tmp/head -H "content-type: application/json" \
            -d "{\"messageIdentifier\":4380,\"text\":\"Test of the lab\",\"language\":\"en\",\"repetitionSeconds\":10}" \
            https://cbcf:7836/cbcf/v1/warnings
        echo; sleep 2
        ask -X DELETE "$(sed -n "s/^location: *//Ip" /tmp/head | tr -d "\r")"' > "$out/warning.log" 2>&1 ||
        fail "the CBCF did not take the public warning or does not reach the AMF: $(tail -1 "$out/warning.log")"
    [ "$(grep -c 'Unhandled NGAP initiating-message' "$out/gnb.log")" -ge 1 ] || fail "the public warning did not reach the gNB"
    echo "a public warning reached the gNB"
}

# Not "no price at all": an operator may have made a product on the console before the first phone.
prices=$(docker exec "$(container postgres-chf)" psql -U postgres -d charging -Atc \
    "SELECT count(*) FROM product_catalog.prod_spec_char_value_use u
     JOIN product_catalog.char_value_specification v ON v.char_value_use_id = u.id
     WHERE u.name = 'ratingGroup' AND v.value = '1'") || fail "the prices could not be read"
if [ "$prices" = 0 ]; then
    docker run --rm --network "$net" -v "$PWD/scripts:/w/scripts:ro" -v "${project}_certs_data:/c:ro" "$image" sh -ec '
        mkdir -p /w/certs/hello-nf /w/certs/ca; cp /c/nrf/*.pem /w/certs/hello-nf/; cp /c/ca/ca.crt /w/certs/ca/
        cd /w; CATALOG_BASE=https://product-catalog:7785 BALANCE_BASE=https://balance-management:7786 \
            SUBSCRIBERS=1 scripts/e2e-voice/seed-voice-data-offering.sh' > "$out/seed.log" 2>&1 ||
        fail "no prices could be created"
    echo "prices and balance created"
    # The CHF reads the catalogue every 30 seconds and grants nothing without a price.
    seeded=$(date +%s) read_them=
    for _ in $(seq 90); do
        log=$(docker logs --since "$seeded" "$(container chf)" 2>&1)
        case "$log" in *"catalog snapshot refreshed"*) read_them=yes && break ;; esac
        sleep 1
    done
    [ -n "$read_them" ] || fail "the CHF did not read the new prices"
    echo "the CHF has the prices"
fi

began=$(date +%s)
docker run -d --rm --init --name "$phone" --network "$net" --cap-add NET_ADMIN --device /dev/net/tun \
    --sysctl net.ipv6.conf.all.disable_ipv6=1 -v "$ransim:/ransim:ro" -v "$out:/out" "$image" sleep infinity >/dev/null
own=$(docker inspect -f "{{(index .NetworkSettings.Networks \"$net\").IPAddress}}" "$phone")
sed -E "s/^(linkIp|ngapIp|gtpIp): *[0-9.]+/\1: $own/; s/address: 127\.0\.0\.5/address: $(address amf)/" \
    simulators/ransim/config/gnb.yaml > "$out/gnb.yaml"
sed "s/^  - 127\.0\.0\.1/  - $own/" simulators/ransim/config/ue.yaml > "$out/ue.yaml"
docker exec -d "$phone" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
sleep 2
docker exec -d "$phone" sh -c 'exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1'
for _ in $(seq 60); do grep -q 'uesimtun1.*is up' "$out/ue.log" 2>/dev/null && break; sleep 0.5; done
# The phone has two sessions, internet and voice. Which is first, and so uesimtun0, differs.
data=$(sed -nE 's/.*session\[1\].*interface\[(uesimtun[0-9]+),.*is up.*/\1/p' "$out/ue.log" | head -1)
[ -n "$data" ] || fail "the phone got no data session"
sleep 1
echo "phone registered, data session up"
docker exec "$phone" ping -q -c 100 -i 0.02 -s 1000 -W 2 -I "$data" "$(address valkey)" > "$out/ping.log" || true
grep -q ' 0% packet loss' "$out/ping.log" || fail "packets were lost: $(grep transmitted "$out/ping.log")"
octets=$(docker exec "$phone" sh -c \
    'cd /sys/class/net/$0/statistics; echo $(($(cat tx_bytes) + $(cat rx_bytes)))' "$data")
echo "100 packets sent and answered, $octets octets at the phone"
started=$(docker exec "$(container doris)" mysql -h 127.0.0.1 -P 9030 -u root -N -e 'SELECT now()')
docker exec "$phone" /ransim/nr-cli imsi-999700000000001 -e 'ps-release 1' >/dev/null
charged=
for _ in $(seq 20); do
    sleep 1
    charged=$(docker exec "$(container doris)" mysql -h 127.0.0.1 -P 9030 -u root -N -e \
        "SELECT sum(used_total_volume) FROM chf_cdr.cdr WHERE recorded_at >= '$started' AND subscriber_identifier LIKE '%999700000000001'")
    [ "$charged" = "$octets" ] || continue
    # The functions tell each other about the session; a name that a certificate does not have ends that.
    refused=""
    for c in $(docker ps -q --filter "label=com.docker.compose.project=$project"); do
        log=$(docker logs --since "$began" "$c" 2>&1)
        case "$log" in *"SSL peer certificate"*) refused+=" $(docker inspect -f '{{index .Config.Labels "com.docker.compose.service"}}' "$c")" ;; esac
    done
    warning
    [ -z "$refused" ] || fail "certificates refused, see the logs of:$refused"
    echo "PASS: the charging record has $charged octets"
    rm -rf "$out"
    exit 0
done
fail "the charging record has ${charged:-no} octets"
