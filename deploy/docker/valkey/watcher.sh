#!/bin/sh
# ADR-1023: one of the three watchers (Sentinel). Two of them must agree that the primary is gone;
# then the replica takes over. A watcher keeps nothing: at its start it asks the servers which one
# is the primary now.
set -eu
password="$(cat /etc/valkey/watcher.password)"
primary=""
while [ -z "$primary" ]; do
    for server in valkey valkey-2; do
        address="$(timeout 2 getent hosts "$server" | cut -d' ' -f1)" || address=""
        [ -n "$address" ] || continue
        role="$(REDISCLI_AUTH="$password" timeout 2 valkey-cli -h "$address" --user watcher role 2> /dev/null | head -1)" || role=""
        if [ "$role" = master ]; then primary="$address"; break; fi
    done
    [ -n "$primary" ] || sleep 1
done
conf=/data/watcher.conf
cat > "$conf" << CONF
port 26379
dir /data
aclfile /etc/valkey/watcher.acl
sentinel sentinel-user watcher
sentinel sentinel-pass $password
sentinel monitor core $primary 6379 2
sentinel auth-user core watcher
sentinel auth-pass core $password
sentinel down-after-milliseconds core 3000
sentinel failover-timeout core 5000
CONF
chmod 600 "$conf"
chown valkey "$conf"
exec docker-entrypoint.sh valkey-sentinel "$conf"
