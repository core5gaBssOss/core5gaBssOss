#!/usr/bin/env bash
# ADR-0746: run a CI command in its own network namespace, so several CI jobs can share one machine.
#
# The integration tests spawn NFs on fixed 127.0.0.x ports (config/*.json), so two jobs on one
# host collided and every runner machine could take one job at a time. This script runs the
# command in a throwaway container attached to the job's own Docker network (the one GitHub creates
# for the job's service containers):
#   - the container's loopback is private, so the NFs' fixed ports no longer collide;
#   - the host's userland is bind-mounted read-only (/usr, the dynamic-linker cache, certificates,
#     users), so the command runs the same binaries and libraries as the host. Only the network,
#     /tmp and the process tree are the container's own;
#   - $HOME and the workspace are mounted read-write at the same paths (build tree, caches, venvs);
#   - each FORWARD (LOCAL_PORT=SERVICE:PORT) relays 127.0.0.1:LOCAL_PORT to a service alias on the
#     job network (scripts/ci/loopback_forward.py), so the tests keep their localhost:15434-style
#     URLs and the services need no host ports;
#   - seccomp is unconfined because `setarch -R` (personality ADDR_NO_RANDOMIZE, the TSan step)
#     is outside Docker's default profile;
#   - when the command ends, the container ends, and so does every NF process it left behind. A
#     cancelled job (the runner signals this script) removes the container the same way.
#
# Usage: run-in-job-network.sh <service-container-id> [LOCAL_PORT=SERVICE:PORT ...] -- command...
# The job network is read from the given service container.
set -euo pipefail

service_id=${1:?usage: run-in-job-network.sh <service-container-id> [FORWARD ...] -- command...}
shift
forwards=()
while [ $# -gt 0 ] && [ "$1" != "--" ]; do
    forwards+=("$1")
    shift
done
[ "${1:-}" = "--" ] || { echo "run-in-job-network.sh: missing -- before the command" >&2; exit 2; }
shift
[ $# -gt 0 ] || { echo "run-in-job-network.sh: no command" >&2; exit 2; }

network=$(docker inspect -f '{{range $name, $_ := .NetworkSettings.Networks}}{{$name}} {{end}}' "$service_id" | awk '{print $1}')
[ -n "$network" ] || { echo "run-in-job-network.sh: no network on container $service_id" >&2; exit 2; }

image=${CI_ISOLATION_IMAGE:-ubuntu:24.04}
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)

# Pass the whole environment by name (docker reads each value from this process's environment).
env_args=()
while IFS= read -r -d '' entry; do
    name=${entry%%=*}
    case "$name" in
        HOSTNAME | PWD | OLDPWD | SHLVL | _ | "") continue ;;
    esac
    [[ "$name" =~ ^[A-Za-z_][A-Za-z0-9_]*$ ]] && env_args+=(-e "$name")
done < <(env -0)

mounts=(-v /usr:/usr:ro -v /etc/ld.so.cache:/etc/ld.so.cache:ro -v /etc/ssl:/etc/ssl:ro
        -v /etc/passwd:/etc/passwd:ro -v /etc/group:/etc/group:ro
        -v "$HOME:$HOME" -v "$here:$here:ro")
for optional in /etc/alternatives /opt; do
    [ -e "$optional" ] && mounts+=(-v "$optional:$optional:ro")
done
case "$PWD/" in
    "$HOME"/*) ;;
    *) mounts+=(-v "$PWD:$PWD") ;;
esac
if [ -n "${GITHUB_WORKSPACE:-}" ]; then
    case "$GITHUB_WORKSPACE/" in
        "$HOME"/* | "$PWD"/*) ;;
        *) mounts+=(-v "$GITHUB_WORKSPACE:$GITHUB_WORKSPACE") ;;
    esac
fi

# Inside: start the forwarders, wait for READY, then run the command; its exit status is the
# container's. bash stays PID 1 (no --init: Docker's init is bind-mounted under /usr, which is the
# host's here), so it reaps whatever the command orphans.
inner='set -e
fw=()
while [ "$1" != "--" ]; do fw+=("$1"); shift; done
shift
if [ "${#fw[@]}" -gt 0 ]; then
    exec 3< <(python3 -u "$CI_FORWARDER" "${fw[@]}")
    read -r -t 30 ready <&3 || { echo "loopback forwarders did not start" >&2; exit 2; }
    [ "$ready" = READY ] || { echo "loopback forwarders: $ready" >&2; exit 2; }
fi
status=0
"$@" || status=$?
exit "$status"'

name="ci-isolated-${GITHUB_JOB:-local}-${GITHUB_RUN_ID:-0}-$$"
cleanup() { docker rm -f "$name" >/dev/null 2>&1 || true; }
trap 'cleanup; exit 130' INT TERM

docker run --rm --name "$name" \
    --network "$network" \
    --user "$(id -u):$(id -g)" \
    --security-opt seccomp=unconfined \
    --shm-size 512m \
    "${mounts[@]}" \
    "${env_args[@]}" \
    -e "CI_FORWARDER=$here/loopback_forward.py" \
    -w "$PWD" \
    "$image" \
    /bin/bash -c "$inner" bash "${forwards[@]}" -- "$@" &
status=0
wait $! || status=$?
exit "$status"
