#!/bin/sh
# ADR-1030: is this watcher of use? In Kubernetes a server that starts again has another address. When
# both do so at once, the watchers would look for the primary at the old address for ever. So a watcher
# starts again (and asks the servers by name) when its primary does not answer but a server says that it
# is the primary. Not when there is none: then only the watchers know enough to make one.
password="$(cat /etc/valkey/watcher.password)"
export REDISCLI_AUTH="$password"
primary="$(timeout 1 valkey-cli -p 26379 --user watcher sentinel get-primary-addr-by-name core 2> /dev/null | head -1)"
[ -n "$primary" ] || exit 1
timeout 1 valkey-cli -h "$primary" --user watcher ping 2> /dev/null | grep -q PONG && exit 0
for server in valkey valkey-2; do
    [ "$(timeout 1 valkey-cli -h "$server" --user watcher role 2> /dev/null | head -1)" != master ] || exit 1
done
