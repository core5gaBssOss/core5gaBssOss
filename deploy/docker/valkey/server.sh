#!/bin/sh
# ADR-1023: one server of the shared Valkey: server.sh <the other server>. Without a configuration on
# its volume `valkey` begins as the primary and `valkey-2` as its replica.
#
# The servers know each other by address, not by name: looking up the name of a server that is gone
# takes seconds, and that would hold up the watchers. An address can change when a container starts
# again, so the roles are found out here at every start.
set -eu
other="$1"
conf=/data/valkey.conf
own="$(hostname -i | cut -d' ' -f1)"
password="$(cat /etc/valkey/watcher.password)"

replica=no
if [ -f "$conf" ]; then
    if grep -qE '^(replicaof|slaveof) ' "$conf"; then replica=yes; fi
elif [ "$(hostname)" != valkey ]; then
    replica=yes
fi
# Did the watchers make the other one the primary meanwhile?
for watcher in valkey-watch-1 valkey-watch-2 valkey-watch-3; do
    primary="$(REDISCLI_AUTH="$password" timeout 2 valkey-cli -h "$watcher" -p 26379 --user watcher \
        sentinel get-primary-addr-by-name core 2> /dev/null | head -1)" || primary=""
    case "$primary" in
        "" | *[!0-9.]*) continue ;;
        "$own") replica=no ;;
        *) if REDISCLI_AUTH="$password" timeout 2 valkey-cli -h "$primary" --user watcher ping 2> /dev/null | grep -q PONG; then
            replica=yes
        fi ;;
    esac
    break
done

touch "$conf"
grep -vE '^(aclfile|masteruser|masterauth|primaryuser|primaryauth|replicaof|slaveof|replica-announce-ip|appendonly|appendfsync|dir) ' "$conf" > "$conf.new" || true
{
    echo "dir /data"
    # ADR-0873: on disk, at most one second behind.
    echo "appendonly yes"
    echo "appendfsync everysec"
    echo "aclfile /etc/valkey/users.acl"
    echo "primaryuser replica"
    echo "primaryauth $(cat /etc/valkey/replica.password)"
    echo "replica-announce-ip $own"
    if [ "$replica" = yes ]; then echo "replicaof $other 6379"; fi
} >> "$conf.new"
mv "$conf.new" "$conf"
chmod 600 "$conf"
chown valkey "$conf"
echo "$(hostname): replica=$replica"
exec docker-entrypoint.sh valkey-server "$conf"
