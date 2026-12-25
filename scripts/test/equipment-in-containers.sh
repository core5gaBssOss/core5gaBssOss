#!/usr/bin/env bash
# N17 (ADR-0894) with UERANSIM's phone: the AMF asks it for its IMEISV and the 5G-EIR about it. While
# the phone is on the prohibited list it is refused as "Illegal ME"; taken off, it registers and has data.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf eir
#   scripts/test/equipment-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
phone=0
change_configs() {
    python3 - "$out" "$home/config/eir.json" <<'EOF'
import json, sys
out, eir = sys.argv[1:3]
amf = json.load(open(f"{out}/amf.json"))
amf["equipment_check"] = {"enabled": True, "unknown_equipment": "reject", "no_answer": "reject"}
json.dump(amf, open(f"{out}/amf.json", "w"), indent=1)
imeisv = "4370816125816151" # of UERANSIM's example phone
assert "imeiSv" not in open(f"{out}/ue.yaml").read()
open(f"{out}/ue.yaml", "a").write(f"\nimeiSv: '{imeisv}'\n")
open(f"{out}/imeisv.txt", "w").write(imeisv)
for name, lists in (("prohibited", {"permitted": [imeisv[:8]], "prohibited": [imeisv[:14]]}),
                    ("permitted", {"permitted": [imeisv[:8]]})):
    c = json.load(open(eir)); c["equipment_lists"] = lists
    json.dump(c, open(f"{out}/eir-{name}.json", "w"), indent=1)
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"

eir_with() { # prohibited or permitted
    docker exec -d -e EIR_CONFIG_FILE="/out/eir-$1.json" "$id-core" sh -c "exec '$build/nfs/eir/eir' > '/out/eir-$1.log' 2>&1"
    wait_for 20 "$out/eir-$1.log" 'registered with NRF \(HTTP 20[01]\)'
}
start_phone() { docker exec -d "$id-ran" sh -c "exec /ransim/nr-ue -c /out/ue.yaml > '/out/ue-$1.log' 2>&1"; }

eir_with prohibited
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
start_phone prohibited
wait_for 20 "$out/ue-prohibited.log" 'Initial Registration failed \[ILLEGAL_ME\]'
grep -q "imeisv-$(cat "$out/imeisv.txt")" "$out/amf.log" || fail "the AMF did not log the phone's IMEISV"
! grep -q 'Initial Registration is successful' "$out/ue-prohibited.log" || fail "a prohibited phone registered"
echo "the prohibited phone is refused: ILLEGAL_ME"

# Only processes of these two containers.
docker exec "$id-ran" sh -c 'kill $(pidof nr-ue)'
docker exec "$id-core" sh -c 'kill $(pidof eir)'
sleep 1
eir_with permitted
start_phone permitted
wait_for 30 "$out/ue-permitted.log" 'TUN interface\[uesimtun0.*is up'
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"
docker exec "$id-ran" ping -c 3 -W 2 -I "$(data_if)" "$dn" > "$out/ping.txt" || fail "the phone has no traffic"
echo "PASS: refused while prohibited, registered with data once permitted"
