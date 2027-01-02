#!/usr/bin/env bash
# Writes one Kubernetes Secret manifest per NF Helm chart, from the lab PKI (REVIEW-5ae0ef1 DEP-01,
# ADR-0513). Each chart mounts its own Secret, "<nf>-certs", at /build/certs with the layout
# CERTS_DIR expects; each Secret holds only that NF's material:
#   ca.crt              the lab root CA                  -> ca/ca.crt
#   cert.pem, key.pem   the NF's certificate and key     -> <nf>/cert.pem, <nf>/key.pem
#   nrf-jwt-public.pem  verifies NRF-issued tokens       -> nrf-jwt/public.pem
#   nrf-jwt-private.pem (nrf only) signs them            -> nrf-jwt/private.pem
#   valkey.password     (Valkey NFs) its ACL password    -> <nf>/valkey.password  (ADR-0514)
#   kakma.kek           (aanf only) seals KAKMA at rest  -> aanf/kakma.kek        (ADR-0514)
#   keys.kek            (seal only) seals the keys of applications -> seal/keys.kek (ADR-1092)
#   sim-keys            (udr, udm) encrypts the SIM keys -> <nf>/sim-keys           (ADR-1018)
#   suci-1.key, suci-2.key (udm only) open the SUCIs    -> udm/suci-<n>.key        (ADR-1017)
#   af-identifiers.key (udm only) hides the SUPI from AFs   -> udm/af-identifiers.key (ADR-1063)
#   entries.kek         (ddnmf only) seals its entries  -> ddnmf/entries.kek      (ADR-0928)
#   radius-secret       (tngf) for the access points -> tngf/radius-secret            (ADR-0887)
#   radius-secret       (nssaaf) for the AAA servers of slices -> nssaaf/radius-secret (ADR-0907)
#   device-keys.json    (adm) of the Ambient IoT devices -> adm/device-keys.json       (ADR-0979)
#   settings-keys, etcd-ca.crt, etcd-cert.pem, etcd-key.pem (node-config only) -> node-config/... (ADR-1022)
#   capif only (ADR-0794): trust-bundle.pem -> capif/trust-bundle.pem, regsec.kek -> capif/regsec.kek,
#   capif-ca.crt / capif-ca.key -> capif-ca/ca.{crt,key} (the CA that signs API invoker and API
#   provider function certificates), capif-issuer-public.pem -> capif-issuer/public.pem
# plus the Secrets "postgres-chf-certs" and "valkey-certs" of the databases chart (ADR-1030), and
# "li-admf-database" with li-admf (ADR-1031). A Valkey of your own needs users.acl of the latter as its `--aclfile` (ADR-0571).
# Certificates come from scripts/gen-lab-pki.sh (generated into certs/ if missing, CA reused), so
# each names DNS:<nf> -- the chart's Service name. LAB ONLY: a production cluster brings its own CA
# (e.g. cert-manager) and fills Secrets with the same keys.
#
# usage: scripts/helm/lab-pki-secrets.sh [nf ...] | kubectl apply -n <namespace> -f -
#        (no arguments: every NF chart under deploy/helm)
# LAB_CLUSTER_DOMAIN=<namespace>.svc.cluster.local puts the names of the Services into the certificates,
# which the NFs register at the NRF (ADR-1055); scripts/helm/install.sh sets it.
set -euo pipefail

REPO_ROOT="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")/../.." &>/dev/null && pwd)"
CERTS_DIR="${REPO_ROOT}/certs"

NFS=("$@")
if [ ${#NFS[@]} -eq 0 ]; then
    for chart in "${REPO_ROOT}"/deploy/helm/*/Chart.yaml; do
        nf="$(basename "$(dirname "${chart}")")"
        # nwdaf-mtlf mounts the NWDAF's own Secret, nwdaf-certs (ADR-0517).
        case "${nf}" in keycloak | oam-gui-bff | nwdaf-mtlf | databases | doris | kafka | valkey-cluster | postgres-li) continue ;; esac
        NFS+=("${nf}")
    done
fi

# postgres-chf: the databases chart (ADR-1030), with the etcd of node-config.
# capif: these publish their APIs there and get their credential from it, installed or not (ADR-0994).
also=()
for nf in "${NFS[@]}"; do case "${nf}" in nef | uae | vae | ees | ecs | adaes | seal) also=(capif) ;; esac; done
"${REPO_ROOT}/scripts/gen-lab-pki.sh" nrf node-config postgres-chf "${also[@]}" "${NFS[@]}" >&2

b64() { base64 -w0 <"$1"; }
need() { [ -f "$1" ] || { echo "lab-pki-secrets.sh: missing $1" >&2; exit 1; }; }
# The NFs on the lab Valkey; must match VALKEY_NFS in scripts/gen-lab-pki.sh.
is_valkey_nf() { case "$1" in amf | upf | scp | nssf | gmlc | lmf | smsf | nsacf | bsf | pcf | udm | ausf | chf | nwdaf | dccf | adrf | li-mdf | li-mdf3 | mfaf | aanf | capif | smf | nrf | ucmf | cbcf | ees | ecs | adaes | seal | mbsmf | mbstf | mbsf | msgin5g | msggw | mmtel | nef | uae | vae | ddnmf | nssms | nsms) return 0 ;; esac; return 1; }

for nf in "${NFS[@]}"; do
    cat <<EOF
---
apiVersion: v1
kind: Secret
metadata:
  name: ${nf}-certs
  labels:
    app.kubernetes.io/name: ${nf}
    app.kubernetes.io/part-of: 5gc-lab
type: Opaque
data:
  ca.crt: $(b64 "${CERTS_DIR}/ca/ca.crt")
  cert.pem: $(b64 "${CERTS_DIR}/${nf}/cert.pem")
  key.pem: $(b64 "${CERTS_DIR}/${nf}/key.pem")
  nrf-jwt-public.pem: $(b64 "${CERTS_DIR}/nrf-jwt/public.pem")
EOF
    if [ "${nf}" = "tngf" ]; then # ADR-0887: shared with the access points
        need "${CERTS_DIR}/tngf/radius-secret"
        echo "  radius-secret: $(b64 "${CERTS_DIR}/tngf/radius-secret")"
    fi
    if [ "${nf}" = "node-config" ]; then # ADR-1022: the seal of the settings; its etcd cluster's identity
        need "${CERTS_DIR}/node-config/settings-keys"
        echo "  settings-keys: $(b64 "${CERTS_DIR}/node-config/settings-keys")"
        for f in ca.crt cert.pem key.pem; do
            echo "  etcd-${f}: $(b64 "${CERTS_DIR}/node-config/etcd/${f}")"
        done
    fi
    if [ "${nf}" = "adm" ]; then # ADR-0979: the keys of the Ambient IoT devices
        need "${CERTS_DIR}/adm/device-keys.json"
        echo "  device-keys.json: $(b64 "${CERTS_DIR}/adm/device-keys.json")"
    fi
    if [ "${nf}" = "nrf" ]; then
        echo "  nrf-jwt-private.pem: $(b64 "${CERTS_DIR}/nrf-jwt/private.pem")"
    fi
    # ADR-0514: the NF's Valkey ACL password (gen-lab-pki.sh writes one per Valkey NF) and the
    # AAnF's KAKMA KEK. The charts of these NFs mount the keys as required items (ADR-0571), so a
    # missing file stops this script here instead of leaving the pod in ContainerCreating.
    if is_valkey_nf "${nf}"; then
        need "${CERTS_DIR}/${nf}/valkey.password"
        echo "  valkey.password: $(b64 "${CERTS_DIR}/${nf}/valkey.password")"
    fi
    if [ "${nf}" = "aanf" ]; then
        need "${CERTS_DIR}/aanf/kakma.kek"
        echo "  kakma.kek: $(b64 "${CERTS_DIR}/aanf/kakma.kek")"
    fi
    if [ "${nf}" = "seal" ]; then
        need "${CERTS_DIR}/seal/keys.kek"
        echo "  keys.kek: $(b64 "${CERTS_DIR}/seal/keys.kek")"
    fi
    if [ "${nf}" = "udr" ] || [ "${nf}" = "udm" ]; then
        need "${CERTS_DIR}/${nf}/sim-keys"
        echo "  sim-keys: $(b64 "${CERTS_DIR}/${nf}/sim-keys")"
    fi
    if [ "${nf}" = "udm" ]; then
        for f in suci-1.key suci-2.key af-identifiers.key; do
            need "${CERTS_DIR}/udm/${f}"
            echo "  ${f}: $(b64 "${CERTS_DIR}/udm/${f}")"
        done
    fi
    if [ "${nf}" = "sepp" ]; then
        need "${CERTS_DIR}/sepp/topology.key"
        echo "  topology.key: $(b64 "${CERTS_DIR}/sepp/topology.key")"
    fi
    if [ "${nf}" = "li-admf" ]; then # ADR-1031: the login at the PostgreSQL of the warrants
        password="${CERTS_DIR}/li-admf/database.password"
        [ -s "${password}" ] || (umask 077 && openssl rand -hex 24 | tr -d '\n' > "${password}")
        login="${CERTS_DIR}/li-admf/database.url"
        (umask 077 && printf 'postgresql://li_admf:%s@postgres-li:5432/li_admf' "$(cat "${password}")" > "${login}")
        li_database=1
    fi
    if [ "${nf}" = "ddnmf" ]; then
        need "${CERTS_DIR}/ddnmf/entries.kek"
        echo "  entries.kek: $(b64 "${CERTS_DIR}/ddnmf/entries.kek")"
    fi
    if [ "${nf}" = "capif" ]; then
        for f in capif/trust-bundle.pem capif/regsec.kek capif-ca/ca.crt capif-ca/ca.key \
            capif-issuer/public.pem capif-token/private.pem; do
            need "${CERTS_DIR}/${f}"
        done
        echo "  trust-bundle.pem: $(b64 "${CERTS_DIR}/capif/trust-bundle.pem")"
        echo "  regsec.kek: $(b64 "${CERTS_DIR}/capif/regsec.kek")"
        echo "  capif-ca.crt: $(b64 "${CERTS_DIR}/capif-ca/ca.crt")"
        echo "  capif-ca.key: $(b64 "${CERTS_DIR}/capif-ca/ca.key")"
        echo "  capif-issuer-public.pem: $(b64 "${CERTS_DIR}/capif-issuer/public.pem")"
        echo "  capif-token-private.pem: $(b64 "${CERTS_DIR}/capif-token/private.pem")"
    fi
    # ADR-0994: what an API provider domain of CAPIF is given by the operator of the CCF.
    case "${nf}" in nef | uae | vae | ees | ecs | adaes | seal)
        for f in ccf-ca.crt trust-bundle.pem token-public.pem credential.jwt; do
            need "${CERTS_DIR}/capif-provider/${f}"
            echo "  capif-provider-${f}: $(b64 "${CERTS_DIR}/capif-provider/${f}")"
        done
        ;;
    esac
done

# ADR-1030: the databases chart. PostgreSQL with its login at etcd, and Valkey with the ACL file that
# the passwords above belong to (ADR-0571) and the passwords of the replica and the watchers.
secret() { # name, then key=file ...
    local name="$1" pair
    shift
    cat <<EOF
---
apiVersion: v1
kind: Secret
metadata:
  name: ${name}
  labels:
    app.kubernetes.io/part-of: 5gc-lab
type: Opaque
data:
EOF
    for pair in "$@"; do
        need "${CERTS_DIR}/${pair#*=}"
        echo "  ${pair%%=*}: $(b64 "${CERTS_DIR}/${pair#*=}")"
    done
}
secret postgres-chf-certs ca.crt=ca/ca.crt cert.pem=postgres-chf/cert.pem key.pem=postgres-chf/key.pem \
    etcd-ca.crt=postgres-chf/etcd/ca.crt etcd-cert.pem=postgres-chf/etcd/cert.pem etcd-key.pem=postgres-chf/etcd/key.pem
secret valkey-certs users.acl=valkey/users.acl watcher.acl=valkey/watcher.acl \
    watcher.password=valkey/watcher.password replica.password=valkey/replica.password
[ -z "${li_database:-}" ] || secret li-admf-database password=li-admf/database.password url=li-admf/database.url
