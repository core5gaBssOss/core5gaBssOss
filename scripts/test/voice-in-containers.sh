#!/usr/bin/env bash
# Gap ADV-02 of ADR-0860: a paid call between two phones that are not ours. Each phone is Asterisk with sysmocom's IMS client
# (USIM, IMS AKA, IPsec) behind UERANSIM's radio. The speech goes through the two IMS sessions in the UPF. Checked: the sound
# at the other end, the charging records of the call and of its speech, the balances, and the bill.
#
#   docker build -t 5gc-asterisk-ims-peer:local scripts/test/asterisk-ims
#   cmake --build build --target nrf udr udm ausf pcf bsf amf smf upf chf product-catalog balance-management \
#       hss icscf scscf pcscf imsgwf
#   scripts/test/voice-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
charging=1 phone=0
# shellcheck disable=SC2329 # called by the script below
change_configs() {
    python3 - "$home/config" "$out" "$core" <<'PY'
import json, sys
config, out, core = sys.argv[1:]
c = json.load(open(out + "/smf.json"))
c["pcscf"]["ipv4_addresses"] = [core]
json.dump(c, open(out + "/smf.json", "w"), indent=1)
c = json.load(open(config + "/pcscf.json"))
# This phone takes the first entry of Security-Server without looking whether it knows it.
c["ipsec_algorithms"] = [{"alg": "hmac-sha-1-96", "ealg": "aes-cbc"}]
json.dump(c, open(out + "/pcscf.json", "w"), indent=1)
PY
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
peer=5gc-asterisk-ims-peer:local
domain=ims.mnc070.mcc999.3gppnetwork.org
first=999700000000001 a=999700000000101 b=999700000000102 seconds="${SECONDS_OF_CALL:-20}"
trap 'docker rm -f "$id-a" "$id-b" "$id-a-ims" "$id-b-ims" >/dev/null 2>&1 || true; cleanup' EXIT

docker exec -e SKIP_CATALOG=1 -e SUPI_FIRST=$a -e SUBSCRIBERS=2 -e FUND_AMOUNT=10 -w "$home" "$id-core" \
    scripts/e2e-voice/seed-voice-data-offering.sh > "$out/seed2.log" 2>&1 || fail "balances not created"
docker exec -i "$id-pg" psql -q -v ON_ERROR_STOP=1 -U udr -h 127.0.0.1 -p 5437 -d udr > "$out/subscribers.log" 2>&1 <<SQL || fail "subscribers not created"
DO \$\$
DECLARE t text; c text; cols text;
BEGIN
    FOR t, c IN SELECT table_name, column_name FROM information_schema.columns JOIN information_schema.tables USING (table_schema, table_name)
        WHERE table_schema = 'public' AND table_type = 'BASE TABLE' AND column_name IN ('ue_id', 'subscriber_id')
    LOOP
        SELECT string_agg(CASE WHEN column_name = c THEN '''imsi-'' || ($a + n)::text' ELSE quote_ident(column_name) END, ', ' ORDER BY ordinal_position) INTO cols
            FROM information_schema.columns WHERE table_schema = 'public' AND table_name = t;
        EXECUTE format('INSERT INTO %I SELECT %s FROM %I, generate_series(0, 1) n WHERE %I = ''imsi-$first'' ON CONFLICT DO NOTHING', t, cols, t, c);
    END LOOP;
END \$\$;
SQL
for nf in bsf hss scscf icscf imsgwf; do start_nf $nf; done
docker exec -d -e PCSCF_CONFIG_FILE=/out/pcscf.json -e PCSCF_GM_ADDRESS="$core" "$id-core" sh -c "exec '$build/nfs/pcscf/pcscf' > /out/pcscf.log 2>&1"
for nf in bsf hss scscf icscf imsgwf pcscf; do wait_for 20 "$out/$nf.log" 'registered with NRF \(HTTP 20[01]\)'; done

# The operator's name server: the IMS domain is the P-CSCF.
cat > "$out/names.py" <<'PY'
import socket, sys
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM)
s.bind((sys.argv[1], 53))
while True:
    q, who = s.recvfrom(512)
    end = q.index(b"\0", 12) + 5
    address = q[end - 4:end - 2] == b"\0\1"
    head = q[:2] + b"\x85\x80\0\1" + (b"\0\1" if address else b"\0\0") + b"\0\0\0\0" + q[12:end]
    s.sendto(head + (b"\xc0\x0c\0\1\0\1\0\0\0\x3c\0\4" + socket.inet_aton(sys.argv[1]) if address else b""), who)
PY
docker exec -d "$id-core" python3 /out/names.py "$core"
docker exec -d "$id-core" tcpdump -Z root -U -ni lo -w /out/ims.pcap 'port 6060 or port 6061 or port 6062 or port 6070 or port 3868'

docker exec -d "$id-core" tcpdump -Z root -U -ni any -w /out/gm.pcap 'net 10.46.0.0/16 and not udp portrange 10000-20000'
started=$(cdrs "SELECT NOW()")

docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
key=465B5CE8B199B49FAA5F0A2EE238A6BC op=CDC202D5123E20F62B6D676AC72CB318
opc=$(python3 -c "
import subprocess
e = subprocess.run(['openssl', 'enc', '-aes-128-ecb', '-K', '$key', '-nopad'], input=bytes.fromhex('$op'), capture_output=True, check=True).stdout
print(bytes(x ^ y for x, y in zip(e, bytes.fromhex('$op'))).hex().upper())")
# Three seconds of noise that no codec or filler would make, A-law: what one side plays, the other must hear.
python3 -c "
import random, sys
for name, seed in (('a', 1), ('b', 2)):
    random.seed(seed)
    open(f'$out/speech-{name}.alaw', 'wb').write(bytes(random.randrange(256) for _ in range(8000 * 3)))"
# A phone rings and answers only when its modem says that the network has given the call its QoS flow (RFC 3312, TS 24.229
# 5.1.3.1). This passes on what the simulated phone reports.
cat > "$out/modem.py" <<'PY'
import re, socket, sys, time

def ami(text):
    with socket.create_connection(("127.0.0.1", 5038), 5) as s:
        s.sendall(("Action: Login\r\nUsername: modem\r\nSecret: modem\r\nEvents: off\r\n\r\n" + text +
                   "\r\n\r\nAction: Logoff\r\n\r\n").encode())
        got = b""
        while part := s.recv(65536):
            got += part
    return got.decode()

with open(sys.argv[1]) as log:
    log.seek(0, 2)
    while True:
        line = log.readline()
        if "PDU Session modification is successful" not in line:
            if not line:
                time.sleep(0.02)
            continue
        for channel in set(re.findall(r"PJSIP/volte_ims-\w+", ami("Action: Command\r\nCommand: core show channels concise"))):
            print(line.strip(), channel, ami(f"Action: DedicatedBearerStatus\r\nChannel: {channel}\r\nStatus: Up").count("Status updated"), flush=True)
PY
declare -A ip
start_phone() { # a or b, IMSI
    docker run -d --init --name "$id-$1" --network "$id" --cap-add NET_ADMIN --device /dev/net/tun \
        --dns "$core" -v "$ransim:/ransim:ro" -v "$out:/out" "$image" sleep infinity >/dev/null
    sed "s/imsi-$first/imsi-$2/" "$out/ue.yaml" > "$out/ue-$1.yaml"
    docker exec -d "$id-$1" sh -c "exec /ransim/nr-ue -c /out/ue-$1.yaml > /out/ue-$1.log 2>&1"
    wait_for 30 "$out/ue-$1.log" 'TUN interface\[uesimtun[0-9]+, 10\.46\..*is up'
    ip[$1]=$(grep -oE 'uesimtun[0-9]+, 10\.46\.[0-9.]+' "$out/ue-$1.log" | head -1 | grep -oE '[0-9.]+$')
    mkdir -p "$out/ims-$1"
    python3 - "$out/ims-$1" "${ip[$1]}" "$2" "$domain" $key "$opc" "$1" "$core" <<'PY'
import sys
out, ip, imsi, domain, key, opc, name, pcscf = sys.argv[1:]
impi = f"{imsi}@{domain}"
open(out + "/pjsip.conf", "w").write(f"""
[transport-ims]
type=transport
protocol=tcp
bind={ip}:5060
sec_port_c_min=5555
sec_port_c_max=5559
sec_port_s_min=5565
sec_port_s_max=5569
sec_encryption=yes
p_access_network_info=3GPP-NR-FDD\\; utran-cell-id-3gpp=9997000000100000010

[volte_ims]
type=registration
transport=transport-ims
outbound_auth=volte_ims
server_uri=sip:{domain}
client_uri=sip:{impi}
retry_interval=5
fatal_retry_interval=5
expiration=600000
volte=yes
contact_user=volte_ims
imei=35876110-027790-0
endpoint=volte_ims
line=yes

[volte_ims]
type=endpoint
context=from-ims
disallow=all
allow=alaw
transport=transport-ims
outbound_auth=volte_ims
aors=volte_ims
from_user={imsi}
from_domain={domain}
outbound_proxy=sip:{pcscf}:5062\\;transport=tcp\\;lr
rewrite_contact=yes
direct_media=no
media_address={ip}
bind_rtp_to_media_address=yes
volte=yes
100rel=peer_supported

[volte_ims]
type=auth
auth_type=ims_aka
username={impi}
usim_ami=no
usim_opc={opc}
usim_k={key}
usim_sqn=000000000000

[volte_ims]
type=aor
contact=sip:{impi}
max_contacts=1

[volte_ims]
type=identify
endpoint=volte_ims
match={pcscf}
""")
play = "\n".join(f" same => n,Playback(/out/speech-{name})" for _ in range(200))
open(out + "/extensions.conf", "w").write(f"""
[from-ims]
exten => _[0-9a-z+].,1,WaitForPrecondition(10,10000)
 same => n,GotoIf($["${{PRECONDITION_STATUS}}" != "SUCCESS"]?no)
 same => n,Answer()
 same => n,Goto(talk,s,1)
 same => n(no),Hangup(47)
[talk]
exten => s,1,MixMonitor(/out/heard-{name}.alaw,r(/out/heard-{name}-rx.alaw))
{play}
""")
open(out + "/manager.conf", "w").write("""[general]
enabled=yes
port=5038
bindaddr=127.0.0.1
[modem]
secret=modem
read=all
write=all
""")
open(out + "/logger.conf", "w").write("[logfiles]\nconsole => notice,warning,error,verbose,debug\n")
open(out + "/pjproject.conf", "w").write("[startup]\nlog_level=4\n")
PY
    docker run -d --name "$id-$1-ims" --network "container:$id-$1" --cap-add NET_ADMIN --cap-add SYS_RESOURCE -v "$out:/out" $peer sh -c "
        cp /out/ims-$1/*.conf /etc/asterisk/
        python3 /out/modem.py /out/ue-$1.log > /out/modem-$1.log 2>&1 &
        exec /usr/sbin/asterisk -f -vvvv -ddd > /out/asterisk-$1.log 2>&1" >/dev/null
}
start_phone a $a
start_phone b $b
echo "phones: ${ip[a]} and ${ip[b]}, P-CSCF $core"
cli() { docker exec "$id-$1-ims" asterisk -rx "$2"; }
for p in a b; do
    for _ in $(seq 100); do [[ $(cli $p 'pjsip show registrations' 2>/dev/null) == *Registered* ]] && break; sleep 0.3; done
    cli $p 'pjsip show registrations' > "$out/registration-$p.txt" 2>&1 || true
    grep -q Registered "$out/registration-$p.txt" || fail "phone $p did not register at the IMS"
done
echo "both registered at the IMS over IPsec"
cli a 'pjsip set logger on' >/dev/null; cli b 'pjsip set logger on' >/dev/null

cli a "channel originate PJSIP/$b@volte_ims extension s@talk" > "$out/call.txt" 2>&1 || true
for _ in $(seq 50); do [[ $(cli b 'core show channels' 2>/dev/null) == *' Up '* ]] && break; sleep 0.2; done
cli b 'core show channels' > "$out/channels-b.txt"; cli a 'core show channels' > "$out/channels-a.txt"
grep -q ' Up ' "$out/channels-b.txt" || fail "the called phone did not answer"
answered=$(date +%s.%N)
sleep "$seconds"
cli a 'channel request hangup all' >/dev/null
ended=$(date +%s.%N)
sleep 2
length=$(python3 -c "print(round($ended - $answered, 1))")
for p in a b; do
    docker exec "$id-$p" /ransim/nr-cli "imsi-${!p}" -e 'deregister switch-off' >/dev/null || fail "phone $p does not leave"
done
python3 "$src/scripts/test/voice_checks.py" "$id-core" "$id-pg-chf" "$doris" "$home/certs" "$out" "$started" "$length" \
    imsi-$a imsi-$b | tee "$out/result.txt"
echo "PASS: two phones of another vendor talk, and pay for it  logs: $out"
