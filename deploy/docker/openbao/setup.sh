#!/bin/sh
# ADR-1025: runs once at each start of the lab, before the nodes. It prepares OpenBao the first time,
# and moves every password and key that gen-lab-pki.sh has made from the certificate volume into it.
# In its place stays a link to where the node's start (with-secrets.sh) puts it, in memory.
#
#   docker compose ... run --rm --no-deps secrets             as at each start
#   docker compose ... run --rm --no-deps secrets changed     also what was changed since; then restart those nodes
#   docker compose ... run --rm --no-deps secrets back        everything back into files, for a version without OpenBao
#   docker compose ... run --rm --no-deps -T secrets snapshot > file    a copy of OpenBao; it opens only with seal.key
set -eu
what="${1:-start}"
certs=/build/certs
export HOME=/tmp BAO_CACERT="$certs/ca/ca.crt" BAO_CLIENT_CERT="$certs/openbao/cert.pem" BAO_CLIENT_KEY="$certs/openbao/key.pem"

for try in $(seq 60); do
    for server in openbao-1 openbao-2 openbao-3; do
        export BAO_ADDR="https://$server:8200"
        # Ready, or new and waiting to be prepared: that is done at the first one.
        BAO_MAX_RETRIES=0 BAO_CLIENT_TIMEOUT=3s bao status > /tmp/status 2>&1 && break 2
        if [ "$server" = openbao-1 ] && grep -q '^Initialized  *false' /tmp/status; then break 2; fi
    done
    [ "$try" -lt 60 ] || { echo "no OpenBao server answers: $(cat /tmp/status)" >&2; exit 1; }
    sleep 1
done
if grep -q '^Initialized  *false' /tmp/status; then
    # The recovery key is for a person, should this setup lose its rights: keep it elsewhere.
    (umask 077 && bao operator init -recovery-shares=1 -recovery-threshold=1 > "$certs/openbao/recovery.txt")
    chown 10002:10002 "$certs/openbao/recovery.txt"
    BAO_TOKEN="$(sed -n 's/^Initial Root Token: //p' "$certs/openbao/recovery.txt")"
    export BAO_TOKEN
    until bao status 2> /dev/null | grep -q '^HA Mode  *active'; do sleep 1; done
    bao secrets enable -path=5gc -version=2 kv > /dev/null
    until bao kv put -mount=5gc ready yes=1 > /dev/null 2>&1; do sleep 1; done
    bao auth enable cert > /dev/null
    # Who has the certificate of the vault itself may write; a node reads its own secrets only.
    bao policy write setup - > /dev/null << 'HCL'
path "5gc/data/nodes/*" { capabilities = ["create", "update", "read"] }
path "sys/policies/acl/node-*" { capabilities = ["create", "update"] }
path "auth/cert/certs/*" { capabilities = ["create", "update"] }
path "sys/storage/raft/snapshot" { capabilities = ["read"] }
HCL
    bao write auth/cert/certs/setup certificate=@"$certs/ca/ca.crt" allowed_common_names=openbao \
        token_policies=setup token_ttl=10m > /dev/null
    bao token revoke -self > /dev/null
    sed -i '/^Initial Root Token: /d' "$certs/openbao/recovery.txt"
    echo "OpenBao is prepared"
fi
# After a restart of all three it takes some seconds until one of them leads.
for try in $(seq 60); do
    BAO_TOKEN="$(BAO_MAX_RETRIES=0 bao login -method=cert -token-only -no-store name=setup 2> /tmp/login)" && break
    [ "$try" -lt 60 ] || { cat /tmp/login >&2; exit 1; }
    sleep 1
done
export BAO_TOKEN

if [ "$what" = snapshot ]; then
    bao operator raft snapshot save /tmp/snapshot > /dev/null
    cat /tmp/snapshot
    bao token revoke -self > /dev/null
    exit
fi

field() { echo "$1" | tr '/' '~'; }
stored() { bao kv get -mount=5gc -field="$(field "$2")" "nodes/$1" 2> /dev/null; } # node, file

# Node, and its files below certs/.
while read -r node files; do
    if [ "$what" = back ]; then
        for file in $files; do
            [ -L "$certs/$file" ] || continue
            (umask 027 && stored "$node" "$file" > "$certs/$file.back")
            [ -s "$certs/$file.back" ] || { echo "$file is not in OpenBao" >&2; exit 1; }
            chown 10001:0 "$certs/$file.back"
            mv "$certs/$file.back" "$certs/$file"
            echo "$node: $file is a file again"
        done
        continue
    fi
    set --
    moved=""
    for file in $files; do
        if [ ! -f "$certs/$file" ] || [ -L "$certs/$file" ]; then continue; fi
        # The node may be running with the changed one: a link now would show it the one it started with.
        if [ "$what" != changed ] && stored "$node" "$file" > /tmp/stored && ! cmp -s /tmp/stored "$certs/$file"; then
            echo "$node: $file was changed and stays a file. Run this with 'changed', then restart $node."
            continue
        fi
        moved="$moved $file"
        set -- "$@" "$(field "$file")=@$certs/$file"
    done
    rm -f /tmp/stored
    [ -n "$moved" ] || continue
    if bao kv get -mount=5gc "nodes/$node" > /dev/null 2>&1; then
        bao kv patch -method=rw -mount=5gc "nodes/$node" "$@" > /dev/null
    else
        bao kv put -mount=5gc "nodes/$node" "$@" > /dev/null
    fi
    printf 'path "5gc/data/nodes/%s" { capabilities = ["read"] }\n' "$node" |
        bao policy write "node-$node" - > /dev/null
    bao write "auth/cert/certs/$node" certificate=@"$certs/ca/ca.crt" allowed_common_names="$node" \
        token_policies="node-$node" token_ttl=5m > /dev/null
    for file in $moved; do
        [ "$(stored "$node" "$file" | sha256sum)" = "$(sha256sum < "$certs/$file")" ] ||
            { echo "$file did not arrive in OpenBao" >&2; exit 1; }
        ln -sf "/run/secrets-of-node/$file" "$certs/$file.link"
        mv "$certs/$file.link" "$certs/$file"
        echo "$node: $file"
    done
done < /scripts/secrets.txt
bao token revoke -self > /dev/null

# The nodes' images do not have the program that asks for the secrets.
cmp -s "$(command -v bao)" /bao/bao || { cp "$(command -v bao)" /bao/bao.new && mv /bao/bao.new /bao/bao; }
