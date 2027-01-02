#!/bin/bash
# Makes the tables of the charging records, the features and the analytics data, and brings those that exist to this release
# (ADR-0892 key, ADR-1085 copies). May run again at any time.
#   tables.sh <host> <servers> <folder with the SQL files>
set -euo pipefail
host=$1 servers=$2 files=$3
# Nothing of this may be skipped. What fails is tried again from the beginning: each step finds what is done already.
if [ -z "${DORIS_TABLES_TRY:-}" ]; then
    for try in 1 2 3 4 5; do
        DORIS_TABLES_TRY=$try bash "$0" "$@" && exit 0
        echo "try $try of 5 failed" >&2
        sleep 10
    done
    exit 1
fi
sql() { mariadb -h "$host" -P 9030 -u root --skip-ssl "$@"; }

# A frontend answers before its backends do, and a backend tells its disk later still; until then no table can be made.
for _ in $(seq 1 200); do
    ready=$(sql -e 'SHOW BACKENDS\G' 2>/dev/null |
        awk '/^ *Alive:/ {a = $2} /^ *TotalCapacity:/ && a == "true" && $3 ~ /^[GT]B$/ && $2 > 0 {n++} END {print n + 0}') || true
    [ "$ready" -ge "$servers" ] && break
    sleep 2
done
[ "$ready" -ge "$servers" ] || { echo "only $ready of $servers servers of Doris are ready" >&2; exit 1; }

# Each frontend shows what another one has just stored.
sql -e 'SET GLOBAL enable_strong_consistency_read = true'

copies=$((servers < 3 ? servers : 3))
# A table of an earlier release has one copy. Doris makes the others in the background.
set_copies() {
    for db in chf_cdr adrf_data chf_features; do
        tables=$(sql -N -e "SELECT table_name FROM information_schema.tables WHERE table_schema = '$db' AND engine = 'Doris'")
        for table in $tables; do
            made=$(sql -N -e "SHOW CREATE TABLE $db.$table")
            grep -q "location.default: $copies\"" <<<"$made" && continue
            echo "$db.$table: $copies copies from now on"
            # shellcheck disable=SC2016 # the names of Doris
            if grep -q 'dynamic_partition.enable" = "true"' <<<"$made"; then
                sql -e "ALTER TABLE $db.$table SET ('dynamic_partition.replication_num' = '$copies')"
            fi
            sql -e "ALTER TABLE $db.$table SET ('default.replication_allocation' = 'tag.location.default: $copies')"
            # Today and the coming days first: Doris takes no record for a day that has one copy of three.
            partitions=$(sql -N -e "SHOW PARTITIONS FROM $db.$table")
            # shellcheck disable=SC2013 # a name of a partition is one word
            for day in $(cut -f2 <<<"$partitions" | sort | awk -v today="p$(date -u +%Y%m%d)" '/^p[0-9]{8}$/ && $1 >= today'); do
                sql -e "ALTER TABLE $db.$table MODIFY PARTITION ($day) SET ('replication_allocation' = 'tag.location.default: $copies')"
                sql -e "ADMIN REPAIR TABLE $db.$table PARTITION ($day)"
                parts=$(sql -N -e "SHOW PARTITIONS FROM $db.$table WHERE PartitionName = '$day'" | cut -f9)
                for _ in $(seq 1 150); do
                    made=$(sql -N -e "SHOW TABLETS FROM $db.$table PARTITION ($day)" | grep -c NORMAL || true)
                    [ "$made" -ge $((parts * copies)) ] && break
                    sleep 2
                done
                echo "$db.$table: $day has $made of $((parts * copies)) parts"
            done
            if [ -n "$partitions" ]; then
                sql -e "ALTER TABLE $db.$table MODIFY PARTITION (*) SET ('replication_allocation' = 'tag.location.default: $copies')"
            fi
        done
    done
}

# With less servers than before, the copies on those that are gone are forgotten first: no table can be changed while Doris
# waits for them.
if [ "$servers" -lt 3 ]; then
    set_copies
    for _ in $(seq 1 150); do
        health=$(sql -N -e "SHOW PROC '/cluster_health/tablet_health'" | awk '$1 == "Total" {print $3 - $4}')
        [ "$health" = 0 ] && break
        sleep 2
    done
fi

made_for=$(mktemp) # the SQL with as many copies as there are servers
trap 'rm -f "$made_for"' EXIT
for pair in chf_cdr:schema adrf_data:adrf-schema chf_features:features-schema; do
    sql -e "CREATE DATABASE IF NOT EXISTS ${pair%%:*}"
    sed "s/\"replication_num\" = \"3\"/\"replication_num\" = \"$copies\"/" "$files/${pair#*:}.doris.sql" > "$made_for"
    sql "${pair%%:*}" < "$made_for"
    [ "$pair" != chf_cdr:schema ] || bash "$(dirname "$0")/migrate-cdr-key.sh" "$made_for" \
        mariadb -h "$host" -P 9030 -u root --skip-ssl
done

set_copies
