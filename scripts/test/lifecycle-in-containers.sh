#!/usr/bin/env bash
# Gap BSS-05 of ADR-0860 (ADR-0876): a customer is activated, changes the product, is suspended,
# resumed, ended and activated again, with a phone and traffic on the real NFs, the CHF and the BSS.
# After each order the phone has the right service and pays the right price, also when it is repeated.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog \
#       balance-management subscriber-management provisioning
#   scripts/test/lifecycle-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1 bss=1 phone=0
change_configs() { # one session: the voice session is not part of the products here; the SIM as provisioned
    python3 - "$out/ue.yaml" "$src/config/provisioning.json" <<'EOF'
import json, re, sys
text = open(sys.argv[1]).read()
field = json.load(open(sys.argv[2]))["authentication"]["management_field"]
text = re.sub(r"(?m)^amf: '\w+'", f"amf: '{field}'", text)
open(sys.argv[1], "w").write(re.sub(r"  - type: 'IPv4'\n    apn: 'ims'\n.*?(?=\nconfigured-nssai)", "", text, flags=re.S))
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"
python3 "$src/scripts/test/lifecycle_checks.py" "$id" "$doris" "$home/certs" "$build" "$out" "$dn" | tee "$out/result.txt"
echo "PASS  logs: $out"
