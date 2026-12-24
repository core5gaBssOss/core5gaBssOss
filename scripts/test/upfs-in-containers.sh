#!/usr/bin/env bash
# Gap SLI-02 of ADR-0860 (ADR-0872) with UERANSIM's phone and gNB: one SMF, two UPFs on two hosts, two
# data networks on two slices. The second UPF stops answering and comes back, then the first starts again.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf
#   scripts/test/upfs-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
phone=0
change_configs() {
    python3 - "$out" <<'EOF'
import json, re, sys
out = sys.argv[1]
def edit(name, **changes):
    c = json.load(open(f"{out}/{name}")); c.update(changes); json.dump(c, open(f"{out}/{name}", "w"), indent=1)
    return c
one, two = {"sst": 1, "sd": "000001"}, {"sst": 2, "sd": "000001"}
edit("amf.json", supported_slices=[one, two])
edit("smf.json", upf_heartbeat_seconds=3, ue_ipv4_pools={"internet": "10.45.0.0/16", "factory": "10.47.0.0/16"})
upf = json.load(open(f"{out}/upf.json"))
upf["priority"], upf["n6"]["ue_pools"] = 10, ["10.45.0.0/16", "10.47.0.0/16"]
json.dump(upf, open(f"{out}/upf.json", "w"), indent=1)
s = open(f"{out}/ue.yaml").read()
def session(sst, dnn): return f"  - type: 'IPv4'\n    apn: '{dnn}'\n    slice:\n      sst: {sst}\n      sd: 1\n"
s = re.sub(r"(?m)^sessions:\n(?:[ #].*\n|\n)*", "sessions:\n" + session(1, "internet") + session(2, "factory") + "\n", s)
s = re.sub(r"(?m)^(configured-nssai:).*\n(?:[ #].*\n)*", "configured-nssai:\n  - sst: 1\n    sd: 1\n  - sst: 2\n    sd: 1\n", s)
open(f"{out}/ue.yaml", "w").write(s)
EOF
    sed -i 's/^slices:.*/&\n  - sst: 2\n    sd: 1/' "$out/gnb.yaml"
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
trap 'docker rm -f "$id-upf2" >/dev/null 2>&1 || true; cleanup' EXIT

docker run -d --init --name "$id-upf2" --network "$id" \
    --cap-add NET_ADMIN --cap-add SYS_ADMIN --cap-add DAC_OVERRIDE --cap-add BPF --cap-add PERFMON \
    --security-opt apparmor=unconfined --device /dev/net/tun \
    -v "$home:$home:ro" -v "$build/nfs:$build/nfs:ro" -v "$build/libs:$build/libs:ro" -v "$out:/out" \
    "$image" sleep infinity >/dev/null
upf2=$(ip_of upf2)
# Its programs reach the NRF at 127.0.0.1, the name in the lab's certificates.
docker exec -d "$id-upf2" python3 -c "
import socket, threading
def pump(a, b):
    try:
        while (d := a.recv(65536)): b.sendall(d)
    except OSError: pass
    finally: b.close()
s = socket.create_server(('127.0.0.1', 7777))
while True:
    a, _ = s.accept(); b = socket.create_connection(('$core', 7777))
    for x, y in ((a, b), (b, a)): threading.Thread(target=pump, args=(x, y), daemon=True).start()"
python3 - "$out" "$upf2" <<'EOF'
import json, sys
out, address = sys.argv[1:]
c = json.load(open(f"{out}/upf.json"))
c.update(advertised_ipv4=address, priority=1,
         served_slices=[{"sNssai": {"sst": 2, "sd": "000001"}, "dnns": ["factory"]}],
         served_tais=[{"plmnId": {"mcc": "999", "mnc": "70"}, "tac": "000001"}])
c["n6"]["ue_pools"] = ["10.47.0.0/16"]
json.dump(c, open(f"{out}/upf2.json", "w"), indent=1)
EOF
docker exec -d -e UPF_CONFIG_FILE=/out/upf2.json "$id-upf2" sh -c "exec '$build/nfs/upf/upf' > /out/upf2.log 2>&1"
wait_for 20 "$out/upf2.log" 'registered with NRF \(HTTP 20[01]\)'
wait_for 30 "$out/smf.log" "PFCP Sx Association established with UPF at $upf2 "
docker exec "$id-pg" psql -q -v ON_ERROR_STOP=1 -U udr -h 127.0.0.1 -p 5437 -c "UPDATE udr_provisioned_data
    SET am_data = jsonb_set(am_data, '{nssai,singleNssais}', '[{\"sst\": 2, \"sd\": \"000001\"}]')
    WHERE ue_id = 'imsi-999700000000001'"

docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1'
wait_sessions() { # how many the phone has set up since it started, seconds
    for _ in $(seq $(($2 * 5))); do
        [ "$(count "$out/ue.log" 'TUN interface\[.*is up')" -ge "$1" ] && return 0; sleep 0.2
    done
    fail "the phone has not set up $1 sessions after $2 s"
}
wait_sessions 2 30
route() { docker exec "$id-dn" ip route replace "$1" via "$2"; }
# The interface of the phone's newest address in this range, and three pings over it.
traffic() { # name, address range
    local device
    device=$(docker exec "$id-ran" ip -4 -o addr show | awk -v r="$2" 'index($4, r) == 1 {d = $2} END {print d}')
    [ -n "$device" ] || fail "$1: the phone has no address in $2"
    docker exec "$id-ran" ping -c 3 -W 2 -I "$device" "$dn" > "$out/ping-$1.txt" || fail "$1: no traffic"
    echo "$1: $device carries traffic"
}
sessions_at() { count "$out/$1.log" 'Sx Session established from'; }
route 10.45.0.0/16 "$core"; route 10.47.0.0/16 "$upf2"
traffic internet 10.45.
traffic factory 10.47.
echo "sessions set up: UPF 1 $(sessions_at upf), UPF 2 $(sessions_at upf2)"

lost=$(date +%s.%N)
docker pause "$id-upf2" >/dev/null
wait_sessions 3 50
echo "UPF 2 silent: the phone has its session again after $(python3 -c "import time; print(round(time.time() - $lost, 1))") s"
route 10.47.0.0/16 "$core"
traffic factory-after-loss 10.47.
traffic internet-after-loss 10.45.

docker unpause "$id-upf2" >/dev/null
wait_for 30 "$out/upf2.log" 'Association Setup accepted from .*, 1 earlier session\(s\) ended'
echo "UPF 2 answers again: it has ended the session it still had"

lost=$(date +%s.%N)
docker exec "$id-core" sh -c 'kill -9 $(pidof upf)'
start_nf upf
wait_sessions 5 50
echo "UPF 1 started again: both sessions are back after $(python3 -c "import time; print(round(time.time() - $lost, 1))") s"
route 10.47.0.0/16 "$upf2"
traffic internet-after-restart 10.45.
traffic factory-after-restart 10.47.
echo "PASS: each session on its UPF; a silent and a restarted UPF are handled"
