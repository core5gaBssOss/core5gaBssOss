#!/usr/bin/env bash
# Changes the lab's certificates, its CA and the key for access tokens while the NFs run (ADR-0875).
# The NFs see a changed file within a second; nothing is restarted. Each file is put in place with
# one rename, so nobody reads half of it.
#
#   scripts/rotate-lab-pki.sh leaf [nf ...]   a new key and certificate for these NFs, or for all
#   scripts/rotate-lab-pki.sh ca              a new CA, and new certificates of it for all
#   scripts/rotate-lab-pki.sh token           a new key for access tokens
#   scripts/rotate-lab-pki.sh revoke <nf>     put the certificate of <nf> on the list ca/crl.pem
#   scripts/rotate-lab-pki.sh crl             the list again, with a new date (before 30 days are over)
#
# Compose: docker compose ... run --rm --entrypoint /build/scripts/rotate-lab-pki.sh pki-init <...>
# needs openssl in the image; or run it on a host folder with CERTS_DIR=<dir>.
# `ca` and `token` first make everybody accept the old and the new, then change, then drop the old.
# TOKEN_LIFETIME (default 3600 s, the NRF's): how long `token` waits before the old key goes.
set -euo pipefail
here="$(cd "$(dirname "$0")" && pwd)"
certs="${CERTS_DIR:-$here/../certs}"
certs="$(cd "$certs" && pwd)"
seen=3 # seconds until every NF has looked at its files; they look once a second
work="$(mktemp -d "$certs/.rotate.XXXXXX")" # on the same file system, for the rename
trap 'rm -rf "$work"' EXIT
fail() { echo "rotate: $1" >&2; exit 1; }
put() { # <new file> <place>: with the owner and the rights of the old one
    # In place of a link to OpenBao (ADR-1025) a file: its NF reads it at once.
    if [ -L "$2" ]; then chmod 640 "$1"; chown --reference="$(dirname "$2")" "$1" 2>/dev/null || true
    elif [ -e "$2" ]; then chmod --reference="$2" "$1"; chown --reference="$2" "$1" 2>/dev/null || true; fi
    mv -f "$1" "$2"
}
all_nfs() { (cd "$certs" && for d in */cert.pem; do dirname "$d"; done); }
new_key() { openssl ecparam -name prime256v1 -genkey -noout -out "$1"; }

leaves() {
    rm -rf "$work/new"; mkdir -p "$work/new/ca"
    cp "$certs/ca/ca.key" "$certs/ca/ca.crt" "$work/new/ca/"
    CERTS_DIR="$work/new" "$here/gen-lab-pki.sh" "$@" > "$work/log" 2>&1 || { cat "$work/log" >&2; fail "no certificates made"; }
    for nf in "$@"; do
        put "$work/new/$nf/key.pem" "$certs/$nf/key.pem"
        put "$work/new/$nf/cert.pem" "$certs/$nf/cert.pem"
    done
    echo "new certificates: $*"
}

trust() { # <pem ...>: what everybody trusts. The first is the CA that signs (gen-lab-pki.sh).
    cat "$@" > "$work/ca.crt"
    if [ -f "$certs/capif-ca/ca.crt" ]; then
        cat "$@" "$certs/capif-ca/ca.crt" > "$work/bundle"; put "$work/bundle" "$certs/capif/trust-bundle.pem"
        if [ -f "$certs/capif-provider/trust-bundle.pem" ]; then # ADR-0994
            cat "$@" "$certs/capif-ca/ca.crt" > "$work/bundle"; put "$work/bundle" "$certs/capif-provider/trust-bundle.pem"
        fi
    fi
    put "$work/ca.crt" "$certs/ca/ca.crt"
}

revocation_list() { # [certificate to revoke]
    local db="$certs/ca/revoked"
    mkdir -p "$db"; touch "$db/index"; [ -f "$db/number" ] || echo 01 > "$db/number"
    printf '[ca]\ndefault_ca=d\n[d]\ndatabase=%s\ncrlnumber=%s\ndefault_md=sha256\ndefault_crl_days=30\nunique_subject=no\n' \
        "$db/index" "$db/number" > "$work/cnf"
    openssl x509 -in "$certs/ca/ca.crt" -out "$work/issuer"
    local ca=(openssl ca -config "$work/cnf" -cert "$work/issuer" -keyfile "$certs/ca/ca.key")
    if [ $# = 1 ]; then "${ca[@]}" -revoke "$1" 2>/dev/null || fail "not revoked: is it of this CA, and not on the list yet?"; fi
    "${ca[@]}" -gencrl -out "$work/crl.pem" 2>/dev/null
    chmod 644 "$work/crl.pem"
    put "$work/crl.pem" "$certs/ca/crl.pem"
}

case "${1:-}" in
leaf)
    shift
    [ $# -gt 0 ] || mapfile -t nfs < <(all_nfs)
    [ $# -gt 0 ] && nfs=("$@")
    for nf in "${nfs[@]}"; do [ -f "$certs/$nf/cert.pem" ] || fail "$nf has no certificate"; done
    leaves "${nfs[@]}" ;;
ca)
    [ ! -f "$certs/ca/crl.pem" ] || fail "ca/crl.pem is the list of the CA in use. Take tls_crl_path out of the settings, restart, move ca/crl.pem and ca/revoked away, then change the CA"
    openssl x509 -in "$certs/ca/ca.crt" -out "$work/old.crt"
    new_key "$work/ca.key"
    openssl req -x509 -new -key "$work/ca.key" -days 365 -sha256 \
        -subj "/O=5gc-r19 Lab/CN=5gc-r19 Lab Root CA $(date -u +%Y%m%d%H%M%S)" \
        -addext "basicConstraints=critical,CA:true" -addext "keyUsage=critical,keyCertSign,cRLSign" -out "$work/new.crt"
    trust "$work/old.crt" "$work/new.crt"; echo "both CAs are trusted"; sleep "$seen"
    put "$work/ca.key" "$certs/ca/ca.key"
    trust "$work/new.crt" "$work/old.crt"
    mapfile -t nfs < <(all_nfs)
    leaves "${nfs[@]}"; sleep "$seen"
    trust "$work/new.crt"; echo "the old CA is not trusted any more" ;;
token)
    dir="$certs/nrf-jwt"
    new_key "$work/private.pem"; openssl ec -in "$work/private.pem" -pubout -out "$work/new.pub" 2>/dev/null
    openssl pkey -pubin -in "$dir/public.pem" -pubout -out "$work/old.pub" # its first key
    cat "$work/old.pub" "$work/new.pub" > "$work/both"
    put "$work/both" "$dir/public.pem"; echo "tokens of both keys are accepted"; sleep "$seen"
    put "$work/private.pem" "$dir/private.pem"; echo "the NRF signs with the new key"
    sleep $((seen + ${TOKEN_LIFETIME:-3600}))
    put "$work/new.pub" "$dir/public.pem"; echo "the old key is not accepted any more" ;;
revoke) [ -f "$certs/${2:?which NF?}/cert.pem" ] || fail "$2 has no certificate"
    revocation_list "$certs/$2/cert.pem"; echo "revoked: $2 (checked by NFs that have tls_crl_path)" ;;
crl) revocation_list; echo "new list: $certs/ca/crl.pem" ;;
*) sed -n '2,13p' "$0"; exit 2 ;;
esac
