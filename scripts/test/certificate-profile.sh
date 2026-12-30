#!/usr/bin/env bash
# ADR-1027: do the certificates have the profile of TS 33.310 6.1.3c.3 (table 6.1.3c.3-1)?
#
#   scripts/test/certificate-profile.sh [folder]    without a folder, new ones of gen-lab-pki.sh are checked
#
# Not checked, because it is not built: the NF instance ID as urn:uuid in subjectAltName.
set -euo pipefail
cd "$(dirname "$0")/../.."
folder="${1:-}"
if [ -z "$folder" ]; then
    folder="$(mktemp -d)"
    trap 'rm -rf "$folder"' EXIT
    CERTS_DIR="$folder" scripts/gen-lab-pki.sh nrf amf smf sepp sepp-b ddnmf eir imsas provisioning > /dev/null 2>&1
fi
types="$(python3 -c '
import re
text = open("specs/5G_APIs-REL-19/TS29510_Nnrf_NFManagement.yaml").read()
part = text[text.index("\n    NFType:") + 1:]
part = part[:re.search(r"\n    [A-Z]\w+:", part).start()]
print("\n".join(re.findall(r"- \W?([A-Z0-9_]+)", part)))')"
faults=0
checked=0
for cert in "$folder"/*/cert.pem; do
    nf="$(basename "$(dirname "$cert")")"
    text="$(openssl x509 -in "$cert" -noout -text)"
    want() { grep -qE "$2" <<< "$text" || { echo "$nf: $1"; faults=$((faults + 1)); }; }
    want "version 3" 'Version: 3 '
    want "signed with ECDSA and SHA-256 or better" 'Signature Algorithm: ecdsa-with-SHA(256|384|512)'
    want "O is the home domain" 'Subject: O ?= ?5gc\.mnc[0-9]{3}\.mcc[0-9]{3}\.3gppnetwork\.org'
    want "keyUsage, critical" 'Key Usage: critical'
    want "only digitalSignature" '^ +Digital Signature$'
    want "client and server" 'TLS Web Server Authentication, TLS Web Client Authentication'
    want "authority key identifier" 'Authority Key Identifier'
    want "revocation list" 'CRL Distribution Points'
    want "subjectAltName, critical, with a DNS name" 'Subject Alternative Name: critical'
    want "a DNS name" 'DNS:'
    days="$(openssl x509 -in "$cert" -noout -startdate -enddate | cut -d= -f2 | xargs -d '\n' -n1 date +%s -d | paste -sd' ' | awk '{print int(($2 - $1) / 86400)}')"
    [ "$days" -le 1096 ] || { echo "$nf: valid for more than 3 years"; faults=$((faults + 1)); }
    type="$(openssl asn1parse -in "$cert" | sed -n '/1.3.6.1.5.5.7.1.34/{n;s/.*DUMP\]://p}')"
    if [ -n "$type" ]; then
        type="$(python3 -c 'import sys; b = bytes.fromhex(sys.argv[1]); print(b[4:4 + b[3]].decode())' "$type")"
        grep -qx "$type" <<< "$types" || { echo "$nf: $type is no NFType of TS 29.510"; faults=$((faults + 1)); }
    fi
    printf '%-14s %s\n' "$nf" "${type:-no NF type}"
    checked=$((checked + 1))
done
echo "$checked certificates, $faults faults"
[ "$checked" -gt 0 ] && [ "$faults" = 0 ]
