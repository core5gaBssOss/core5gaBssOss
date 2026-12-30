#!/bin/sh
# One server of the cluster. The servers know each other by address, and a pod that starts again has
# another one: it tells the others, by their names. Known ones only change the address that they have
# for it, also when all started again at once.
(
    until valkey-cli ping 2> /dev/null | grep -q PONG; do sleep 1; done
    # A new server knows nobody and is taken in by the job that makes the cluster.
    [ "$(valkey-cli cluster nodes | grep -c .)" -gt 1 ] || exit 0
    for try in 1 2 3 4 5 6; do
        for i in 1 2 3 4 5 6; do
            address="$(getent hosts "valkey-cluster-$i" | cut -d' ' -f1)"
            [ -z "$address" ] || valkey-cli cluster meet "$address" 6379 > /dev/null
        done
        sleep 5
    done
) &
exec valkey-server --cluster-enabled yes --cluster-config-file /data/nodes.conf --cluster-node-timeout 5000 \
    --appendonly yes --dir /data
