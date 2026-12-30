#!/usr/bin/env bash
# ADR-1023: the shared Valkey of the Compose file, for real: each NF reaches only its own keys, and
# when the primary is killed the replica takes over.
#
#   scripts/test/valkey-failover.sh [build folder]   needs Docker; makes and removes its own project
#
# With a build folder the client code of the NFs writes meanwhile, and must find the new primary.
set -euo pipefail
cd "$(dirname "$0")/../.."
project="vkfailover$$"
dc() { docker compose -p "$project" -f deploy/docker/docker-compose.yml "$@"; }
trap 'dc down -v --remove-orphans > /dev/null 2>&1' EXIT
passed=0
ok() { passed=$((passed + 1)); echo "ok    $1"; }
fail() { echo "FAIL  $1"; dc logs --no-log-prefix --tail 15 valkey valkey-2 valkey-watch-1; exit 1; }
cli() { # NF, server, port, command: as that NF, from inside the network
    local nf="$1" server="$2" port="$3"
    shift 3
    docker run --rm --network "${project}_default" -v "${project}_certs_data:/certs:ro" -e NF="$nf" \
        valkey/valkey:8-alpine sh -c 'export REDISCLI_AUTH=$(cat /certs/$NF/valkey.password); exec valkey-cli -h '"$server -p $port"' --user $NF "$@"' - "$@" 2>&1
}
address() { docker inspect -f '{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}' "$(dc ps -q "$1")"; }
primary() { # its name; the watchers know addresses
    local a
    a="$(cli chf valkey-watch-2 26379 sentinel get-master-addr-by-name core | head -1)"
    if [ "$a" = "$first" ]; then echo valkey; elif [ "$a" = "$second" ]; then echo valkey-2; else echo "$a"; fi
}

dc up -d --wait valkey valkey-2 valkey-watch-1 valkey-watch-2 valkey-watch-3 > /dev/null 2>&1 || fail "the servers start"
ok "the servers start"
first="$(address valkey)"
second="$(address valkey-2)"
[ "$(primary)" = valkey ] || fail "the watchers name the primary: $(primary)"
ok "the watchers name the primary"
[ "$(cli chf valkey 6379 set chf:test 1)" = OK ] || fail "the CHF writes its own keys"
ok "the CHF writes its own keys"
case "$(cli amf valkey 6379 get chf:test)" in *NOPERM*) ok "the AMF does not read them" ;; *) fail "the AMF does not read them" ;; esac
case "$(cli chf valkey-watch-1 26379 sentinel failover core)" in *NOPERM*) ok "an NF cannot change the primary" ;; *) fail "an NF cannot change the primary" ;; esac
case "$(docker run --rm --network "${project}_default" valkey/valkey:8-alpine valkey-cli -h valkey get chf:test 2>&1)" in
    *NOAUTH*) ok "without a login nobody comes in" ;; *) fail "without a login nobody comes in" ;;
esac
for _ in $(seq 20); do [ "$(cli chf valkey-2 6379 get chf:test)" = 1 ] && break; sleep 1; done
[ "$(cli chf valkey-2 6379 get chf:test)" = 1 ] || fail "the replica has the value"
ok "the replica has the value"

if [ -n "${1:-}" ]; then
    password="$(mktemp)"
    docker run --rm -v "${project}_certs_data:/certs:ro" valkey/valkey:8-alpine cat /certs/chf/valkey.password > "$password"
    watchers="$(address valkey-watch-1):26379,$(address valkey-watch-2):26379,$(address valkey-watch-3):26379"
    VALKEY_WATCHERS_URL="tcp://$watchers?sentinel=core" VALKEY_PASSWORD_FILE="$password" \
        "$1/tests/integration/store_restart_tests" --gtest_filter='ValkeyFailover.*' > "$password.log" 2>&1 &
    client=$!
    sleep 2
fi
began="$(date +%s)"
docker kill "$(dc ps -q valkey)" > /dev/null
for _ in $(seq 40); do [ "$(primary)" = valkey-2 ] && break; sleep 1; done
[ "$(primary)" = valkey-2 ] || fail "the replica takes over"
ok "the replica takes over within $(($(date +%s) - began)) s"
[ "$(cli chf valkey-2 6379 get chf:test) $(cli chf valkey-2 6379 set chf:more 1)" = "1 OK" ] || fail "it has the value and takes new ones"
ok "it has the value and takes new ones"
if [ -n "${1:-}" ]; then
    wait "$client" || { cat "$password.log"; fail "the client of the NFs finds the new primary"; }
    ok "the client of the NFs finds the new primary; $(grep 'nothing could' "$password.log")"
    rm -f "$password" "$password.log"
fi
docker start "$(dc ps -aq valkey)" > /dev/null
for _ in $(seq 40); do [ "$(cli chf valkey 6379 get chf:more)" = 1 ] && break; sleep 1; done
case "$(cli chf valkey 6379 get chf:more) $(cli chf valkey 6379 set chf:test 2)" in "1 READONLY"*) ;; *) fail "the old primary comes back as the replica" ;; esac
ok "the old primary comes back as the replica"
echo "$passed passed"
