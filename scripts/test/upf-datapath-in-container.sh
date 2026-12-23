#!/usr/bin/env bash
# ADR-0863: runs upf_idle_datapath_tests in a container that has what the UPF's datapath needs, so
# no program on the host gets those capabilities. The capabilities are those of the `upf` service in
# deploy/docker/docker-compose.yml. The container has a network of its own.
#
#   cmake --build build --target upf_idle_datapath_tests
#   scripts/test/upf-datapath-in-container.sh [build directory] [gtest arguments]
set -euo pipefail
src="$(cd "$(dirname "$0")/../.." && pwd)"
build="$(cd "${1:-$src/build}" && pwd)"
shift || true
image=5gc-upf-datapath-test:26.04
# The binary is made on this machine: the image has to have its C library.
docker build -q -t "$image" - >/dev/null <<'EOF'
FROM ubuntu:26.04
RUN apt-get update && apt-get install -y --no-install-recommends \
    libbpf1 libelf1t64 libcap2 iproute2 libxml2-16 iptables && rm -rf /var/lib/apt/lists/*
EOF
# --init: spawn_guard.hpp takes a parent with PID 1 for a dead one.
exec docker run --rm --init --name "upf-datapath-test-$$" \
    --cap-add NET_ADMIN --cap-add SYS_ADMIN --cap-add DAC_OVERRIDE --cap-add BPF --cap-add PERFMON \
    --security-opt apparmor=unconfined --device /dev/net/tun \
    -v "$src/config:$src/config:ro" -v "$src/certs/upf:$src/certs/upf:ro" \
    -v "$src/certs/ca/ca.crt:$src/certs/ca/ca.crt:ro" \
    -v "$src/certs/nrf-jwt/public.pem:$src/certs/nrf-jwt/public.pem:ro" -v "$src/specs:$src/specs:ro" \
    -v "$build/nfs/upf:$build/nfs/upf:ro" -v "$build/libs:$build/libs:ro" \
    -v "$build/tests/integration/upf_idle_datapath_tests:/upf_idle_datapath_tests:ro" \
    "$image" /upf_idle_datapath_tests "$@"
