#!/usr/bin/env bash
# ADR-0745 voice phase 1 pilot: N UERANSIM UEs, each with a data PDU session (DNN internet) and an
# IMS PDU session (DNN ims); a ping on the data session and one RTP-like call on the IMS session
# (tools/voice-rtp/rtp_voice.py); then the CDRs per rating group for these subscribers.
#
# What it shows, and what it cannot yet:
#   - IMS sessions up       -> the SMF serves DNN ims (config/smf.json pool 10.46.0.0/16).
#   - RG 2 CDRs present     -> the PCF's voice PCC rule reached the SMF, the SMF installed the SDF
#                              PDR + URR for rating group 2 and reported its usage to the CHF.
#                              Needs the SMF voice wiring and the UPF SDF classification (ADR-0745
#                              phase 1 parts 3 and 4); until they land, expect RG 1 only.
#   - echoed packets > 0    -> downlink media reaches the UE. The downlink path is a known open
#                              issue from the 10M run (ADR-0744: "echo replies did not reach the UE").
# The media is SIMULATED (no SIP/IMS signalling); see tools/voice-rtp/rtp_voice.py.
#
# Prerequisites: the lab NFs and a gNB (nr-gnb, simulators/ransim/config/gnb.yaml) are running;
# the offering and balances are seeded (scripts/e2e-voice/seed-voice-data-offering.sh); a sink runs
# on the N6 side: `tools/voice-rtp/rtp_voice.py sink --echo` on MEDIA_ADDR. Run as root (nr-ue
# creates TUN interfaces; the call binds to them). This script stops only the nr-ue it started,
# by PID.
#
# Usage: sudo N=10 MEDIA_ADDR=<n6-side address> scripts/e2e-voice/pilot.sh
set -euo pipefail
cd "$(dirname "$0")/../.."

N="${N:-10}"
MEDIA_ADDR="${MEDIA_ADDR:?set MEDIA_ADDR to the N6-side address where rtp_voice.py sink runs}"
CALL_SECONDS="${CALL_SECONDS:-20}"
PING_TARGET="${PING_TARGET:-$MEDIA_ADDR}"
NR_UE="${NR_UE:-simulators/ransim/vendor/UERANSIM/build/nr-ue}"
UE_TEMPLATE="${UE_TEMPLATE:-simulators/ransim/config/ue.yaml}"
DATA_NET="${DATA_NET:-10.45.}"   # config/smf.json ue_ipv4_pools.internet
IMS_NET="${IMS_NET:-10.46.}"     # config/smf.json ue_ipv4_pools.ims
ATTACH_TIMEOUT="${ATTACH_TIMEOUT:-90}"
DORIS_SQL="${DORIS_SQL:-mysql -h 127.0.0.1 -P 9030 -u root -D chf_cdr -N -B}"
OUT="${OUT:-$(mktemp -d /tmp/voice-pilot.XXXXXX)}"

[[ $EUID -eq 0 ]] || { echo "run as root (nr-ue TUN, SO_BINDTODEVICE)" >&2; exit 2; }
[[ -x "$NR_UE" ]] || { echo "nr-ue not found at $NR_UE (simulators/ransim/fetch-and-build.sh)" >&2; exit 2; }
grep -q "apn: 'ims'" "$UE_TEMPLATE" || { echo "$UE_TEMPLATE has no ims session" >&2; exit 2; }

START_UTC=$(date -u '+%Y-%m-%d %H:%M:%S')
FIRST_IMSI=$(sed -nE "s/^supi: 'imsi-([0-9]+)'.*/\1/p" "$UE_TEMPLATE")
echo "pilot: $N UEs from imsi-$FIRST_IMSI, call ${CALL_SECONDS}s to $MEDIA_ADDR:5004, output $OUT"

"$NR_UE" -c "$UE_TEMPLATE" -n "$N" >"$OUT/nr-ue.log" 2>&1 &
UE_PID=$!
cleanup() { kill "$UE_PID" 2>/dev/null || true; wait "$UE_PID" 2>/dev/null || true; }
trap cleanup EXIT

ifaces() { # prefix -> "iface addr" lines
  ip -o -4 addr show | awk -v p="$1" '{split($4, a, "/"); if (index(a[1], p) == 1) print $2, a[1]}'
}
deadline=$((SECONDS + ATTACH_TIMEOUT))
while ((SECONDS < deadline)); do
  data_n=$(ifaces "$DATA_NET" | wc -l)
  ims_n=$(ifaces "$IMS_NET" | wc -l)
  ((data_n >= N && ims_n >= N)) && break
  sleep 2
done
data_n=$(ifaces "$DATA_NET" | wc -l)
ims_n=$(ifaces "$IMS_NET" | wc -l)
echo "sessions up: data $data_n/$N, ims $ims_n/$N"

echo "== data: ping on each data session =="
ifaces "$DATA_NET" | while read -r dev _; do
  ping -I "$dev" -c 5 -i 0.2 -W 1 "$PING_TARGET" >"$OUT/ping-$dev.log" 2>&1 || true
done

echo "== voice: one ${CALL_SECONDS}s call on each IMS session =="
pids=()
while read -r dev _; do
  python3 tools/voice-rtp/rtp_voice.py call --dev "$dev" --remote "$MEDIA_ADDR" \
    --duration "$CALL_SECONDS" >"$OUT/call-$dev.json" 2>"$OUT/call-$dev.err" &
  pids+=($!)
done < <(ifaces "$IMS_NET")
for p in "${pids[@]}"; do wait "$p" || true; done
python3 - "$OUT" <<'EOF'
import glob, json, sys
calls = [json.loads(l) for f in glob.glob(sys.argv[1] + "/call-*.json") for l in open(f) if l.strip()]
sent = sum(c["packets_sent"] for c in calls); got = sum(c["packets_received"] for c in calls)
print(f"calls: {len(calls)}, packets sent {sent}, echoed back {got}")
EOF

cleanup
trap - EXIT
echo "== CDRs per rating group since $START_UTC (waiting 15 s for the final reports) =="
sleep 15
supis=$(for ((i = 0; i < N; i++)); do printf "'imsi-%015d'," $((10#$FIRST_IMSI + i)); done)
supis=${supis%,}
$DORIS_SQL -e "SELECT rating_group, COUNT(*), COALESCE(SUM(used_total_volume), 0) FROM cdr
               WHERE subscriber_identifier IN ($supis) AND invocation_time_stamp >= '$START_UTC'
               GROUP BY rating_group ORDER BY rating_group" | tee "$OUT/cdr-by-rg.tsv"

rg1=$(awk '$1 == 1 {print $2}' "$OUT/cdr-by-rg.tsv")
rg2=$(awk '$1 == 2 {print $2}' "$OUT/cdr-by-rg.tsv")
missing=0
[[ $ims_n -ge $N ]] || { echo "MISSING: IMS sessions ($ims_n/$N) -- see $OUT/nr-ue.log and the SMF log"; missing=1; }
[[ -n "$rg1" ]] || { echo "MISSING: RG 1 (data) CDRs"; missing=1; }
[[ -n "$rg2" ]] || { echo "MISSING: RG 2 (voice) CDRs -- needs the SMF voice wiring and UPF SDF classification (ADR-0745 phase 1)"; missing=1; }
echo "result: $([[ $missing == 0 ]] && echo PASS || echo INCOMPLETE), details in $OUT"
exit $missing
