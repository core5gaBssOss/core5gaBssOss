#!/usr/bin/env bash
# ADR-1030: installs the core in the Kubernetes cluster that kubectl is set to, or brings an
# installation to this release: the settings store with its etcd, the databases, then the nodes.
# Run it again at any time; what is as it should be stays as it is.
#
#   scripts/helm/install.sh                       all charts of CORE below
#   scripts/helm/install.sh smsf smsc             these as well
#   NAMESPACE=5gc-test VALUES=my-values.yaml scripts/helm/install.sh
#   CHARTS="nrf udr" scripts/helm/install.sh      these nodes only
#
# VALUES: a file for all charts, for example {image: {tag: v0.6.0}}. VALUES_DIR: <chart>.yaml for one
# chart. LAB CERTIFICATES: made here by scripts/helm/lab-pki-secrets.sh; SECRETS=own leaves them out,
# for a cluster that brings its own (the same names and keys).
set -euo pipefail
cd "$(dirname "${BASH_SOURCE[0]}")/../.."

NAMESPACE="${NAMESPACE:-5gc}"
CORE="nrf udr udm ausf nssf bsf pcf nef scp eir nsacf upf smf amf"
read -ra nodes <<< "${CHARTS-$CORE} $*"

helm_install() { # chart, then arguments for helm
    local chart="$1" values=()
    shift
    [ -z "${VALUES:-}" ] || values+=(-f "$VALUES")
    [ ! -f "${VALUES_DIR:-/none}/$chart.yaml" ] || values+=(-f "$VALUES_DIR/$chart.yaml")
    helm upgrade --install "$chart" "deploy/helm/$chart" -n "$NAMESPACE" "${values[@]}" "$@" > /dev/null
    echo "$chart"
}

kubectl create namespace "$NAMESPACE" --dry-run=client -o yaml | kubectl apply -f - > /dev/null
if [ "${SECRETS:-lab}" = lab ]; then
    # Not `apply`: it would keep a copy of each secret in an annotation.
    # ADR-1055: each certificate has the name of its Service too.
    LAB_CLUSTER_DOMAIN="${LAB_CLUSTER_DOMAIN:-$NAMESPACE.svc.cluster.local}" \
        scripts/helm/lab-pki-secrets.sh node-config "${nodes[@]}" | kubectl apply --server-side --force-conflicts -n "$NAMESPACE" -f - > /dev/null
fi

helm_install node-config --wait --timeout 5m
helm_install databases
# Databases that only some nodes need (ADR-1031).
also=()
for node in "${nodes[@]}"; do
    case "$node" in
        chf | nwdaf | nwdaf-mtlf | adrf) also+=(doris) ;;
        mfaf | dccf) also+=(kafka) ;;
        udsf) also+=(valkey-cluster) ;;
        li-admf) also+=(postgres-li) ;;
    esac
done
# ADR-1085: one server of Doris became three. Kubernetes does not change the name behind a StatefulSet, so it is made again;
# the pod and its records stay, and the pod becomes the first of the three.
if [ "$(kubectl -n "$NAMESPACE" get statefulset doris -o 'jsonpath={.spec.serviceName}' 2> /dev/null)" = doris ]; then
    kubectl -n "$NAMESPACE" delete statefulset doris --cascade=orphan > /dev/null
fi
for store in $(printf '%s\n' "${also[@]}" | sort -u); do helm_install "$store" --wait --wait-for-jobs --timeout 20m; done
echo "waiting for the databases and their schemas"
kubectl -n "$NAMESPACE" rollout status --timeout=15m statefulset/postgres-chf statefulset/postgres-chf-2 \
    statefulset/valkey statefulset/valkey-2 > /dev/null
kubectl -n "$NAMESPACE" wait --for=condition=complete --timeout=15m \
    "job/db-migrate-$(helm -n "$NAMESPACE" status databases -o json | python3 -c 'import json, sys; print(json.load(sys.stdin)["version"])')" > /dev/null

for node in "${nodes[@]}"; do helm_install "$node"; done
echo "waiting for the nodes"
failed=0
for node in "${nodes[@]}"; do
    kubectl -n "$NAMESPACE" rollout status --timeout=5m \
        "$(kubectl -n "$NAMESPACE" get deployment -l "app.kubernetes.io/instance=$node" -o name | head -1)" > /dev/null || { echo "$node is not ready" >&2; failed=1; }
done
[ "$failed" = 0 ] || { kubectl -n "$NAMESPACE" get pods; exit 1; }
echo "installed: ${#nodes[@]} nodes, all ready"
