#!/usr/bin/env bash
# ADR-0745 voice phase 1: seed the LAB voice+data offering for the voice E2E run, and fund the
# test subscribers with large balances (user decision 2026-12-05: "large balances, no exhaustion").
#
# One TMF620 ProductOffering, "LAB E2E voice+data", with two ProductOfferingPrices:
#   - RG 1, data:  per 100 MB  (the session's default rating group, SMF kDefaultRatingGroup)
#   - RG 2, voice: per 1 MB    (the PCF's voice PCC rule, chgDecs chg-voice: ratingGroup 2,
#                               online, meteringMethod VOLUME -- so voice is rated by volume here,
#                               not by minutes)
#   - RG 12, IMS voice: per minute, scoped {"chargingInformationType":"IMS"} (the IMS-GWF's charging of
#                               each call, config/imsgwf.json rating_group; ADR-0841, user decision
#                               2026-12-21: its own rating group). RG 2 still prices the bearer.
# The CHF matches a price by its `ratingGroup` characteristic and takes the FIRST Active/isSellable
# offering that configures it (nfs/chf/src/charging_engine.hpp, ADR-0072). An older price for RG 1
# or RG 2 (e.g. scripts/pipeline-seed.sh's "RG2 Voice (time)" per MIN) would therefore win. This
# script lists the existing prices first and stops if RG 1 or RG 2 is already priced, unless
# FORCE=1.
#
# LAB DATA, not a commercial rate card: every name carries "LAB" and ADR-0745. Rates are round.
#
# Funding: one TMF654 topupBalance per SUPI (bucket id = SUPI, which is the CHF's own bucket when
# the subscriber is in no shared bucket, charging_engine.cpp resolve_bucket_id; topup creates the
# bucket if it does not exist).
#
# Prerequisites: product-catalog and balance-management reachable over mTLS with certs/hello-nf.
# Usage:
#   SUPI_FIRST=999700000000001 SUBSCRIBERS=10 scripts/e2e-voice/seed-voice-data-offering.sh
#   SKIP_CATALOG=1 ...   fund only        SKIP_FUNDING=1 ...   catalogue only
set -euo pipefail
cd "$(dirname "$0")/../.."

CATALOG="${CATALOG_BASE:-https://127.0.0.1:7785}/tmf-api/productCatalogManagement/v4"
BALANCE="${BALANCE_BASE:-https://127.0.0.1:7786}/tmf-api/prepayBalanceManagement/v4"
SUPI_FIRST="${SUPI_FIRST:-999700000000001}" # IMSI digits of the first UE (nr-ue -n counts up)
SUBSCRIBERS="${SUBSCRIBERS:-10}"
FUND_AMOUNT="${FUND_AMOUNT:-1000000}"        # EUR per subscriber: large, no exhaustion
CURL=(curl -sf --cacert certs/ca/ca.crt --cert certs/hello-nf/cert.pem --key certs/hello-nf/key.pem
      -H "content-type: application/json")

if [[ "${SKIP_CATALOG:-0}" != 1 ]]; then
  echo "== 1. existing prices for rating groups 1, 2 and 12 =="
  existing=$("${CURL[@]}" "$CATALOG/productOfferingPrice" | python3 scripts/e2e-voice/priced_rating_groups.py 1 2 12)
  if [[ -n "$existing" ]]; then
    echo "$existing"
    if [[ "${FORCE:-0}" != 1 ]]; then
      echo "RG 1, 2 or 12 is already priced; the CHF takes the first match, so the new prices might" >&2
      echo "not be used. Retire those prices or re-run with FORCE=1." >&2
      exit 3
    fi
  else
    echo "  none"
  fi

  echo "== 2. LAB voice+data offering =="
  price() { # rg name amount units eur [extra prodSpecCharValueUse entry]
    "${CURL[@]}" -X POST "$CATALOG/productOfferingPrice" -d "{
        \"name\": \"LAB E2E voice+data RG$1 $2 (ADR-0745)\",
        \"priceType\": \"usage\", \"lifecycleStatus\": \"Active\",
        \"unitOfMeasure\": {\"amount\": $3, \"units\": \"$4\"},
        \"price\": {\"unit\": \"EUR\", \"value\": $5},
        \"prodSpecCharValueUse\": [{\"id\": \"rg-e2e-$1\", \"name\": \"ratingGroup\",
                                   \"productSpecCharacteristicValue\": [{\"value\": $1}]}${6:+, $6}]
      }" | python3 -c 'import sys,json; print(json.load(sys.stdin)["id"])'
  }
  data_price=$(price 1 "Data" "${DATA_MB:-100}" MB 1.00)
  voice_price=$(price 2 "Voice media (volume)" 1 MB 0.10)
  # The price of a call, over Diameter Ro or over Nchf (ADR-0904).
  ims_price=$(price 12 "IMS voice (time)" 1 MIN 0.02 \
    "{\"id\": \"sc-e2e-12\", \"name\": \"chargingScope\", \"productSpecCharacteristicValue\": [{\"value\": {\"chargingInformationType\": \"IMS\"}}]}")
  offering=$("${CURL[@]}" -X POST "$CATALOG/productOffering" -d "{
      \"name\": \"LAB E2E voice+data (ADR-0745)\",
      \"lifecycleStatus\": \"Active\", \"isSellable\": true,
      \"productOfferingPrice\": [{\"id\": \"$data_price\"}, {\"id\": \"$voice_price\"}, {\"id\": \"$ims_price\"}]
    }" | python3 -c 'import sys,json; print(json.load(sys.stdin)["id"])')
  echo "  offering $offering: RG1 data price $data_price, RG2 voice price $voice_price, RG12 IMS voice price $ims_price"
fi

if [[ "${SKIP_FUNDING:-0}" != 1 ]]; then
  echo "== 3. funding $SUBSCRIBERS subscribers from imsi-$SUPI_FIRST with $FUND_AMOUNT EUR each =="
  ok=0
  for ((i = 0; i < SUBSCRIBERS; i++)); do
    supi="imsi-$(printf '%015d' $((10#$SUPI_FIRST + i)))"
    if "${CURL[@]}" -X POST "$BALANCE/topupBalance" -o /dev/null -d "{
        \"amount\": {\"amount\": $FUND_AMOUNT, \"units\": \"EUR\"},
        \"bucket\": {\"id\": \"$supi\"}}"; then
      ok=$((ok + 1))
    else
      echo "  topup failed for $supi" >&2
    fi
  done
  echo "  funded $ok/$SUBSCRIBERS"
  [[ $ok -eq $SUBSCRIBERS ]] || exit 4
fi
echo "seed complete."
