#!/usr/bin/env bash
# One server of the charging records (ADR-1085): a frontend (FE: SQL and the catalogue) and a backend (BE: the rows) of
# Apache Doris in one container. The servers know each other by name, because an address changes when a container is made
# again; the start script of the image registers addresses, and forces one copy.
#   DORIS_SERVERS    all servers, separated by spaces; the first one begins the cluster. Only itself: it goes on alone with
#                    what it has, and forgets the others. That is for the way back to an earlier release, and for the day
#                    on which the two others are lost
#   FE_HEAP, BE_MEMORY    memory of the two parts
set -Eeuo pipefail
set -m # each part has a process group: its start script stays in front of the program

home=/opt/apache-doris
me=$(hostname -f)
read -ra servers <<<"${DORIS_SERVERS:?}"
say() { echo "doris-server $me: $*"; }

ask() { # <server> <SQL>
    mysql -h "$1" -P "${query_port:-9030}" -u root --connect-timeout=3 -N -e "$2" 2>/dev/null
}
knows() { # <server> <FRONTENDS | BACKENDS>: is this server one of them?
    grep -qxF "$me" <<<"$(ask "$1" "SHOW $2" | cut -f2)"
}
# A server of this cluster that knows who leads.
living() {
    local s
    for s in "${servers[@]}"; do
        if [ "$s" != "$me" ] && ask "$s" 'SHOW FRONTENDS' | awk -v s="$s" '$2 == s {named = 1} $9 == "true" {led = 1} END {exit !(named && led)}'; then
            echo "$s"
            return 0
        fi
    done
    return 1
}
setting() { # <file> <name> <value>
    sed -i "/^ *$2 *=/d" "$1"
    printf '%s = %s\n' "$2" "$3" >> "$1"
}

address=$(getent ahostsv4 "$me" | awk '{print $1; exit}')
fe=$home/fe/conf/fe.conf
be=$home/be/conf/be.conf
sed -i -E "/^JAVA_OPTS_FOR_JDK_17/{s/-Xmx[0-9]+[mg]/-Xmx${FE_HEAP:-2048m}/;s/-Xms[0-9]+[mg]/-Xms${FE_HEAP:-2048m}/}" "$fe"
setting "$fe" enable_fqdn_mode true
setting "$fe" priority_networks "$address/32"
sed -i '/^ *\(force_olap_table_replication_num\|disable_balance\) *=/d' "$fe"
setting "$be" priority_networks "$address/32"
# Copies are made again in minutes, not hours: 400 days make 14,000 small parts.
setting "$fe" schedule_slot_num_per_hdd_path 16
setting "$fe" schedule_slot_num_per_ssd_path 16
setting "$be" clone_worker_count 8
setting "$be" mem_limit "${BE_MEMORY:-40%}"

fe_pid='' be_pid=''
stop() { # <process group>, and waits for its end
    kill -TERM -- "-$1" 2>/dev/null || true
    while kill -0 -- "-$1" 2>/dev/null; do
        sleep 0.2
    done
}
finish() { # the backend first, so that it does not report to a frontend that goes
    trap - TERM INT
    for p in $be_pid $fe_pid; do
        stop "$p"
    done
    exit "${1:-0}"
}
trap finish TERM INT

meta=$home/fe/doris-meta
# Two cases need the catalogue without a majority: the only server of a release before ADR-1085, which knows itself as
# 127.0.0.1 and gets its name, and a server that goes on alone. The records stay where they are.
if [ -d "$meta/bdb" ] && { [ ! -e "$meta/named" ] || { [ "${#servers[@]}" = 1 ] && [ ! -e "$meta/alone" ]; }; }; then
    say "taking the catalogue over"
    setting "$fe" query_port 9031 # nobody is to use it, or join it, meanwhile
    "$home/fe/bin/start_fe.sh" --metadata_failure_recovery --console &
    fe_pid=$!
    here() { query_port=9031 ask 127.0.0.1 "$1"; }
    until [[ $(here 'SHOW FRONTENDS' | cut -f9) == *true* ]]; do
        kill -0 "$fe_pid" || finish 1
        sleep 2
    done
    for part in FRONTEND:9010 BACKEND:9050; do
        for host in $(here "SHOW ${part%:*}S" | cut -f2); do
            if [ "$host" = 127.0.0.1 ]; then
                here "ALTER SYSTEM MODIFY ${part%:*} '127.0.0.1:${part#*:}' HOSTNAME '$me'"
            elif [ "$host" != "$me" ] && [ "${#servers[@]}" = 1 ]; then
                say "forgetting $host (${part%:*})"
                if [ "${part%:*}" = BACKEND ]; then
                    here "ALTER SYSTEM DROPP BACKEND '$host:9050'"
                else
                    here "ALTER SYSTEM DROP FOLLOWER '$host:9010'"
                fi
            fi
        done
    done
    stop "$fe_pid"
    setting "$fe" query_port 9030
    touch "$meta/named"
fi
if [ "${#servers[@]}" = 1 ]; then touch "$meta/alone" 2>/dev/null || true; else rm -f "$meta/alone"; fi
if [ ! -d "$meta/bdb" ] && ! helper=$(living) && [ "$me" != "${servers[0]}" ]; then
    say "waiting for the first server"
    until helper=$(living); do sleep 2; done
fi
if [ ! -d "$meta/bdb" ] && [ -n "${helper:-}" ]; then
    say "joining through $helper"
    until knows "$helper" FRONTENDS; do
        ask "$helper" "ALTER SYSTEM ADD FOLLOWER '$me:9010'" || sleep 2
    done
    "$home/fe/bin/start_fe.sh" --helper "$helper:9010" --console &
else
    say "starting with its own catalogue"
    "$home/fe/bin/start_fe.sh" --console &
fi
fe_pid=$!

(
    until knows "$me" FRONTENDS; do sleep 2; done
    touch "$meta/named"
    until knows "$me" BACKENDS; do
        ask "$me" "ALTER SYSTEM ADD BACKEND '$me:9050'" || sleep 2
    done
    say "the backend is registered"
) &
"$home/be/bin/start_be.sh" --console &
be_pid=$!

wait -n "$fe_pid" "$be_pid" || true # the whole server starts again when one part ends
say "a part has ended"
finish 1
