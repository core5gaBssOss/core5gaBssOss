#!/bin/sh
# ADR-1023: one server of the shared Valkey: server.sh <the other server>. Without a configuration on
# its volume `valkey` begins as the primary and `valkey-2` as its replica.
#
# The servers know each other by address, not by name: looking up the name of a server that is gone
# takes seconds, and that would hold up the watchers. An address can change when a container starts
# again, so the roles are found out here at every start.
set -eu
other="$1"
name="${SERVER_NAME:-$(hostname)}" # a pod in Kubernetes cannot choose its host name
conf=/data/valkey.conf
own="$(hostname -i | cut -d' ' -f1)"
password="$(cat /etc/valkey/watcher.password)"

named=""
replica=no
if [ -f "$conf" ]; then
    if grep -qE '^(replicaof|slaveof) ' "$conf"; then replica=yes; fi
elif [ "$name" != valkey ]; then
    replica=yes
fi
role_of() { REDISCLI_AUTH="$password" timeout 2 valkey-cli -h "$1" --user watcher role 2> /dev/null | head -1; }

# Did the watchers make the other one the primary meanwhile? They may be about to: when the primary
# that they name does not answer (it may be this server at its address of before), wait for them, else
# there would be two. Without a decision in time, both servers were gone, and the roles stay.
for try in $(seq 15); do
    named=""
    for watcher in valkey-watch-1 valkey-watch-2 valkey-watch-3; do
        primary="$(REDISCLI_AUTH="$password" timeout 2 valkey-cli -h "$watcher" -p 26379 --user watcher \
            sentinel get-primary-addr-by-name core 2> /dev/null | head -1)" || primary=""
        case "$primary" in "" | *[!0-9.]*) continue ;; esac
        named="$primary"
        break
    done
    [ -n "$named" ] || break # no watchers yet
    if [ "$named" = "$own" ]; then replica=no; break; fi
    if [ -n "$(role_of "$named")" ]; then replica=yes; break; fi
    [ "$try" = 1 ] && echo "$name: the primary $named does not answer, waiting for the watchers"
    sleep 1
done
# Both can believe that they are the primary when they failed one soon after the other.
if [ "$replica" = no ] && [ "$named" != "$own" ]; then
    [ "$name" = valkey ] || sleep 3
    if [ "$(role_of "$other")" = master ]; then replica=yes; fi
fi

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
echo "$name: replica=$replica"
exec docker-entrypoint.sh valkey-server "$conf"
