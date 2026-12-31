#!/usr/bin/env bash
# ADR-1025: with-secrets.sh <node> <program> [arguments]: fetches the secrets of the node into memory
# (a tmpfs) with the node's certificate and then becomes the program. A restart fetches them again,
# so a changed password is used after a restart. Not `sh`: dash drops variables with a hyphen in the name, such as
# LI-MDF_CONFIG_FILE, and the program would run with the settings of a single machine (ADR-1033).
set -eu
node="$1"
shift
export HOME=/tmp BAO_CACERT=/build/certs/ca/ca.crt BAO_CLIENT_TIMEOUT=5s BAO_MAX_RETRIES=0
export BAO_CLIENT_CERT="/build/certs/$node/cert.pem" BAO_CLIENT_KEY="/build/certs/$node/key.pem"
BAO_TOKEN=""
for _ in $(seq 60); do
    for server in openbao-1 openbao-2 openbao-3; do
        export BAO_ADDR="https://$server:8200"
        BAO_TOKEN="$(/bao/bao login -method=cert -token-only -no-store "name=$node" 2> /tmp/openbao.log)" && break 2
    done
    sleep 1
done
[ -n "$BAO_TOKEN" ] || { echo "$node: no secrets from OpenBao: $(tail -n 2 /tmp/openbao.log)" >&2; exit 1; }
export BAO_TOKEN
umask 077
while read -r name files; do
    [ "$name" = "$node" ] || continue
    for file in $files; do
        mkdir -p "/run/secrets-of-node/${file%/*}"
        /bao/bao kv get -mount=5gc -field="$(echo "$file" | tr '/' '~')" "nodes/$node" > "/run/secrets-of-node/$file"
    done
done < /scripts/secrets.txt
/bao/bao token revoke -self > /dev/null 2>&1 || true
unset BAO_TOKEN BAO_ADDR BAO_CACERT BAO_CLIENT_CERT BAO_CLIENT_KEY BAO_CLIENT_TIMEOUT BAO_MAX_RETRIES
exec "$@"
