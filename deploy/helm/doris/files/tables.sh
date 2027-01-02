#!/bin/bash
# Makes the tables of the charging records, the features and the analytics data, and brings those that exist to this release
# (ADR-0892 key, ADR-1085 copies). May run again at any time.
#   tables.sh <host> <servers> <folder with the SQL files>
set -euo pipefail
host=$1 servers=$2 files=$3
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

for pair in chf_cdr:schema adrf_data:adrf-schema chf_features:features-schema; do
    sql -e "CREATE DATABASE IF NOT EXISTS ${pair%%:*}"
    sql "${pair%%:*}" < "$files/${pair#*:}.doris.sql"
    [ "$pair" != chf_cdr:schema ] || bash "$(dirname "$0")/migrate-cdr-key.sh" "$files/schema.doris.sql" \
        mariadb -h "$host" -P 9030 -u root --skip-ssl
done

# A table of an earlier release has one copy. Doris makes the others in the background.
copies=$((servers < 3 ? servers : 3))
for db in chf_cdr adrf_data chf_features; do
    for table in $(sql -N -e "SELECT table_name FROM information_schema.tables WHERE table_schema = '$db' AND engine = 'Doris'"); do
        made=$(sql -N -e "SHOW CREATE TABLE $db.$table")
        grep -q "location.default: $copies\"" <<<"$made" && continue
        echo "$db.$table: $copies copies from now on"
        # shellcheck disable=SC2016 # the names of Doris
        if grep -q 'dynamic_partition.enable" = "true"' <<<"$made"; then
            sql -e "ALTER TABLE $db.$table SET ('dynamic_partition.replication_num' = '$copies')"
        fi
        sql -e "ALTER TABLE $db.$table SET ('default.replication_allocation' = 'tag.location.default: $copies')"
        # Today and the coming days first: Doris takes no record for a day that has one copy of three.
        for day in $(sql -N -e "SHOW PARTITIONS FROM $db.$table" | cut -f2 | grep -xE 'p[0-9]{8}' | sort |
            awk -v today="p$(date -u +%Y%m%d)" '$1 >= today'); do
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
        if [ -n "$(sql -N -e "SHOW PARTITIONS FROM $db.$table")" ]; then
            sql -e "ALTER TABLE $db.$table MODIFY PARTITION (*) SET ('replication_allocation' = 'tag.location.default: $copies')"
        fi
    done
done
