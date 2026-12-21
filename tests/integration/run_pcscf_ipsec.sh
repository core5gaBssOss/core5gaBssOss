#!/usr/bin/env bash
# ADR-0831: the P-CSCF registration test with the kernel's IPsec, between two containers: the IMS
# core with the P-CSCF in one, the phone in the other. Not part of ctest: it needs Docker and
# CAP_NET_ADMIN inside the containers (nothing is changed on the host).
#
#   tests/integration/run_pcscf_ipsec.sh BUILD_DIR [gtest arguments]
#
# The programs were linked on this machine, so the containers see its /usr read-only.
set -euo pipefail
build=$(realpath "$1"); shift
source=$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$build/CMakeCache.txt")
name=pcscf-ipsec-$$
run=(docker run --rm --network "$name" --cap-add NET_ADMIN -v /usr:/usr:ro -v "$build:$build:ro"
     -v "$source:$source:ro" ubuntu:24.04)
cleanup() {
  docker rm -f "$name-core" >/dev/null 2>&1 || true
  docker network rm "$name" >/dev/null 2>&1 || true
}
trap cleanup EXIT
docker network create "$name" >/dev/null

"${run[@]:0:2}" -d --name "$name-core" "${run[@]:3}" bash -c "
  cd /tmp
  for nf in nrf hss scscf icscf; do $build/nfs/\$nf/\$nf & done
  PCSCF_GM_ADDRESS=\$(hostname -i) exec $build/nfs/pcscf/pcscf" >/dev/null
gm=$(docker inspect -f '{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}' "$name-core")
sleep 3

status=0
"${run[@]}" bash -c "
  export PCSCF_TEST_GM_ADDRESS=$gm PCSCF_TEST_UE_ADDRESS=\$(hostname -i)
  $build/tests/integration/pcscf_integration_tests $*
  status=\$?
  echo 'phone: packets IPsec refused or could not read:'
  grep -v '[[:space:]]0\$' /proc/net/xfrm_stat || echo none
  exit \$status" || status=$?
echo "P-CSCF: its log, and the associations left (ip -s xfrm state):"
docker logs "$name-core" 2>&1 | grep '\[pcscf\]' || true
docker exec "$name-core" ip -s xfrm state | grep -E '^src|lifetime current|bytes|sel ' || true
docker exec "$name-core" grep -v '[[:space:]]0$' /proc/net/xfrm_stat || true
exit $status
