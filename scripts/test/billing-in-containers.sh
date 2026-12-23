#!/usr/bin/env bash
# Gaps BSS-02 and BSS-01 of ADR-0860 (ADR-0867), on the real CHF, product catalogue, provisioning,
# subscriber management, balance management and Doris. No phone: this sends the CHF what an SMF sends.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog \
#       balance-management subscriber-management provisioning
#   scripts/test/billing-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1 bss=1 phone=0
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
python3 "$src/scripts/test/billing_checks.py" "$id-core" "$id-pg-chf" "$doris" "$home/certs" | tee "$out/result.txt"
echo "PASS  logs: $out"
