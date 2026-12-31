#!/usr/bin/env bash
# ADR-1025: the passwords and keys of the nodes in OpenBao, for real, with the servers of the Compose file.
#
#   scripts/test/openbao-secrets.sh        needs Docker; makes and removes its own project
set -euo pipefail
cd "$(dirname "$0")/../.."
project="openbaotest$$"
dc() { docker compose -p "$project" -f deploy/docker/docker-compose.yml "$@"; }
trap 'dc down -v --remove-orphans > /dev/null 2>&1' EXIT
passed=0
ok() { passed=$((passed + 1)); echo "ok    $1"; }
fail() { echo "FAIL  $1"; dc logs --no-log-prefix --tail 12 openbao-1 openbao-2 secrets; exit 1; }
on_certs() { docker run --rm -v "${project}_certs_data:/build/certs" ubuntu:26.04 sh -c "$1"; }
as_node() { # node, command: started as Compose starts that node
    docker run --rm --network "${project}_default" --user 10001:0 --cap-drop ALL \
        --tmpfs /run/secrets-of-node:uid=10001,mode=0700,size=1m \
        -v "${project}_certs_data:/build/certs:ro" -v "${project}_bao:/bao:ro" \
        -v "$PWD/deploy/docker/openbao:/scripts:ro" -e LI-MDF_CONFIG_FILE=kept ubuntu:26.04 bash /scripts/with-secrets.sh "$1" bash -c "$2" 2>&1
}

dc up -d pki-init > /dev/null 2>&1
docker wait "$(dc ps -aq pki-init)" > /dev/null
before="$(on_certs 'cd /build/certs && sha256sum amf/valkey.password amf/context-backup.kek chf/valkey.password udm/sim-keys')"
dc up -d secrets > /dev/null 2>&1 || fail "the servers start"
[ "$(timeout 90 docker wait "$(dc ps -aq secrets)")" = 0 ] || fail "the secrets move to OpenBao"
ok "the secrets move to OpenBao"

files="$(tr ' ' '\n' < deploy/docker/openbao/secrets.txt | grep / | tr '\n' ' ')"
left="$(on_certs "cd /build/certs; for f in $files; do [ -L \$f ] || echo \$f; done")"
[ -z "$left" ] || fail "none stays on the disk: $left"
ok "none of the $(echo "$files" | wc -w) stays in the certificate volume"
after="$(as_node amf 'cd /build/certs && sha256sum amf/valkey.password amf/context-backup.kek')"
[ "$after" = "$(echo "$before" | head -2)" ] || fail "the AMF gets its own, unchanged: $after"
ok "the AMF gets its own, unchanged"
[ "$(as_node amf 'id -u; ls /run/secrets-of-node; env | grep -c BAO')" = "$(printf '10001\namf\n0')" ] || fail "only its own, and no access is left to its program"
ok "only its own, and no access is left to its program"
[ "$(as_node li-mdf 'env | grep ^LI-MDF')" = LI-MDF_CONFIG_FILE=kept ] || fail "a variable with a hyphen in its name reaches the program"
grep -q 'entrypoint: \["bash", "/scripts/with-secrets.sh", "li-mdf"' deploy/docker/docker-compose.yml || fail "a variable with a hyphen in its name reaches the program"
ok "a variable with a hyphen in its name reaches the program"
# With its certificate the AMF asks for the secrets of the UDM.
stolen="$(as_node amf 'export HOME=/tmp BAO_ADDR=https://openbao-2:8200 BAO_CACERT=/build/certs/ca/ca.crt BAO_CLIENT_CERT=/build/certs/amf/cert.pem BAO_CLIENT_KEY=/build/certs/amf/key.pem
    /bao/bao login -method=cert -no-print name=udm; echo "login $?"
    BAO_TOKEN=$(/bao/bao login -method=cert -token-only -no-store name=amf) /bao/bao kv get -mount=5gc nodes/udm; echo "read $?"')"
case "$stolen" in *"login 2"*"permission denied"*"read 2"*) ok "the AMF does not get those of the UDM" ;; *) fail "the AMF does not get those of the UDM: $stolen" ;; esac

case "$(as_node amf 'cat /build/certs/openbao/seal.key')" in *"Permission denied"*) ok "no node reads the key that opens OpenBao" ;; *) fail "no node reads the key that opens OpenBao" ;; esac
on_certs 'grep -q "Root Token" /build/certs/openbao/recovery.txt' && fail "the first administrator token is gone"
ok "the first administrator token is gone"

dc up -d --force-recreate --no-deps secrets > /dev/null 2>&1
[ "$(timeout 60 docker wait "$(dc ps -aq secrets)")" = 0 ] || fail "a second start of the lab changes nothing"
[ "$(as_node udm 'cd /build/certs && sha256sum udm/sim-keys')" = "$(echo "$before" | tail -1)" ] || fail "a second start of the lab changes nothing"
ok "a second start of the lab changes nothing"
dc run --rm --no-deps pki-init > /dev/null 2>&1 || fail "the certificate script runs again"
[ -z "$(on_certs "cd /build/certs; for f in $files; do [ -L \$f ] || echo \$f; done")" ] || fail "the certificate script makes none again"
ok "the certificate script makes none again"

# A changed key: used at once as a file, and moved when asked to.
on_certs 'cd /build/certs/nrf-jwt && cp public.pem /tmp/old && rm private.pem && echo changed > private.pem && chown 10001:0 private.pem'
secrets() { dc run --rm --no-deps -T secrets "$@" 2> /dev/null; }
case "$(secrets)" in *"private.pem was changed and stays a file"*) ;; *) fail "a changed key stays until the operator moves it" ;; esac
secrets changed > /dev/null
[ "$(as_node nrf 'cat /build/certs/nrf-jwt/private.pem')" = changed ] || fail "a changed key stays until the operator moves it"
ok "a changed key stays until the operator moves it"
[ "$(secrets snapshot | gzip -t && echo whole)" = whole ] || fail "a copy for the backup"
ok "a copy for the backup"

docker kill "$(dc ps -q openbao-1)" > /dev/null
began="$(date +%s)"
[ "$(as_node chf 'cd /build/certs && sha256sum chf/valkey.password')" = "$(echo "$before" | sed -n 3p)" ] || fail "with a server gone, the CHF still starts"
ok "with a server gone, the CHF still starts, after $(($(date +%s) - began)) s"
docker kill "$(dc ps -q openbao-2)" "$(dc ps -q openbao-3)" > /dev/null
docker start "$(dc ps -aq openbao-2)" "$(dc ps -aq openbao-3)" > /dev/null
[ "$(as_node chf 'cd /build/certs && sha256sum chf/valkey.password')" = "$(echo "$before" | sed -n 3p)" ] || fail "servers that restart open by themselves"
ok "servers that restart open by themselves"
secrets back > /dev/null || fail "everything goes back into files"
[ "$(on_certs 'cd /build/certs && sha256sum amf/valkey.password amf/context-backup.kek chf/valkey.password udm/sim-keys')" = "$before" ] || fail "everything goes back into files"
ok "everything goes back into files"
echo "$passed checks passed"
