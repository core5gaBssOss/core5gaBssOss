#!/usr/bin/env bash
# Gap OPS-02 of ADR-0860 (ADR-0873): a phone has traffic all the time while the SMF, the NRF, the AMF
# and then every program of the site are killed (SIGKILL) and started again. Each is back within 60
# seconds, and at the end the CHF has charged exactly the octets that the UPF counted.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management
#   scripts/test/restarts-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1 keep_state=1
export DATA_MB="${DATA_MB:-1}" # small grants, so that usage is reported while the SMF is away
limit="${RECOVERY_LIMIT:-60}"
change_configs() { # shorter than the defaults, so that the test is short
    python3 - "$out/smf.json" <<'PY'
import json, sys
c = json.load(open(sys.argv[1])); c["upf_heartbeat_seconds"] = 3
json.dump(c, open(sys.argv[1], "w"), indent=1)
PY
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"

now() { date +%s.%N; }
since() { python3 -c "import time; print(round(time.time() - $1, 1))"; }
started=$(cdrs "SELECT NOW()")
core_do() { docker exec "$id-core" sh -c "$1"; }
stop_nf() { for nf in "$@"; do core_do "kill -9 \$(pidof $nf)"; mv "$out/$nf.log" "$out/$nf.$(date +%s).log"; done; }
# Ten pings a second from the phone, with the time of each answer.
phone_pings() { docker exec -d "$id-ran" sh -c "exec ping -D -O -i 0.1 -W 1 -s 1000 -I $(data_if) $dn >> /out/pings.txt 2>&1"; }
phone_pings
# The first answer after $1, waited for up to the limit.
traffic_after() {
    for _ in $(seq $((limit * 5))); do
        awk -v t="$1" -F'[][]' '/bytes from/ && $2 > t {f = 1; exit} END {exit !f}' "$out/pings.txt" && return 0
        sleep 0.2
    done
    fail "$2: no traffic $limit s after it was killed"
}
longest_gap() { # since $1: the longest time between two answers, seconds
    awk -v t="$1" -F'[][]' '/bytes from/ && $2 > t {if (p && $2 - p > g) g = $2 - p; p = $2} END {printf "%.1f", g}' "$out/pings.txt"
}
load() { # downlink UDP over the session, so that the UPF has usage to report
    docker exec -d "$id-dn" python3 -c "
import socket, time
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); end = time.time() + $1
while time.time() < end: s.sendto(b'x' * 1200, ('$ue_ip', 9)); time.sleep(0.002)"
}
new_session() { # name: the phone releases session 1 and sets it up again
    local before; before=$(count "$out/ue.log" 'TUN interface\[.*is up')
    docker exec "$id-ran" /ransim/nr-cli imsi-999700000000001 -e 'ps-release 1' >/dev/null
    for _ in $(seq 100); do [ "$(count "$out/ue.log" 'TUN interface\[.*is up')" -gt "$before" ] && return 0; sleep 0.2; done
    fail "$1: no new session"
}

echo "== SMF, away for 5 s under load"
load 9; sleep 1
t=$(now); stop_nf smf; sleep 5; start_nf smf
wait_for 30 "$out/smf.log" 'still has the sessions'
echo "SMF: its sessions are back $(since "$t") s after it was killed; longest gap in the traffic $(longest_gap "$t") s"
grep -oE '[0-9]+ PDU session\(s\) restored, .*' "$out/smf.log"
[ "$(count "$out/upf.log" 'its sessions are kept')" = 1 ] || fail "the UPF did not keep the sessions"
sleep 4
echo "Session Reports the UPF sent: $(count "$out/upf.log" 'sent Sx Session Report Request'); taken by the SMF of before and after the restart: $(cat "$out"/smf.*log | grep -c 'received real Sx Session Report Request')"

echo "== NRF"
t=$(now); stop_nf nrf; start_nf nrf
wait_for 20 "$out/nrf.log" '[1-9][0-9]* NF profile\(s\) restored'
grep -oE '[0-9]+ NF profile\(s\) restored' "$out/nrf.log"
echo "NRF: back after $(since "$t") s; longest gap in the traffic $(longest_gap "$t") s"

echo "== AMF (UERANSIM's gNB does not connect again by itself, so it starts again too)"
t=$(now); stop_nf amf; start_nf amf
wait_for 20 "$out/amf.log" 'registered with NRF \(HTTP 20[01]\)'
grep -oE '[0-9]+ UE context\(s\) restored' "$out/amf.log"
docker exec "$id-ran" sh -c 'kill -9 $(pidof nr-gnb)'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb2.log 2>&1'
wait_for 20 "$out/gnb2.log" 'NG Setup procedure is successful'
sleep 1; traffic_after "$(now)" AMF
echo "AMF: the phone has traffic again $(since "$t") s after it was killed"

echo "== the release, and what was charged"
docker exec "$id-ran" sh -c 'kill $(pidof ping)' || true
sleep 1
docker exec "$id-ran" /ransim/nr-cli imsi-999700000000001 -e 'ps-release 1' >/dev/null
wait_for 15 "$out/upf.log" 'reporting final usage'
charged() { # the charging records and the UPF's own figures of all sessions of this run
    local upf_total=0 n
    for n in $(cat "$out"/upf*.log | sed -nE 's/.*reporting final usage: ([0-9]+) octets.*/\1/p'); do upf_total=$((upf_total + n)); done
    for _ in $(seq 50); do
        read -r c_total c_rows < <(cdrs "SELECT COALESCE(SUM(used_total_volume), 0), COUNT(*) FROM chf_cdr.cdr
            WHERE rating_group = 1 AND subscriber_identifier = 'imsi-999700000000001' AND recorded_at >= '$started'
            AND operation = 'Release'")
        [ "$c_total" = "$upf_total" ] && break
        sleep 0.2
    done
    echo "UPF: $upf_total octets; Release charging records: $c_total octets in $c_rows"
    [ "$c_total" = "$upf_total" ] && [ "$upf_total" -gt 0 ] || fail "charged is not what the UPF counted"
}
charged

echo "== the whole site: every network function, the balances and the Valkey"
sleep 3 # the phone sets its session up again
t=$(now)
stop_nf nrf udr udm ausf pcf amf smf upf chf product-catalog balance-management
docker restart -t 0 "$id-valkey" >/dev/null
start_nf nrf; start_nf product-catalog bss; start_nf balance-management bss
for nf in chf udr udm ausf pcf upf smf amf; do start_nf $nf; done
for nf in chf udr udm ausf pcf upf smf amf; do wait_for "$limit" "$out/$nf.log" 'registered with NRF \(HTTP 20[01]\)'; done
echo "every program is registered after $(since "$t") s"
docker exec "$id-ran" sh -c 'kill -9 $(pidof nr-gnb)'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb3.log 2>&1'
wait_for 20 "$out/gnb3.log" 'NG Setup procedure is successful'
while python3 -c "import sys, time; sys.exit(not time.time() - $t < $limit)"; do
    docker exec "$id-ran" ping -c 1 -W 1 -I "$(data_if)" "$dn" >/dev/null 2>&1 && break
    sleep 0.2
done
docker exec "$id-ran" ping -c 3 -W 2 -I "$(data_if)" "$dn" >/dev/null || fail "site: the phone has no traffic"
took=$(since "$t")
echo "site: the phone has traffic again $took s after everything was killed"
python3 -c "import sys; sys.exit(not $took <= $limit)" || fail "longer than $limit s"
echo "PASS  logs: $out"
