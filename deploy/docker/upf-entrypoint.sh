#!/bin/sh
# UPF container entrypoint (ADR-0650): N6 for the lab.
#
# The UPF writes uplink T-PDUs to its TUN device upf-tun0 and reads downlink packets for UE
# addresses from it (ADR-0645, ADR-0647). For packets to leave and come back, the container needs:
#   1. a route for the UE address pool to upf-tun0, so replies reach the UPF's downlink;
#   2. IP forwarding (compose `sysctls: net.ipv4.ip_forward: 1`), so uplink packets are forwarded;
#   3. source NAT on egress, so the data network answers to the container's own address.
# upf-tun0 only exists once the UPF has started, so the route and the NAT rule are added after it
# appears. Without UPF_N6_UE_POOL the script execs the UPF unchanged (Helm, other deployments).
if [ -z "${UPF_N6_UE_POOL:-}" ]; then
    exec /build/upf "$@"
fi

/build/upf "$@" &
pid=$!
trap 'kill -TERM "$pid" 2>/dev/null' TERM INT

tries=0
while ! ip link show upf-tun0 >/dev/null 2>&1; do
    if ! kill -0 "$pid" 2>/dev/null; then
        wait "$pid"
        exit $?
    fi
    tries=$((tries + 1))
    if [ "$tries" -gt 300 ]; then
        echo "upf-n6: upf-tun0 did not appear within 30 s; no N6 route or NAT" >&2
        break
    fi
    sleep 0.1
done

if ip link show upf-tun0 >/dev/null 2>&1; then
    if ip route replace "$UPF_N6_UE_POOL" dev upf-tun0; then
        echo "upf-n6: $UPF_N6_UE_POOL routed to upf-tun0"
    else
        echo "upf-n6: could not route $UPF_N6_UE_POOL to upf-tun0" >&2
    fi
    if iptables -t nat -C POSTROUTING -s "$UPF_N6_UE_POOL" ! -o upf-tun0 -j MASQUERADE 2>/dev/null ||
        iptables -t nat -A POSTROUTING -s "$UPF_N6_UE_POOL" ! -o upf-tun0 -j MASQUERADE; then
        echo "upf-n6: source NAT for $UPF_N6_UE_POOL on egress"
    else
        echo "upf-n6: could not add the NAT rule for $UPF_N6_UE_POOL" >&2
    fi
    echo "upf-n6: net.ipv4.ip_forward=$(cat /proc/sys/net/ipv4/ip_forward)"
fi

# A signal interrupts `wait` before the UPF has stopped; wait again until it has, and exit with
# its status.
status=0
while kill -0 "$pid" 2>/dev/null; do
    wait "$pid"
    status=$?
done
exit "$status"
