#!/usr/bin/env bash
# free5GC v4.3.0 from its own published images, each program in a container of its own.
#   free5gc-up.sh <folder made by free5gc-prepare.py> <number of phones> <output directory>
# WITH_UPF=0 leaves out the user plane, which needs the kernel module gtp5g.
set -euo pipefail
here=$(cd "$(dirname "${BASH_SOURCE[0]}")" && pwd)
lab=$(realpath "$1") phones=$2 out=$(realpath -m "$3") n=f5bench version=v4.3.0
mkdir -p "$out"
fail() { echo "FAIL: $*"; exit 1; }
[ "${WITH_UPF:-1}" = 0 ] || [ -d /sys/module/gtp5g ] || fail "the kernel module gtp5g is not loaded"
docker network create --subnet 10.100.200.0/24 $n >/dev/null
run() {
    local name=$1; shift
    docker run -d --name "$n-$name" --network $n --network-alias "$name.free5gc.org" --network-alias "$name" \
        -e GIN_MODE=release -v "$lab/config:/lab:ro" -v "$lab/cert:/free5gc/cert" "$@" >/dev/null
}
docker run -d --name $n-db --network $n --network-alias db mongo:4.4 mongod --port 27017 >/dev/null
for _ in $(seq 50); do docker exec $n-db mongo --quiet --eval 'db.runCommand({ping:1}).ok' >/dev/null 2>&1 && break; sleep 0.3; done
run nrf free5gc/nrf:$version ./nrf -c /lab/nrfcfg.yaml; sleep 2
run webui free5gc/webui:$version ./webui -c /lab/webuicfg.yaml
for nf in udr udm ausf nssf pcf chf amf; do run $nf free5gc/$nf:$version ./$nf -c /lab/${nf}cfg.yaml; done
if [ "${WITH_UPF:-1}" != 0 ]; then
    run upf --cap-add NET_ADMIN free5gc/upf:$version bash -c "cp /lab/upf-iptables.sh . && bash ./upf-iptables.sh; ./upf -c /lab/upfcfg.yaml"
    sleep 1
fi
run smf free5gc/smf:$version ./smf -c /lab/smfcfg.yaml -u /lab/uerouting.yaml

web=$(docker inspect -f '{{range .NetworkSettings.Networks}}{{.IPAddress}}{{end}}' $n-webui) token=""
for _ in $(seq 60); do # the console's published first password
    token=$(curl -s -X POST "http://$web:5000/api/login" -d '{"username":"admin","password":"free5gc"}' | sed -nE 's/.*"access_token":"([^"]+)".*/\1/p')
    [ -n "$token" ] && break; sleep 0.5
done
sleep 4
python3 - "$here/free5gc-subscriber.json" "$phones" "$out" "http://$web:5000" "$token" <<'PY'
import json, sys, urllib.request
body = json.load(open(sys.argv[1]))
for i in range(1, int(sys.argv[2]) + 1):
    supi = f"imsi-20893{i:010d}"
    body["ueId"] = supi
    body["AccessAndMobilitySubscriptionData"]["gpsis"] = [f"msisdn-09{i:08d}"]
    q = urllib.request.Request(f"{sys.argv[4]}/api/subscriber/{supi}/20893", json.dumps(body).encode(),
                               {"Token": sys.argv[5], "content-type": "application/json"})
    urllib.request.urlopen(q).read()
PY
