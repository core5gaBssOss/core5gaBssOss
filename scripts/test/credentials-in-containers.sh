#!/usr/bin/env bash
# Gap SEC-02 of ADR-0860 (ADR-0875): every certificate, the CA and the key for access tokens change
# while the real NFs run, a phone has traffic, and sessions are set up without a pause. Nothing is
# restarted, no request between NFs fails, and a peer of the old CA or a revoked one is refused.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf
#   scripts/test/credentials-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
certs="$(mktemp -d)" # a copy: the certificates of the tree stay as they are
tree="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$1/CMakeCache.txt")"
CERTS_DIR="$certs" "$tree/scripts/gen-lab-pki.sh" nrf udr udm ausf pcf amf smf upf hello-nf >/dev/null 2>&1
change_configs() { # every NF checks the revocation list; it is empty at first
    CERTS_DIR="$certs" "$src/scripts/rotate-lab-pki.sh" crl
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
nfs=(nrf udr udm ausf pcf amf smf upf)
rotate() { CERTS_DIR="$certs" TOKEN_LIFETIME=0 "$src/scripts/rotate-lab-pki.sh" "$@"; }

# Without a pause: the phone's second session is released and set up again, which takes the AMF, SMF,
# PCF, UDM and UPF; and ten pings a second in the first one.
docker exec -d "$id-ran" sh -c "exec ping -O -i 0.1 -W 1 -I $(data_if) $dn > /out/pings.txt 2>&1"
rm -rf "$out/stop" "$out/old" "$out/nrf2.log" # of an earlier run
( while [ ! -e "$out/stop" ]; do
    docker exec "$id-ran" /ransim/nr-cli imsi-999700000000001 -e 'ps-release 2' >/dev/null 2>&1 || true; sleep 0.7
done ) &
sessions() { count "$out/ue.log" 'PDU session\[2\] is successful'; }
more_sessions() { # name: two more within 15 s
    local n; n=$(sessions)
    for _ in $(seq 75); do [ "$(sessions)" -ge $((n + 2)) ] && return 0; sleep 0.2; done
    touch "$out/stop"; fail "$1: no new sessions"
}
serial() { # of the certificate that the NRF shows
    docker exec "$id-core" curl -sv --cacert "$home/certs/ca/ca.crt" --cert "$home/certs/hello-nf/cert.pem" \
        --key "$home/certs/hello-nf/key.pem" https://127.0.0.1:7777/ 2>&1 | grep -E 'start date|issuer' | tr -d '\n'
}
more_sessions before; first=$(serial)
echo "== new certificates for all"; rotate leaf "${nfs[@]}"; sleep 2; more_sessions leaf
[ "$(serial)" != "$first" ] || fail "the NRF still shows the old certificate"
echo "== a new key for tokens"; rotate token; more_sessions token
echo "== a new CA"
mkdir "$out/old"; cp "$certs"/hello-nf/*.pem "$out/old/"
rm -r "$certs/ca/crl.pem" "$certs/ca/revoked" # of the old CA; no NF has tls_crl_path here
rotate ca; sleep 2; more_sessions ca
touch "$out/stop"; wait
echo "sessions set up meanwhile: $(sessions)"

nrf() { # folder with cert.pem and key.pem: the HTTP status, 000 when the connection is refused
    docker exec "$id-core" curl -s -o /dev/null -w '%{http_code}' --cacert "$home/certs/ca/ca.crt" --cert "$1/cert.pem" --key "$1/key.pem" \
        'https://127.0.0.1:7777/nnrf-disc/v1/nf-instances?target-nf-type=AMF&requester-nf-type=SMF' || true
}
good=$(nrf "$home/certs/hello-nf"); old=$(nrf /out/old)
echo "NRF: a peer of the new CA gets $good, one of the old CA $old"
[ "$good" != 000 ] && [ "$old" = 000 ] || fail "the wrong peer was let in, or the right one was not"

echo "== a revoked certificate (the NRF started with tls_crl_path)"
rotate crl
docker exec "$id-core" sh -c 'kill $(pidof nrf)'; sleep 1
docker exec -d -e SBI_TLS_CRL_PATH="$home/certs/ca/crl.pem" -e SMF_REDIS_URL= "$id-core" sh -c "exec '$build/nfs/nrf/nrf' > /out/nrf2.log 2>&1"
wait_for 20 "$out/nrf2.log" 'starting'; sleep 1
before=$(nrf "$home/certs/hello-nf"); rotate revoke hello-nf; sleep 2; after=$(nrf "$home/certs/hello-nf")
echo "NRF: before $before, after $after"
[ "$before" != 000 ] && [ "$after" = 000 ] || fail "the revoked peer was let in"

docker exec "$id-ran" sh -c 'kill -INT $(pidof ping)' || true; sleep 0.5
grep 'packets transmitted' "$out/pings.txt"
grep -q ' 0% packet loss' "$out/pings.txt" || fail "traffic was lost"
bad=$(cat "$out"/{nrf,udr,udm,ausf,pcf,amf,smf,upf}.log | grep -ciE 'handshake failed|is no longer trusted|signature|status 401|HTTP 401|SSL' || true)
if [ "$bad" != 0 ]; then
    cat "$out"/{nrf,udr,udm,ausf,pcf,amf,smf,upf}.log | grep -iE 'handshake failed|is no longer trusted|signature|status 401|HTTP 401|SSL' | sort | uniq -c | sort -rn | head
fi
for nf in "${nfs[@]}"; do grep -q 'TLS files changed' "$out/$nf.log" || fail "$nf did not take the new files"; done
echo "refusals in the logs of the NFs: $bad (the old peer above is one)"
[ "$bad" -le 1 ] || fail "requests between NFs were refused"
rm -rf "$certs"
echo "PASS  logs: $out"
