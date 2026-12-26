#!/usr/bin/env bash
# The second machine of scripts/test/two-machines.sh: a UPF and a data network. It runs until it is
# stopped (Ctrl-C) and then removes everything. No program on the host gets a capability.
#
#   scripts/test/second-machine-upf.sh open5gs <address of this machine> <output dir>
#   scripts/test/second-machine-upf.sh ours    <address of this machine> <output dir> <build directory>
#
# `open5gs` is the UPF of Open5GS from a published image, an independent PFCP peer (gap NET-02).
# `ours` needs the lab certificates of its source tree: scripts/gen-lab-pki.sh upf, once. They are not
# those of the first machine; N4 and N3 use none.
# The first machine needs UDP to ports 8805 and 2152 here, and this one the same ports there.
set -euo pipefail
kind="$1" here="$2" out="$3"
case "$kind" in open5gs) ;; ours) build="$(cd "$4" && pwd)" ;; *) echo "open5gs or ours, not $kind"; exit 2 ;; esac
mkdir -p "$out"; out="$(cd "$out" && pwd)"
[ -z "$(ls -A "$out")" ] || { echo "$out is not empty" >&2; exit 1; }
src="$(cd "$(dirname "${BASH_SOURCE[0]}")/../.." && pwd)"
id="upf2m-$$" upf=10.233.77.2 dn=10.233.77.3 # two-machines.sh knows the second address
tools=5gc-idle-phone-test:26.04              # made by scripts/test/phone-in-containers.sh
open5gs="gradiant/open5gs@sha256:d40e37c2f7d74eebf7f124031c47fe9163e82a829fba75126942cd184b118e4d" # 2.7.7
trap 'trap "" INT TERM; docker rm -f "$id-upf" "$id-dn" >/dev/null 2>&1; docker network rm "$id" >/dev/null 2>&1' EXIT
trap 'exit 0' INT TERM
docker image inspect "$tools" >/dev/null 2>&1 || sed -n "/<<'EOD'/,/^EOD/p" "$src/scripts/test/phone-in-containers.sh" |
    sed '1d;$d' | docker build -q -t "$tools" - >/dev/null

docker network create --subnet 10.233.77.0/24 "$id" >/dev/null
publish=(-p "$here:8805:8805/udp" -p "$here:2152:2152/udp")
if [ "$kind" = open5gs ]; then
    cat > "$out/upf.yaml" <<YAML
logger: {level: info}
upf:
  pfcp: {server: [{address: $upf, advertise: $here}]}
  gtpu: {server: [{address: $upf, advertise: $here}]}
  session: # without a DNN: the SMF sends no Network Instance
    - {subnet: 10.45.0.0/16, gateway: 10.45.255.254}
    - {subnet: 10.46.0.0/16, gateway: 10.46.255.254}
YAML
    docker run -d --init --name "$id-upf" --network "$id" --ip "$upf" "${publish[@]}" -u 0 \
        --cap-add NET_ADMIN --device /dev/net/tun -v "$out:/out" --entrypoint sh "$open5gs" -c '
        ip tuntap add name ogstun mode tun && ip addr add 10.45.255.254/16 dev ogstun &&
        ip addr add 10.46.255.254/16 dev ogstun && ip link set ogstun up &&
        exec /opt/open5gs/bin/open5gs-upfd -c /out/upf.yaml > /out/upf.log 2>&1' >/dev/null
    ready='PFCP server \(\) \[|pfcp_server\(\) \['
else
    home="$(sed -n 's/^CMAKE_HOME_DIRECTORY:INTERNAL=//p' "$build/CMakeCache.txt")" # paths compiled in
    for file in nrf-jwt/public.pem upf/cert.pem; do
        [ -r "$home/certs/$file" ] || { echo "no $home/certs/$file: run $home/scripts/gen-lab-pki.sh upf"; exit 1; }
    done
    sed -e "s/\"advertised_ipv4\": *\"auto\"/\"advertised_ipv4\": \"$here\"/" \
        -e "s/\"n3_bind_address\": *\"\"/\"n3_bind_address\": \"$upf\"/" "$home/config/upf.json" > "$out/upf.json"
    docker run -d --init --name "$id-upf" --network "$id" --ip "$upf" "${publish[@]}" \
        --cap-add NET_ADMIN --cap-add SYS_ADMIN --cap-add DAC_OVERRIDE --cap-add BPF --cap-add PERFMON \
        --device /dev/net/tun -v "$home:$home:ro" -v "$build/nfs:$build/nfs:ro" \
        -v "$build/libs:$build/libs:ro" -v "$out:/out" -e UPF_CONFIG_FILE=/out/upf.json "$tools" \
        sh -c "exec '$build/nfs/upf/upf' > /out/upf.log 2>&1" >/dev/null
    ready='upf: SBI server listening' # the last step of its start
fi
cat > "$out/dn.py" <<'PY'
# Pings whoever asks: traffic that starts at the data network. The image has only a minimal Python.
import socket, subprocess
server = socket.create_server(("", 8000))
while True:
    phone, address = server.accept()
    phone.recv(4096)
    ping = ["ping", "-q", "-c", "50", "-i", "0.02", "-s", "1000", "-W", "2", address[0]]
    phone.sendall(b"HTTP/1.0 200 OK\r\n\r\n" + subprocess.run(ping, capture_output=True).stdout)
    phone.close()
PY
docker run -d --init --name "$id-dn" --network "$id" --ip "$dn" --cap-add NET_ADMIN -v "$out:/out:ro" "$tools" \
    sh -c "ip route add 10.45.0.0/16 via $upf && iperf3 -s -D && exec python3 /out/dn.py" >/dev/null
for _ in $(seq 100); do grep -qE "$ready" "$out/upf.log" 2>/dev/null && break; sleep 0.2; done
grep -qE "$ready" "$out/upf.log" || { echo "FAIL: the UPF did not start"; tail -n 20 "$out/upf.log"; exit 1; }
sleep 1
[ "$(docker inspect -f '{{.State.Running}}' "$id-upf")" = true ] || { echo "FAIL: the UPF ended"; tail -n 20 "$out/upf.log"; exit 1; }
[ "$(docker inspect -f '{{.State.Running}}' "$id-dn")" = true ] || { echo "FAIL: no data network"; docker logs "$id-dn"; exit 1; }
echo "ready: UPF ($kind) at $here, data network $dn. Now on the first machine:"
echo "  scripts/test/two-machines.sh <build directory> <UERANSIM build directory> <its address> $here [output dir]"
while [ "$(docker inspect -f '{{.State.Running}}' "$id-upf" 2>/dev/null)" = true ]; do sleep 2 & wait $!; done
echo "FAIL: the UPF ended"; tail -n 20 "$out/upf.log"; exit 1
