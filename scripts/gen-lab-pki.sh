#!/usr/bin/env bash
# Generates a throwaway lab CA and per-NF leaf certificates for local TLS 1.3 + mTLS between NFs.
#
# NOT for production use as-is: this is a single self-signed root with no intermediate, no CRL/OCSP,
# no HSM-backed keys, and 1-year validity purely because "regenerate before it expires" is simpler
# than rotation machinery for a lab. Real deployment PKI (per TS 33.501) is out of scope here --
# this exists so libs/sbi-core's mTLS enforcement has real certs to test against. See
# docs/DECISIONS.md for the ADR this supports.
#
# Each NF gets ONE cert with BOTH serverAuth and clientAuth EKU, because every NF in this project
# is simultaneously an SBI server (exposing its own API) and an SBI client (calling other NFs) --
# see CLAUDE.md's non-negotiable rules. SAN covers 127.0.0.1/localhost since every NF in this lab
# runs on loopback; add real hostnames/IPs here if that ever changes.
#
# Usage: scripts/gen-lab-pki.sh [nf-name ...]
#   Defaults to: stub-nrf hello-nf
#   Output: certs/ca/ca.{key,crt}, certs/<nf-name>/{key,crt}.pem

set -euo pipefail

SCRIPT_DIR="$(cd -- "$(dirname -- "${BASH_SOURCE[0]}")" &>/dev/null && pwd)"
REPO_ROOT="$(cd -- "${SCRIPT_DIR}/.." &>/dev/null && pwd)"
CERTS_DIR="${CERTS_DIR:-${REPO_ROOT}/certs}"

NF_NAMES=("$@")
if [ ${#NF_NAMES[@]} -eq 0 ]; then
    NF_NAMES=(nrf hello-nf)
fi

mkdir -p "${CERTS_DIR}/ca"

echo "== Lab root CA =="
if [ ! -f "${CERTS_DIR}/ca/ca.key" ]; then
    openssl ecparam -name prime256v1 -genkey -noout -out "${CERTS_DIR}/ca/ca.key"
    openssl req -x509 -new -key "${CERTS_DIR}/ca/ca.key" \
        -days 365 -sha256 \
        -subj "/O=5gc-r19 Lab/CN=5gc-r19 Lab Root CA" \
        -addext "basicConstraints=critical,CA:true" \
        -addext "keyUsage=critical,keyCertSign,cRLSign" \
        -out "${CERTS_DIR}/ca/ca.crt"
    echo "  generated ${CERTS_DIR}/ca/ca.{key,crt}"
else
    echo "  ${CERTS_DIR}/ca/ca.key already exists, reusing (delete certs/ to force regeneration)"
fi

# ADR-0491: the SEPP is identified on N32 by its PLMN FQDN (TS 23.003 28.2), and the peer SEPP
# correlates an N32-f connection by the FQDN in this certificate (TS 29.573 5.3.3.2).
# ADR-0529 (TS 33.501 13.1.2): one certificate per PLMN's SEPP, naming only that PLMN -- a
# certificate whose PLMN-IDs map to different trust anchors is rejected. `sepp` is PLMN 001/01,
# `sepp-b` (the lab's partner) PLMN 001/02.
LAB_SEPP_FQDNS="${LAB_SEPP_FQDNS:-sepp.5gc.mnc001.mcc001.3gppnetwork.org}"
LAB_SEPP_B_FQDNS="${LAB_SEPP_B_FQDNS:-sepp.5gc.mnc002.mcc001.3gppnetwork.org}"
# A secret is there as a file, or as the link that the lab leaves in its place once OpenBao has it
# (ADR-1025): then it must not be made again.
there() { [ -s "$1" ] || [ -L "$1" ]; }

extra_sans() {
    local fqdns=""
    if [ "$1" = "sepp" ]; then fqdns="${LAB_SEPP_FQDNS}"; fi
    if [ "$1" = "sepp-b" ]; then fqdns="${LAB_SEPP_B_FQDNS}"; fi
    # The wildcard serves telescopic FQDNs "<label>.<SEPP FQDN>" (TS 33.501 13.1, ADR-0492).
    for f in ${fqdns}; do printf ',DNS:%s,DNS:*.%s' "${f}" "${f}"; done
    # ADR-1040: "<nf>=<address> ...", the fixed addresses of a Compose lab. The NRF tells the others an
    # address, and TLS compares what was dialled with the certificate.
    local entry
    for entry in ${LAB_ADDRESSES:-}; do
        case "${entry}" in "$1="*) printf ',IP:%s' "${entry#*=}" ;; esac
    done
    if [ "$1" = "imsgwf" ] || [ "$1" = "imsas" ]; then
        # ADR-0841: the IMS-GWF registers as NFType IMS_AS; the NRF reads the type's "_" as "-".
        printf ',DNS:ims-as'
    fi
    if [ "$1" = "smsc" ]; then
        # ADR-0844: the SMSC registers as NFType SMS_IWMSC; the NRF reads the type's "_" as "-".
        printf ',DNS:sms-iwmsc'
    fi
    if [ "$1" = "smsrouter" ]; then
        printf ',DNS:sms-router' # ADR-1106: NFType SMS_ROUTER ("_" as "-")
    fi
    if [ "$1" = "ipsmgw" ]; then
        printf ',DNS:ip-sm-gw' # ADR-1106: NFType IP_SM_GW
    fi
    if [ "$1" = "mbsmf" ]; then
        printf ',DNS:mb-smf' # ADR-1094: NFType MB_SMF ("_" as "-")
    fi
    if [ "$1" = "akma-af" ]; then
        # ADR-0906: NFType AF at the NRF, and the FQDN that the UE and the AAnF know it by.
        printf ',DNS:af,DNS:%s' "${LAB_AKMA_AF_FQDN:-self-care.operator.test}"
    fi
    if [ "$1" = "mmsc" ] || [ "$1" = "ees" ] || [ "$1" = "ecs" ] || [ "$1" = "adaes" ] || [ "$1" = "seal" ] || [ "$1" = "uae" ] ||
        [ "$1" = "msgin5g" ] || [ "$1" = "msggw" ] || [ "$1" = "mmtel" ] ||
        [ "$1" = "vae" ]; then
        # ADR-0926, ADR-0927: TS 29.510 has no NFType for an MMS node, an EES, an ECS
        # (ADR-1032), an ADAES (ADR-1078) or a UAE or VAE server (ADR-0972, ADR-0978): NFType AF.
        printf ',DNS:af'
    fi
    if [ "$1" = "uae" ]; then
        # ADR-0973: the FQDN that drones and the AAnF know it by.
        printf ',DNS:%s' "${LAB_UAE_FQDN:-drones.operator.test}"
    fi
    if [ "$1" = "vae" ]; then
        # ADR-0997: the FQDN that vehicles and the AAnF know it by.
        printf ',DNS:%s' "${LAB_VAE_FQDN:-vehicles.operator.test}"
    fi
    if [ "$1" = "ddnmf" ]; then
        # ADR-0928: NFType 5G_DDNMF ("_" as "-"), and the FQDN that the phone (TS 23.003 28.3.2.11)
        # and the AAnF know it by.
        printf ',DNS:5g-ddnmf,DNS:%s' \
            "${LAB_DDNMF_FQDN:-ddnmf.5gc.mnc070.mcc999.pub.3gppnetwork.org}"
    fi
    if [ "$1" = "node-config" ]; then
        printf ',DNS:node-config-1,DNS:node-config-2' # ADR-1022: its two instances in the lab
    fi
    if [ "$1" = "postgres-chf" ]; then
        printf ',DNS:postgres-chf-2' # ADR-1023: its standby, with the same certificate
    fi
    if [ "$1" = "openbao" ]; then
        printf ',DNS:openbao-1,DNS:openbao-2,DNS:openbao-3' # ADR-1025
    fi
    if [ "$1" = "nwdaf" ]; then
        # ADR-0517: the MTLF runs the NWDAF binary with this identity (CERTS_DIR/nwdaf/) behind the
        # name nwdaf-mtlf, which the AnLF's mtlf_base_url names and the SBI client verifies.
        printf ',DNS:nwdaf-mtlf,DNS:nwdaf-mtlf.%s' "${LAB_DOMAIN}" # ADR-1055: as the NRF tells it
    fi
    if [ -n "${LAB_CLUSTER_DOMAIN:-}" ]; then
        # ADR-1055: the name of its Service in a cluster, which it registers at the NRF.
        printf ',DNS:%s.%s' "$1" "${LAB_CLUSTER_DOMAIN}"
        if [ "$1" = "nwdaf" ]; then printf ',DNS:nwdaf-mtlf.%s' "${LAB_CLUSTER_DOMAIN}"; fi
    fi
}

# ADR-1027: the NF type of TS 29.510 for the certificate (nfTypes, RFC 9310); nothing for a program
# that has none there.
nf_type_of() {
    case "$1" in
    amf | smf | upf | udm | udr | udsf | ausf | pcf | nssf | bsf | nef | nrf | scp | nsacf | smsf | gmlc | lmf | chf | \
        nwdaf | mfaf | dccf | adrf | aanf | tsctsf | hss | scscf | icscf | pcscf | n3iwf | easdf | nswof | cbcf | ucmf | mbstf | mbsf | \
        nssaaf | aiotf | adm | dcsf | mf | sepp) echo "$1" | tr '[:lower:]' '[:upper:]' ;;
    sepp-b) echo SEPP ;;
    eir) echo 5G_EIR ;;
    ddnmf) echo 5G_DDNMF ;;
    gba-bsf) echo GBA_BSF ;;
    mbsmf) echo MB_SMF ;;
    imsas | imsgwf) echo IMS_AS ;;
    smsc) echo SMS_IWMSC ;;
    smsrouter) echo SMS_ROUTER ;;
    ipsmgw) echo IP_SM_GW ;;
    mmsc | ees | ecs | adaes | seal | uae | vae | msgin5g | msggw | mmtel | akma-af) echo AF ;;
    esac
}

# The PLMN of the lab (TS 23.003 28.2), and where its revocation list would be fetched.
LAB_DOMAIN="${LAB_DOMAIN:-5gc.mnc070.mcc999.3gppnetwork.org}"
LAB_CRL_URI="${LAB_CRL_URI:-http://crl.${LAB_DOMAIN}/ca.crl}"

# True when an existing certificate lacks one of the extra names above (ADR-0517): a cert made
# before a name was added would otherwise be kept forever by the "already exists" branch below.
lacks_extra_sans() {
    local want have name names
    want="$(extra_sans "$1")"
    [ -n "${want}" ] || return 1
    have="$(openssl x509 -in "${CERTS_DIR}/$1/cert.pem" -noout -ext subjectAltName 2>/dev/null)"
    have="${have//$'\n'/,}," # each name ends with a comma: 172.30.0.1 is not 172.30.0.15
    have="${have//IP Address:/IP:}"
    IFS=, read -ra names <<<"${want#,}"
    for name in "${names[@]}"; do
        case "${have}" in *"${name},"*) ;; *) return 0 ;; esac
    done
    return 1
}

for nf in "${NF_NAMES[@]}"; do
    nf_dir="${CERTS_DIR}/${nf}"
    mkdir -p "${nf_dir}"
    if [ "${nf}" = "tngf" ] && ! there "${nf_dir}/radius-secret"; then
        # ADR-0887: what the TNGF and the Wi-Fi access points share (RFC 2865 3).
        (umask 027 && openssl rand -hex 32 > "${nf_dir}/radius-secret")
        echo "  generated ${nf_dir}/radius-secret"
    fi
    if [ "${nf}" = "adm" ] && ! there "${nf_dir}/device-keys.json"; then
        # ADR-0979: the root keys KAIOT_root of the four Ambient IoT devices that the lab's UDR
        # knows: 88 (PLMN ID, 32 bits unstructured), PLMN 999-70, 1 to 4 (TS 23.003 31.2).
        (
            umask 027
            sep="{"
            for device in iJmfcAAAAAE= iJmfcAAAAAI= iJmfcAAAAAM= iJmfcAAAAAQ=; do
                printf '%s\n  "%s": "%s"' "${sep}" "${device}" "$(openssl rand -hex 16)"
                sep=","
            done > "${nf_dir}/device-keys.json"
            printf '\n}\n' >> "${nf_dir}/device-keys.json"
        )
        echo "  generated ${nf_dir}/device-keys.json"
    fi
    if [ "${nf}" = "nssaaf" ] && ! there "${nf_dir}/radius-secret"; then
        # ADR-0907: what the NSSAAF and the AAA server of a slice share.
        (umask 027 && openssl rand -hex 32 > "${nf_dir}/radius-secret")
        echo "  generated ${nf_dir}/radius-secret"
    fi

    if [ -f "${nf_dir}/key.pem" ] && lacks_extra_sans "${nf}"; then
        echo "== ${nf}: cert lacks a name in extra_sans, regenerating =="
    elif [ -f "${nf_dir}/key.pem" ]; then
        echo "== ${nf}: cert already exists, skipping =="
        # Group-readable (openssl otherwise writes private keys 0600, owner-only, regardless of
        # whether this branch or the fresh-generation branch below runs): every NF's own runtime
        # container in this project runs as root, so 0600-owned-by-root was never a problem here --
        # until Keycloak (ADR-0441/ADR-0442), whose official image drops privileges to UID 1000
        # (still GID 0, confirmed: `docker run --entrypoint id quay.io/keycloak/keycloak:26.0` ->
        # `uid=1000(keycloak) gid=0(root)`) and fails closed at startup unable to read a 0600
        # root-owned key.pem ("Failed to start server in (production) mode:
        # /build/certs/keycloak/key.pem", no further detail logged). This branch's own chmod is not
        # optional: a `certs_data` volume provisioned by an EARLIER run of this script (i.e. every
        # volume that already exists on a machine that ran ADR-0441's own compose Keycloak service
        # before this fix) hits this "already exists" branch forever after, never the fresh one
        # below -- meaning ADR-0441's own compose Keycloak could not actually have started against
        # such a volume as committed; this is disclosed in ADR-0442, not assumed fixed by the
        # fresh-generation branch alone.
        chmod 640 "${nf_dir}/key.pem" 2>/dev/null || true
        continue
    fi

    echo "== ${nf} =="
    openssl ecparam -name prime256v1 -genkey -noout -out "${nf_dir}/key.pem"
    # 0640 (owner rw, GROUP r, other none), not the openssl default 0600: every leaf key's group
    # owner is `root` (gid 0) in every container that runs this script, which is the SAME gid
    # Keycloak's own non-root UID 1000 process runs under -- group-read is therefore sufficient,
    # world-readable is not needed on this otherwise-shared, multi-user host. Still a lab-only
    # CA/keypair (this file's own header comment) -- the CA key itself (`ca.key`, which signs, and
    # is never read by a served container) is deliberately left at its default 0600.
    chmod 640 "${nf_dir}/key.pem"
    # ADR-1027: the profile of TS 33.310 6.1.3c.3, but for the NF instance ID.
    domain="${LAB_DOMAIN}"
    case "${nf}" in
    sepp) domain="${LAB_SEPP_FQDNS%% *}"; domain="${domain#sepp.}" ;;
    sepp-b) domain="${LAB_SEPP_B_FQDNS%% *}"; domain="${domain#sepp.}" ;;
    esac
    type="$(nf_type_of "${nf}")"
    type_extension=""
    name=""
    if [ -n "${type}" ]; then
        type_extension="1.3.6.1.5.5.7.1.34=ASN1:SEQUENCE:nf_types"$'\n'"[nf_types]"$'\n'"type=IA5STRING:${type}"
        case "${nf}" in sepp | sepp-b) ;; *) name=",DNS:${nf}.${domain}" ;; esac
    fi
    openssl req -new -key "${nf_dir}/key.pem" \
        -subj "/O=${domain}/CN=${nf}" \
        -out "${nf_dir}/csr.pem"

    openssl x509 -req -in "${nf_dir}/csr.pem" \
        -CA "${CERTS_DIR}/ca/ca.crt" -CAkey "${CERTS_DIR}/ca/ca.key" -CAcreateserial \
        -days 365 -sha256 \
        -extfile <(cat <<EOF
basicConstraints=CA:false
keyUsage=critical,digitalSignature
extendedKeyUsage=serverAuth,clientAuth
subjectAltName=critical,DNS:${nf},DNS:localhost,IP:127.0.0.1${name}$(extra_sans "${nf}")
subjectKeyIdentifier=hash
authorityKeyIdentifier=keyid
crlDistributionPoints=URI:${LAB_CRL_URI}
${type_extension}
EOF
) \
        -out "${nf_dir}/cert.pem"

    rm -f "${nf_dir}/csr.pem"
    echo "  generated ${nf_dir}/{key,cert}.pem (serverAuth+clientAuth, SAN=127.0.0.1/localhost/${nf}$(extra_sans "${nf}"))"
done

echo "== NRF OAuth2 JWT signing key (ES256) =="
# Deliberately a SEPARATE keypair from any NF's mTLS transport cert above -- reusing a transport
# key for JOSE signing mixes usages that real PKI practice (and TS 33.501) keeps apart. This is
# NRF's own signing key; every NF's copy of nrf-jwt/public.pem is what they use to verify tokens
# NRF issues (see sbi_core::jwt::Verifier). See docs/DECISIONS.md ADR-0012.
JWT_KEY_DIR="${CERTS_DIR}/nrf-jwt"
mkdir -p "${JWT_KEY_DIR}"
if ! there "${JWT_KEY_DIR}/private.pem"; then
    openssl ecparam -name prime256v1 -genkey -noout -out "${JWT_KEY_DIR}/private.pem"
    openssl ec -in "${JWT_KEY_DIR}/private.pem" -pubout -out "${JWT_KEY_DIR}/public.pem" 2>/dev/null
    echo "  generated ${JWT_KEY_DIR}/{private,public}.pem"
else
    echo "  ${JWT_KEY_DIR}/private.pem already exists, reusing"
fi

has_nf() { grep -qx "$1" <<< "$(printf '%s\n' "${NF_NAMES[@]}")"; }

# ADR-0514 (REVIEW-5ae0ef1 SEC-04, TS 33.117 4.2.3.2.3): the AAnF seals every KAKMA it stores with
# this AES-256 key-encryption key (64 hex digits). Only the AAnF reads it.
if has_nf aanf; then
    echo "== AAnF KAKMA key-encryption key =="
    if ! there "${CERTS_DIR}/aanf/kakma.kek"; then
        (umask 027 && openssl rand -hex 32 > "${CERTS_DIR}/aanf/kakma.kek")
        echo "  generated ${CERTS_DIR}/aanf/kakma.kek"
    else
        echo "  ${CERTS_DIR}/aanf/kakma.kek already exists, reusing"
    fi
fi

# ADR-1092, TS 33.117 4.2.3.2.3: the SEAL server encrypts the keys of applications with this one.
if has_nf seal; then
    echo "== SEAL key-encryption key =="
    if ! there "${CERTS_DIR}/seal/keys.kek"; then
        (umask 027 && openssl rand -hex 32 > "${CERTS_DIR}/seal/keys.kek")
        echo "  generated ${CERTS_DIR}/seal/keys.kek"
    else
        echo "  ${CERTS_DIR}/seal/keys.kek already exists, reusing"
    fi
fi

# ADR-1017, TS 33.501 annex C: the home network's keys for the SUCI, 1 for profile A (X25519) and 2
# for profile B (P-256), as hex digits. The UDM reads the .key; the .pub goes on the SIM of a phone.
if has_nf udm; then
    echo "== UDM home network keys for the SUCI =="
    if ! there "${CERTS_DIR}/udm/suci-1.key"; then
        tmp_key="$(mktemp)"
        openssl genpkey -algorithm X25519 -outform DER -out "${tmp_key}" 2>/dev/null
        (umask 027 && tail -c 32 "${tmp_key}" | od -An -v -tx1 | tr -d ' \n' > "${CERTS_DIR}/udm/suci-1.key")
        openssl pkey -inform DER -in "${tmp_key}" -pubout -outform DER | tail -c 32 |
            od -An -v -tx1 | tr -d ' \n' > "${CERTS_DIR}/udm/suci-1.pub"
        openssl ecparam -name prime256v1 -genkey -noout -outform DER -out "${tmp_key}" 2>/dev/null
        # ECPrivateKey (RFC 5915): 30 77 02 01 01 04 20, then the 32 octets of the key.
        (umask 027 && head -c 39 "${tmp_key}" | tail -c 32 | od -An -v -tx1 | tr -d ' \n' > "${CERTS_DIR}/udm/suci-2.key")
        openssl ec -inform DER -in "${tmp_key}" -pubout -conv_form compressed -outform DER 2>/dev/null |
            tail -c 33 | od -An -v -tx1 | tr -d ' \n' > "${CERTS_DIR}/udm/suci-2.pub"
        rm -f "${tmp_key}"
        echo "  generated ${CERTS_DIR}/udm/suci-{1,2}.{key,pub}"
    else
        echo "  ${CERTS_DIR}/udm/suci-1.key already exists, reusing"
    fi
    # ADR-1063: hides the SUPI in the identifiers that application functions get.
    if ! there "${CERTS_DIR}/udm/af-identifiers.key"; then
        (umask 027 && openssl rand -hex 64 | tr -d '\n' > "${CERTS_DIR}/udm/af-identifiers.key")
        echo "  generated ${CERTS_DIR}/udm/af-identifiers.key"
    fi
fi

# ADR-1018: the UDR encrypts K and OPc of the SIMs with this key and the UDM opens them, so both have
# the same file: "<id> <64 hex digits>", a new key on top.
for nf in udr udm; do
    if has_nf "${nf}"; then
        echo "== ${nf} key for the SIM keys at rest =="
        other="$([ "${nf}" = udr ] && echo udm || echo udr)"
        if there "${CERTS_DIR}/${nf}/sim-keys"; then
            echo "  ${CERTS_DIR}/${nf}/sim-keys already exists, reusing"
        elif [ -f "${CERTS_DIR}/${other}/sim-keys" ]; then
            (umask 027 && cat "${CERTS_DIR}/${other}/sim-keys" > "${CERTS_DIR}/${nf}/sim-keys")
            echo "  copied ${CERTS_DIR}/${other}/sim-keys"
        else
            (umask 027 && echo "1 $(openssl rand -hex 32)" > "${CERTS_DIR}/${nf}/sim-keys")
            echo "  generated ${CERTS_DIR}/${nf}/sim-keys"
        fi
    fi
done

# ADR-1022: the settings of the nodes have passwords in them, so node-config seals them at rest.
# "<id> <64 hex digits>", a new key on top.
if has_nf node-config && ! there "${CERTS_DIR}/node-config/settings-keys"; then
    (umask 027 && echo "1 $(openssl rand -hex 32)" > "${CERTS_DIR}/node-config/settings-keys")
    echo "  generated ${CERTS_DIR}/node-config/settings-keys"
fi

# ADR-1026: with this key the SEPPs of a PLMN hide its addresses from partners.
for nf in sepp sepp-b; do
    if has_nf "${nf}" && ! there "${CERTS_DIR}/${nf}/topology.key"; then
        (umask 027 && openssl rand -hex 64 > "${CERTS_DIR}/${nf}/topology.key")
        echo "  generated ${CERTS_DIR}/${nf}/topology.key"
    fi
done

# ADR-1025: OpenBao opens its storage with this key.
if has_nf openbao && [ ! -f "${CERTS_DIR}/openbao/seal.key" ]; then
    (umask 027 && openssl rand -hex 32 | tr -d '\n' > "${CERTS_DIR}/openbao/seal.key")
    echo "  generated ${CERTS_DIR}/openbao/seal.key"
fi

# ADR-1023: the PostgreSQL driver of Keycloak (Java) reads its key as PKCS#8 only.
if has_nf keycloak; then
    (umask 027 && openssl pkcs8 -topk8 -nocrypt -outform DER -in "${CERTS_DIR}/keycloak/key.pem" \
        -out "${CERTS_DIR}/keycloak/key.pk8")
    chmod 640 "${CERTS_DIR}/keycloak/key.pk8" # openssl makes it 0600 whatever the umask says
fi

# ADR-1023: PostgreSQL needs the authority of its clients' certificates, but must not see that one's key.
if has_nf postgres-chf; then
    cp "${CERTS_DIR}/ca/ca.crt" "${CERTS_DIR}/postgres-chf/ca.crt"
fi

# ADR-1022: the etcd cluster has a certificate authority of its own, so that nothing but its members,
# node-config and Patroni (ADR-1023) can connect. The authority's key is not kept, so all certificates
# are made in one run.
if has_nf node-config && [ ! -f "${CERTS_DIR}/postgres-chf/etcd/cert.pem" ]; then
    etcd_dir="${CERTS_DIR}/node-config/etcd"
    patroni_dir="${CERTS_DIR}/postgres-chf/etcd"
    mkdir -p "${etcd_dir}" "${patroni_dir}"
    etcd_leaf() { # directory, common name, subjectAltName
        openssl ecparam -name prime256v1 -genkey -noout -out "$1/key.pem"
        openssl req -new -key "$1/key.pem" -subj "/O=5gc-r19 Lab/CN=$2" |
            openssl x509 -req -CA "${etcd_dir}/ca.crt" -CAkey "${etcd_dir}/ca.key" -CAcreateserial \
                -sha256 -days 365 -out "$1/cert.pem" -extfile <(
                    echo "basicConstraints=CA:FALSE"
                    echo "keyUsage=critical,digitalSignature"
                    echo "extendedKeyUsage=serverAuth,clientAuth"
                    echo "subjectAltName=$3"
                ) 2> /dev/null
    }
    (
        umask 027
        openssl ecparam -name prime256v1 -genkey -noout -out "${etcd_dir}/ca.key"
        openssl req -x509 -new -key "${etcd_dir}/ca.key" -sha256 -days 365 \
            -subj "/O=5gc-r19 Lab/CN=5gc-r19 Lab node-config etcd CA" \
            -addext "basicConstraints=critical,CA:TRUE,pathlen:0" \
            -addext "keyUsage=critical,keyCertSign,cRLSign" -out "${etcd_dir}/ca.crt"
        etcd_leaf "${etcd_dir}" node-config-etcd \
            "DNS:etcd-1,DNS:etcd-2,DNS:etcd-3,DNS:localhost,IP:127.0.0.1"
        etcd_leaf "${patroni_dir}" patroni "DNS:patroni"
        cp "${etcd_dir}/ca.crt" "${patroni_dir}/ca.crt"
        rm -f "${etcd_dir}/ca.key" "${etcd_dir}/ca.srl"
    )
    echo "  generated ${etcd_dir} and ${patroni_dir}: ca.crt, cert.pem, key.pem"
fi

# ADR-0905: the AMFs of a set encrypt the UE contexts they keep at the UDSF with this key.
if has_nf amf; then
    echo "== AMF context backup key-encryption key =="
    if ! there "${CERTS_DIR}/amf/context-backup.kek"; then
        (umask 027 && openssl rand -hex 32 > "${CERTS_DIR}/amf/context-backup.kek")
        echo "  generated ${CERTS_DIR}/amf/context-backup.kek"
    else
        echo "  ${CERTS_DIR}/amf/context-backup.kek already exists, reusing"
    fi
fi

# ADR-0928: the 5G DDNMF seals its discovery entries with this key and makes the codes from it.
if has_nf ddnmf; then
    echo "== 5G DDNMF key =="
    if ! there "${CERTS_DIR}/ddnmf/entries.kek"; then
        (umask 027 && openssl rand -hex 32 > "${CERTS_DIR}/ddnmf/entries.kek")
        echo "  generated ${CERTS_DIR}/ddnmf/entries.kek"
    else
        echo "  ${CERTS_DIR}/ddnmf/entries.kek already exists, reusing"
    fi
fi

# ADR-0794: the CAPIF core function. Its own CA (TS 33.122 6.1 steps 4-5: the CCF issues each API
# invoker's and each API provider domain function's client certificate), kept apart from the lab
# root so that a CCF-issued certificate is never an SBI NF certificate; the bundle its mutual-TLS
# listener verifies clients against (the lab root and the CCF CA); the key that seals each stored
# regSec; and a lab credential issuer, the ES256 key pair whose tokens the CCF accepts as an
# onboarding credential and as regSec (tools/capif/mint_credential.py mints one).
if has_nf capif; then
    echo "== CAPIF CCF CA, trust bundle, regSec key, lab credential issuer =="
    CCF_CA_DIR="${CERTS_DIR}/capif-ca"
    mkdir -p "${CCF_CA_DIR}" "${CERTS_DIR}/capif-issuer"
    if [ ! -f "${CCF_CA_DIR}/ca.key" ]; then
        (umask 077 && openssl ecparam -name prime256v1 -genkey -noout -out "${CCF_CA_DIR}/ca.key")
        openssl req -x509 -new -key "${CCF_CA_DIR}/ca.key" \
            -days 365 -sha256 \
            -subj "/O=5gc-r19 Lab/CN=5gc-r19 Lab CAPIF CCF CA" \
            -addext "basicConstraints=critical,CA:true,pathlen:0" \
            -addext "keyUsage=critical,keyCertSign,cRLSign" \
            -out "${CCF_CA_DIR}/ca.crt"
        echo "  generated ${CCF_CA_DIR}/ca.{key,crt}"
    else
        echo "  ${CCF_CA_DIR}/ca.key already exists, reusing"
    fi
    cat "${CERTS_DIR}/ca/ca.crt" "${CCF_CA_DIR}/ca.crt" > "${CERTS_DIR}/capif/trust-bundle.pem"
    if ! there "${CERTS_DIR}/capif/regsec.kek"; then
        (umask 027 && openssl rand -hex 32 > "${CERTS_DIR}/capif/regsec.kek")
        echo "  generated ${CERTS_DIR}/capif/regsec.kek"
    fi
    if [ ! -f "${CERTS_DIR}/capif-issuer/private.pem" ]; then
        (umask 077 && openssl ecparam -name prime256v1 -genkey -noout \
            -out "${CERTS_DIR}/capif-issuer/private.pem")
        openssl ec -in "${CERTS_DIR}/capif-issuer/private.pem" -pubout \
            -out "${CERTS_DIR}/capif-issuer/public.pem" 2>/dev/null
        echo "  generated ${CERTS_DIR}/capif-issuer/{private,public}.pem"
    fi
    # ADR-0993: the key the CCF signs the access tokens of the API invokers with, and its public
    # part, by which an API exposing function (the NEF) checks them.
    if ! there "${CERTS_DIR}/capif-token/private.pem"; then
        mkdir -p "${CERTS_DIR}/capif-token"
        (umask 077 && openssl ecparam -name prime256v1 -genkey -noout \
            -out "${CERTS_DIR}/capif-token/private.pem")
        openssl ec -in "${CERTS_DIR}/capif-token/private.pem" -pubout \
            -out "${CERTS_DIR}/capif-token/public.pem" 2>/dev/null
        echo "  generated ${CERTS_DIR}/capif-token/{private,public}.pem"
    fi
    # ADR-0994: what the NFs with northbound APIs (NEF, UAE, VAE, EES) need as API provider
    # domains: the CCF CA and the bundle to verify API invokers by, the key to verify their tokens
    # by, and a registration credential ("regSec") of the lab issuer, valid for as long as the
    # certificates. Each NF keeps its own keys below in capif-provider/<nf>.
    PROVIDER_DIR="${CERTS_DIR}/capif-provider"
    mkdir -p "${PROVIDER_DIR}"
    cp "${CCF_CA_DIR}/ca.crt" "${PROVIDER_DIR}/ccf-ca.crt"
    cp "${CERTS_DIR}/capif/trust-bundle.pem" "${PROVIDER_DIR}/trust-bundle.pem"
    cp "${CERTS_DIR}/capif-token/public.pem" "${PROVIDER_DIR}/token-public.pem"
    b64url() { openssl base64 -A | tr '+/' '-_' | tr -d '='; }
    capif_credential() {
        local now claims signed sig
        now="$(date +%s)"
        claims="{\"iss\":\"capif-lab-credential-issuer\",\"aud\":\"capif-ccf-lab\",\"sub\":\"api-provider\",\"iat\":${now},\"exp\":$((now + 365 * 86400))}"
        signed="$(printf '{"alg":"ES256","typ":"JWT"}' | b64url).$(printf '%s' "${claims}" | b64url)"
        # The two integers of the DER signature, each as 32 octets (RFC 7518 3.4).
        sig="$(printf '%s' "${signed}" | openssl dgst -sha256 -sign "${CERTS_DIR}/capif-issuer/private.pem" |
            openssl asn1parse -inform DER | sed -n 's/.*INTEGER *://p' |
            while read -r n; do printf '%64s' "${n}" | tr ' ' '0'; done |
            { while read -rn2 b; do [ -n "${b}" ] && printf "\\x${b}"; done; } | b64url)"
        printf '%s.%s\n' "${signed}" "${sig}"
    }
    (umask 077 && capif_credential > "${PROVIDER_DIR}/credential.jwt")
    echo "  wrote ${PROVIDER_DIR}"
fi

# ADR-0514: one Valkey ACL user per NF that uses the lab's single-node Valkey, each with its own
# random password (certs/<nf>/valkey.password, read via the NF's redis_password_file). The ACL
# file holds only SHA-256 hashes, so it is world-readable for the Valkey image's non-root user.
# The default (unauthenticated) user is off, so an NF without its credentials fails at its startup
# PING (nf_config::connect_redis_or_die), not at its first command. The AAnF's and the CCF's
# users are confined to their own keys; every other user is kept to logical database 0 (no
# SELECT, MOVE, COPY, SWAPDB) while the AAnF's contexts are in database 1 and the CCF's resources
# in database 2 (ADR-0794), so no other NF can read them.
VALKEY_NFS=(amf ausf chf nwdaf dccf adrf li-mdf li-mdf3 mfaf aanf capif smf nrf ucmf cbcf ees ecs adaes seal mbsmf mbstf mbsf msgin5g msggw mmtel nef uae vae ddnmf nssms nsms aiotf udm pcf bsf nsacf smsf lmf gmlc nssf scp upf)
# users.acl is rewritten whole, so it lists every Valkey NF named in this run AND every one that
# already has a password from an earlier run: `gen-lab-pki.sh aanf` must not drop the AMF's user.
valkey_users=()
for nf in "${VALKEY_NFS[@]}"; do
    if has_nf "${nf}" || there "${CERTS_DIR}/${nf}/valkey.password"; then
        valkey_users+=("${nf}")
    fi
done
if [ ${#valkey_users[@]} -gt 0 ]; then
    echo "== Valkey ACL users =="
    mkdir -p "${CERTS_DIR}/valkey"
    acl="user default off resetchannels -@all"
    watcher_acl="${acl}"
    for nf in "${valkey_users[@]}"; do
        pw_file="${CERTS_DIR}/${nf}/valkey.password"
        if ! there "${pw_file}"; then
            (umask 027 && openssl rand -hex 32 > "${pw_file}")
        fi
        # The hash stays here when the password moves to OpenBao.
        if [ ! -L "${pw_file}" ]; then
            tr -d '\n' < "${pw_file}" | openssl dgst -sha256 -r | cut -d' ' -f1 > "${CERTS_DIR}/${nf}/valkey.sha256"
        fi
        hash="$(cat "${CERTS_DIR}/${nf}/valkey.sha256")"
        # ADR-1023: each NF reaches only its own keys, "<nf>:...", those that keep a state under a
        # name of their own (ADR-0873) "<name>:...", which begins with the NF's. The AAnF's and the
        # CCF's are in a logical database of their own (ADR-0794), so these two may SELECT.
        case "${nf}" in
            aanf | capif) rules="resetkeys ~${nf}:* resetchannels +@all -@admin -@dangerous +info" ;;
            *) rules="resetkeys ~${nf}* resetchannels +@all -@admin -@dangerous +info -select -move -copy" ;;
        esac
        acl+=$'\n'"user ${nf} on #${hash} ${rules}"
        # The watchers know the NF too, and tell it which server is the primary.
        watcher_acl+=$'\n'"user ${nf} on #${hash} resetkeys resetchannels -@all +auth +hello +ping +role +info +client|setname +client|setinfo +sentinel|get-master-addr-by-name +sentinel|get-primary-addr-by-name"
    done
    # ADR-1023: the replica copies the primary, and the watchers look after both.
    for own in replica watcher; do
        if [ ! -f "${CERTS_DIR}/valkey/${own}.password" ]; then
            (umask 077 && openssl rand -hex 32 > "${CERTS_DIR}/valkey/${own}.password")
        fi
    done
    hash="$(tr -d '\n' < "${CERTS_DIR}/valkey/replica.password" | openssl dgst -sha256 -r | cut -d' ' -f1)"
    acl+=$'\n'"user replica on #${hash} resetkeys resetchannels -@all +ping +replconf +psync"
    hash="$(tr -d '\n' < "${CERTS_DIR}/valkey/watcher.password" | openssl dgst -sha256 -r | cut -d' ' -f1)"
    acl+=$'\n'"user watcher on #${hash} resetkeys allchannels -@all +multi +exec +slaveof +replicaof +ping +subscribe +publish +info +role +failover +config|rewrite +client|setname +client|kill +client|setinfo +script|kill"
    watcher_acl+=$'\n'"user watcher on #${hash} ~* &* +@all"
    printf '%s\n' "${watcher_acl}" > "${CERTS_DIR}/valkey/watcher.acl"
    chmod 644 "${CERTS_DIR}/valkey/watcher.acl"
    printf '%s\n' "${acl}" > "${CERTS_DIR}/valkey/users.acl"
    chmod 644 "${CERTS_DIR}/valkey/users.acl"
    echo "  wrote ${CERTS_DIR}/valkey/users.acl (${valkey_users[*]})"
fi

echo "== Done. CA: ${CERTS_DIR}/ca/ca.crt =="
