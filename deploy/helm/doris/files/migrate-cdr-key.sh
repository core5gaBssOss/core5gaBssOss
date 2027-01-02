#!/usr/bin/env bash
# ADR-0892: gives an existing CDR table the key with rating_group (nfs/chf/schema.doris.sql). Does nothing
# when the table has it already, so it can run at every start.
#
#   deploy/db/doris/migrate-cdr-key.sh <schema.doris.sql> <MySQL client and its options ...>
#   e.g. migrate-cdr-key.sh nfs/chf/schema.doris.sql mysql -h127.0.0.1 -P9030 -uroot
#
# It copies the records day by day into a new table, compares each day, and then exchanges the two. The
# old table stays as cdr_before_adr0892 until a person drops it, so the disk needs room for both. It can
# be stopped and started again at any point.
set -euo pipefail
schema=$1; shift
client=("$@") db="${CDR_DATABASE:-chf_cdr}" new=cdr_with_rating_group_key old=cdr_before_adr0892
sql() { "${client[@]}" -N -B "$db" -e "$1" < /dev/null; }
# Without an answer the script ends: a Doris that is out of memory must not look like a table without the key.
count() { # into the variable number
    number=$(sql "SELECT COUNT(*) FROM $1") && [ -n "$number" ] || { echo "cdr key: Doris does not answer, nothing is changed" >&2; exit 1; }
}
has_key() { # table: is rating_group a key column?
    count "information_schema.columns WHERE table_schema = '$db' AND table_name = '$1'
        AND column_name = 'rating_group' AND column_key <> ''"
    [ "$number" = 1 ]
}
exists() {
    count "information_schema.tables WHERE table_schema = '$db' AND table_name = '$1'"
    [ "$number" = 1 ]
}
days() { sql "SELECT recorded_date, COUNT(*) FROM $1 GROUP BY 1 ORDER BY 1"; }

# Copies each day of table $1 that table $2 does not have in full.
copy() {
    local day rows have columns part parts list
    list=$(days "$1")
    columns=$(sql "SELECT GROUP_CONCAT(column_name ORDER BY ordinal_position SEPARATOR ', ')
        FROM information_schema.columns WHERE table_schema = '$db' AND table_name = '$1'")
    while read -r day rows; do
        [ -n "$day" ] || continue
        have=$(sql "SELECT COUNT(*) FROM $2 WHERE recorded_date = '$day'")
        [ "$have" -ge "$rows" ] && continue
        echo "cdr key: $day, $rows records"
        parts=$((rows / 2000000 + 1)) # so that a large day does not need more memory than Doris has
        for ((part = 0; part < parts; part++)); do
            sql "INSERT INTO $2 ($columns) SELECT $columns FROM $1 WHERE recorded_date = '$day'
                AND MOD(ABS(MURMUR_HASH3_32(subscriber_identifier)), $parts) = $part"
        done
        have=$(sql "SELECT COUNT(*) FROM $2 WHERE recorded_date = '$day'")
        [ "$have" -ge "$rows" ] || { echo "cdr key: $day has $have of $rows records in the new table, stopped" >&2; exit 1; }
    done <<<"$list"
}

# After the exchange the old table still has the name of the new one: what a CHF wrote while the days were
# copied comes over, and the last rename says that it is done. Never twice: the CHF may delete old days.
finish() {
    copy "$new" cdr
    sql "ALTER TABLE $new RENAME $old"
    echo "cdr key: done, $(sql "SELECT COUNT(*) FROM cdr") records. The old table is $db.$old; drop it when you no longer need it."
}

if has_key cdr; then
    if exists "$new" && ! has_key "$new"; then finish; fi
    exit 0
fi
if [ -n "$(sql "SHOW ROUTINE LOAD FOR cdr_from_event_bus" 2>/dev/null)" ]; then
    echo "cdr key: the load job cdr_from_event_bus belongs to the old table. Run STOP ROUTINE LOAD FOR" \
        "cdr_from_event_bus, then this script, then nfs/chf/routine_load.doris.sql again." >&2
    exit 1
fi
exists cdr || { echo "cdr key: there is no table cdr" >&2; exit 1; }
echo "cdr key: rating_group becomes part of the key"
sed "s/^CREATE TABLE IF NOT EXISTS cdr (/CREATE TABLE IF NOT EXISTS $new (/; s/^ALTER TABLE cdr SET/ALTER TABLE $new SET/" "$schema" | "${client[@]}" "$db"
has_key "$new" || { echo "cdr key: $schema does not make the new table" >&2; exit 1; }
copy cdr "$new"
sql "ALTER TABLE cdr REPLACE WITH TABLE $new PROPERTIES ('swap' = 'true')"
finish
