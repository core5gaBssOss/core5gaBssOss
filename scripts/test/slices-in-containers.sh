#!/usr/bin/env bash
# Gap SLI-01 of ADR-0860 (ADR-0870, ADR-0871) with UERANSIM's phone and gNB: two slices, each with an
# SMF of its own. The customer has slice 1 and 2, the phone asks for 1, 2 and 3.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf nssf
#   scripts/test/slices-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
phone=0
change_configs() {
    python3 - "$out" "$home/config" <<'EOF'
import json, sys
out, config = sys.argv[1:3]
def edit(source, target, **changes):
    c = json.load(open(source)); c.update(changes); json.dump(c, open(f"{out}/{target}", "w"), indent=1)
one, two = {"sst": 1, "sd": "000001"}, {"sst": 2, "sd": "000001"}
edit(f"{out}/amf.json", "amf.json", smf_selection="nrf", supported_slices=[one, two])
smf = f"{out}/smf.json"
edit(smf, "smf2.json", port=7879, self_base_url="https://127.0.0.1:7879", pfcp_bind_port=8807,
     metrics_bind_address="0.0.0.0:9566", ue_ipv4_pools={"internet": "10.45.128.0/17"},
     served_slices=[{"sNssai": two, "dnns": ["internet"]}])
edit(smf, "smf.json", ue_ipv4_pools={"internet": "10.45.0.0/17"},
     served_slices=[{"sNssai": one, "dnns": ["internet"]}])
EOF
    sed -i 's/^slices:.*/&\n  - sst: 2\n    sd: 1/' "$out/gnb.yaml"
    python3 - "$out/ue.yaml" <<'EOF'
import re, sys
s = open(sys.argv[1]).read()
def session(sst): return f"  - type: 'IPv4'\n    apn: 'internet'\n    slice:\n      sst: {sst}\n      sd: 1\n"
s = re.sub(r"(?m)^sessions:\n(?:[ #].*\n|\n)*", "sessions:\n" + session(1) + session(2) + "\n", s)
nssai = "".join(f"  - sst: {sst}\n    sd: 1\n" for sst in (1, 2, 3))
s = re.sub(r"(?m)^(configured-nssai:).*\n(?:[ #].*\n)*", r"\1\n" + nssai, s)
open(sys.argv[1], "w").write(s)
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"

start_nf nssf; wait_for 20 "$out/nssf.log" 'registered with NRF \(HTTP 20[01]\)'
docker exec -d -e SMF_CONFIG_FILE=/out/smf2.json "$id-core" sh -c "exec '$build/nfs/smf/smf' > /out/smf2.log 2>&1"
wait_for 20 "$out/smf2.log" 'registered with NRF \(HTTP 20[01]\)'
wait_for 30 "$out/smf2.log" 'PFCP Sx Association established'
subscribe() { # further slices of the customer
    docker exec "$id-pg" psql -q -v ON_ERROR_STOP=1 -U udr -h 127.0.0.1 -p 5437 -c "UPDATE udr_provisioned_data
        SET am_data = jsonb_set(am_data, '{nssai,singleNssais}', '$1') WHERE ue_id = 'imsi-999700000000001'"
}
subscribe '[{"sst": 1, "sd": "000001"}, {"sst": 2, "sd": "000001"}]'

docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1'
wait_for 30 "$out/ue.log" 'TUN interface\[uesimtun1.*is up'
grep 'asks for slices' "$out/amf.log" | sed 's/.*amf-ngap: //'
docker exec "$id-ran" /ransim/nr-cli imsi-999700000000001 -e status > "$out/ue-status.txt"
docker exec "$id-ran" /ransim/nr-cli imsi-999700000000001 -e ps-list > "$out/ue-sessions.txt"
python3 - "$out" <<'EOF'
import re, sys
out = sys.argv[1]
status, sessions = (open(f"{out}/{f}").read() for f in ("ue-status.txt", "ue-sessions.txt"))
print(status, sessions, sep="\n")
addresses = re.findall(r"address: (10\.45\.\d+)\.\d+", sessions)
half = sorted(int(a.split(".")[2]) >= 128 for a in addresses)
assert half == [False, True], f"one address from each SMF's range expected, got {addresses}"
EOF
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"
for i in 0 1; do
    docker exec "$id-ran" ping -c 3 -W 2 -I "uesimtun$i" "$dn" > "$out/ping-$i.txt" || fail "no traffic on uesimtun$i"
done
echo "PASS: two sessions, each at the SMF of its slice; both carry traffic"
