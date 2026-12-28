#!/usr/bin/env bash
# N88a and N16a (ADR-0924) with UERANSIM's phone and gNB: the SMF of the data network serves another
# area, so the phone has an I-SMF with a UPF near it. The phone gets the I-SMF's EASDF as its DNS
# server, and its traffic with the server near it leaves at that UPF, with the rules, the quota and the
# charging of the SMF of the data network. The bill has what both servers saw, once.
#
#   cmake --build build --target nrf udr udm ausf pcf amf smf upf nssf easdf chf product-catalog balance-management
#   scripts/test/local-offloading-in-containers.sh <build directory> <UERANSIM build directory> [output dir]
set -euo pipefail
phone=0 charging="${charging:-1}"
export DATA_MB="${DATA_MB:-1}" # small grants, so that both UPFs report and get new quota
change_configs() {
    docker run -d --init --name "$id-local" --network "$id" --cap-add NET_ADMIN -v "$out:/out" \
        "$image" sleep infinity >/dev/null
    near=$(ip_of local)
    cp "$home/config/easdf.json" "$out/easdf.json"
    python3 - "$out" "$near" "$dn" <<'EOF'
import json, re, sys
out, near, dn = sys.argv[1:]
def edit(name, change):
    c = json.load(open(f"{out}/{name}")); change(c); json.dump(c, open(f"{out}/{name}", "w"), indent=1)
ue = open(f"{out}/ue.yaml").read() # one session: the test counts sessions and their octets
ue, n = re.subn(r"  - type: 'IPv4'\n    apn: 'ims'\n.*?(?=\nconfigured-nssai)", "", ue, flags=re.S)
assert n == 1
open(f"{out}/ue.yaml", "w").write(ue)
slice1 = {"sst": 1, "sd": "000001"}
def area(tac): return [{"plmnId": {"mcc": "999", "mnc": "70"}, "tac": tac}]
def serves(dnn): return [{"sNssai": slice1, "dnns": [dnn]}]
edit("amf.json", lambda c: c.update(smf_selection="nrf"))
edit("upf.json", lambda c: c.update(served_slices=serves("internet"), served_tais=area("0000ff")))
edit("smf.json", lambda c: c.update(served_slices=serves("internet"), served_tais=area("0000ff"), edge_discovery={
    "easdf_base_url": "https://easdf:7841", "dnns": ["internet"], "sites": [{
        "dnai": "site-1", "domains": ["video.example"], "servers": [f"{near}/32"],
        "client_subnet": "198.51.100.0/24", "rating_group": 2, "five_qi": 8}]}))
c = json.load(open(f"{out}/smf.json"))
c.update(port=7879, self_base_url="https://127.0.0.1:7879", pfcp_bind_port=8807, metrics_bind_address="0.0.0.0:9566",
         state_name="i-smf", served_slices=serves("local"), served_tais=area("000001"))
json.dump(c, open(f"{out}/smf2.json", "w"), indent=1)
edit("smf.json", lambda c: c.update(quota_threshold_percent=50))
edit("easdf.json", lambda c: c.update(dns_servers=[dn], self_base_url="https://easdf:7841", advertised_ipv4="auto"))
# The network's DNS server: video.example is near only for the client subnet of the site.
open(f"{out}/dns.py", "w").write(f'''
import socket
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.bind(("0.0.0.0", 53))
while True:
    q, who = s.recvfrom(4096)
    end = q.index(0, 12) + 5
    at_site = bytes([0, 1, 24, 0, 198, 51, 100]) in q[end:]
    address = "{near}" if at_site else "{dn}"
    print(q[12:end - 5], at_site, who[0], flush=True)
    s.sendto(q[:2] + bytes([0x81, 0x80, 0, 1, 0, 1, 0, 0, 0, 0]) + q[12:end] +
             bytes([0xC0, 12, 0, 1, 0, 1, 0, 0, 0, 30, 0, 4]) + socket.inet_aton(address), who)
''')
# The phone's resolver, on its data session: the address, and how long it took.
open(f"{out}/ask.py", "w").write('''
import socket, sys, time
server, name, interface = sys.argv[1:]
s = socket.socket(socket.AF_INET, socket.SOCK_DGRAM); s.settimeout(5)
s.setsockopt(socket.SOL_SOCKET, socket.SO_BINDTODEVICE, interface.encode())
q = bytes([0x12, 0x34, 1, 0, 0, 1]) + bytes(6)
q += b"".join(bytes([len(p)]) + p.encode() for p in name.split(".")) + bytes([0, 0, 1, 0, 1])
then = time.time(); s.sendto(q, (server, 53)); a = s.recv(4096)
print(socket.inet_ntoa(a[-4:]), round((time.time() - then) * 1000))
''')
EOF
}
# shellcheck source=scripts/test/phone-in-containers.sh
. "$(dirname "$0")/phone-in-containers.sh"
trap 'docker rm -f "$id-upf2" "$id-easdf" "$id-local" >/dev/null 2>&1 || true; cleanup' EXIT

docker run -d --init --name "$id-upf2" --network "$id" \
    --cap-add NET_ADMIN --cap-add SYS_ADMIN --cap-add DAC_OVERRIDE --cap-add BPF --cap-add PERFMON \
    --security-opt apparmor=unconfined --device /dev/net/tun \
    -v "$home:$home:ro" -v "$build/nfs:$build/nfs:ro" -v "$build/libs:$build/libs:ro" -v "$out:/out" \
    "$image" sleep infinity >/dev/null
upf2=$(ip_of upf2)
docker run -d --init --name "$id-easdf" --network "$id" --network-alias easdf \
    -v "$home:$home:ro" -v "$build/nfs:$build/nfs:ro" -v "$build/libs:$build/libs:ro" -v "$out:/out" \
    "$image" sleep infinity >/dev/null
easdf=$(ip_of easdf)
# Their programs reach the NRF and the SMF at 127.0.0.1, the name in the lab's certificates.
cat > "$out/relay.py" <<EOF
import socket, sys, threading
def pump(a, b):
    try:
        while (d := a.recv(65536)): b.sendall(d)
    except OSError: pass
    finally: b.close()
def serve(port):
    s = socket.create_server(("127.0.0.1", port))
    while True:
        a, _ = s.accept(); b = socket.create_connection(("$core", port))
        for x, y in ((a, b), (b, a)): threading.Thread(target=pump, args=(x, y), daemon=True).start()
for port in (7777, 7879): threading.Thread(target=serve, args=(port,)).start()
EOF
for one in upf2 easdf; do docker exec -d "$id-$one" python3 /out/relay.py; done
python3 - "$out" "$upf2" <<'EOF'
import json, sys
out, address = sys.argv[1:]
c = json.load(open(f"{out}/upf.json"))
c.update(advertised_ipv4=address, served_tais=[{"plmnId": {"mcc": "999", "mnc": "70"}, "tac": "000001"}],
         served_slices=[{"sNssai": {"sst": 1, "sd": "000001"}, "dnns": ["internet"], "dnais": ["site-1"]}])
json.dump(c, open(f"{out}/upf2.json", "w"), indent=1)
EOF
docker exec -d -e UPF_CONFIG_FILE=/out/upf2.json "$id-upf2" sh -c "exec '$build/nfs/upf/upf' > /out/upf2.log 2>&1"
docker exec -d -e EASDF_CONFIG_FILE=/out/easdf.json "$id-easdf" sh -c "exec '$build/nfs/easdf/easdf' > /out/easdf.log 2>&1"
docker exec -d "$id-dn" sh -c 'exec python3 /out/dns.py > /out/dns.log 2>&1'
for nf in upf2 easdf; do wait_for 20 "$out/$nf.log" 'registered with NRF \(HTTP 20[01]\)'; done
start_nf nssf; wait_for 20 "$out/nssf.log" 'registered with NRF \(HTTP 20[01]\)'
docker exec -d -e SMF_CONFIG_FILE=/out/smf2.json "$id-core" sh -c "exec '$build/nfs/smf/smf' > /out/smf2.log 2>&1"
wait_for 20 "$out/smf2.log" 'registered with NRF \(HTTP 20[01]\)'
wait_for 30 "$out/smf2.log" "PFCP Sx Association established with UPF at $upf2 "
# The subscription allows it (TS 29.503 localOffloadingMngtInd).
docker exec "$id-pg" psql -q -v ON_ERROR_STOP=1 -U udr -h 127.0.0.1 -p 5437 -c "UPDATE udr_provisioned_data
    SET smf_sel_data = '{\"subscribedSnssaiInfos\": {\"1-000001\": {\"dnnInfos\": [{\"dnn\": \"internet\", \"localOffloadingMngtInd\": true}]}}}'
    WHERE ue_id = 'imsi-999700000000001'"

[ "$charging" = 0 ] || started=$(cdrs "SELECT NOW()")
docker exec "$id-dn" ip route add 10.45.0.0/16 via "$core"
docker run --rm --network "container:$id-easdf" --cap-add NET_ADMIN "$image" ip route add 10.45.0.0/16 via "$core"
docker exec "$id-local" ip route add 10.45.0.0/16 via "$upf2" # so an answer over the anchor is lost
for server in dn local; do
    docker exec "$id-$server" ip link set eth0 gso_max_segs 1
    docker exec "$id-$server" sh -c "iptables -A INPUT -s 10.45.0.0/16 && iptables -A OUTPUT -d 10.45.0.0/16"
    docker exec -d "$id-$server" iperf3 -s
done
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-gnb -c /out/gnb.yaml > /out/gnb.log 2>&1'
wait_for 20 "$out/gnb.log" 'NG Setup procedure is successful'
docker exec -d "$id-ran" sh -c 'exec /ransim/nr-ue -c /out/ue.yaml > /out/ue.log 2>&1'
wait_for 30 "$out/ue.log" 'TUN interface\[uesimtun0.*is up'
phone_ip() { docker exec "$id-ran" ip -4 -o addr show uesimtun0 | grep -oE '10\.45\.[0-9.]+' | head -1; }
ask() { docker exec "$id-ran" python3 /out/ask.py "$easdf" "$1" uesimtun0; }
wait_for 1 "$out/smf2.log" "traffic to 1 site\(s\) can leave at UPF $upf2"

echo "== a name of the network, and one of the site"
read -r address ms < <(ask www.example.org) || fail "no answer for www.example.org"
[ "$address" = "$dn" ] || fail "www.example.org is $address"
echo "www.example.org: the central server, after $ms ms"
[ "$(count "$out/smf2.log" 'looks for a server at site')" = 0 ] || fail "the SMF heard of a name that is not its business"
read -r address ms < <(ask cdn.video.example) || fail "no answer for cdn.video.example"
[ "$address" = "$near" ] || fail "cdn.video.example is $address, not the server at the site"
echo "cdn.video.example: the server at the site, after $ms ms with the new path"
[ "$ms" -lt 1500 ] || fail "the answer came only when the EASDF had waited in vain for the SMF"
docker exec "$id-ran" ping -c 5 -i 0.2 -W 2 -I uesimtun0 "$near" > "$out/ping-near.txt" || fail "no way to the near server"
grep -q ' 5 received' "$out/ping-near.txt" || fail "the first packets to the near server are lost"
docker exec "$id-ran" ping -c 3 -i 0.2 -W 2 -I uesimtun0 "$dn" > "$out/ping-central.txt" || fail "no way to the central server"
read -r address ms < <(ask cdn.video.example)
echo "the same again: $address after $ms ms"
[ "$address" = "$near" ] || fail "the second answer is $address"
[ "$(count "$out/smf2.log" 'looks for a server at site')" = 1 ] || fail "the EASDF reported more than once"

echo "== traffic with both servers"
for way in "" -R; do
    for server in "$dn" "$near"; do
        # shellcheck disable=SC2086
        docker exec "$id-ran" iperf3 -c "$server" -B "$(phone_ip)" -b 25M -n 4M $way > "$out/iperf-$server$way.txt" 2>&1 || fail "$server: iperf3"
    done
done
grep -hE 'receiver' "$out"/iperf-*.txt

echo "== the end of the session"
docker exec "$id-ran" /ransim/nr-cli imsi-999700000000001 -e 'ps-release 1' >/dev/null
seen() { docker exec "$id-$1" iptables -vnxL | awk '/10\.45\.0\.0/ {n += $2} END {print n + 0}'; }
if [ "$charging" = 1 ]; then
    wait_for 15 "$out/upf.log" 'reporting final usage'; wait_for 15 "$out/upf2.log" 'removed URR [0-9]+ of'
    central=$(sed -nE 's/.*reporting final usage: ([0-9]+) octets.*/\1/p' "$out/upf.log")
    at_site=$(sed -nE 's/.*removed URR [0-9]+ of .*final usage ([0-9]+) octets.*/\1/p' "$out/upf2.log")
    echo "near server: $(seen local) octets, UPF at the site: $at_site; central UPF: $central, its server $(seen dn) and DNS"
    [ "$at_site" = "$(seen local)" ] || fail "the UPF at the site did not count what the server saw"
    [ "$central" -ge "$(seen dn)" ] || fail "the central UPF counted too little"
    for _ in $(seq 50); do
        read -r charged < <(cdrs "SELECT COALESCE(SUM(used_total_volume), 0) FROM chf_cdr.cdr
            WHERE subscriber_identifier = 'imsi-999700000000001' AND recorded_at >= '$started' AND operation = 'Release'")
        [ "$charged" = "$((central + at_site))" ] && break
        sleep 0.2
    done
    echo "Release charging records: $charged octets"
    [ "$charged" = $((central + at_site)) ] || fail "charged is not what both UPFs counted"
fi
sleep 1
! grep -E 'smf: (PATCH|DELETE|the EASDF|no token for the EASDF)' "$out/smf.log" "$out/smf2.log" || fail "the EASDF refused something"
echo "PASS: the traffic leaves near the phone and the other SMF charges it  logs: $out"
