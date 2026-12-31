#!/usr/bin/env bash
# ADR-1034: a database without traffic for more than a week gets its daily partitions, and one where rows
# went into the DEFAULT partition is put in order by the migration, with all its rows.
#
#   scripts/test/partitions-after-a-pause.sh        needs Docker; makes and removes its own container
set -euo pipefail
cd "$(dirname "$0")/../.."
name="partitions-test-$$"
image="${POSTGRES_CHF_IMAGE:-$(docker build -q -f deploy/docker/postgres-chf.Dockerfile .)}"
trap 'docker rm -f -v "$name" > /dev/null 2>&1' EXIT
docker run -d --name "$name" --entrypoint docker-entrypoint.sh -e POSTGRES_HOST_AUTH_METHOD=trust -e POSTGRES_DB=charging \
    "$image" postgres > /dev/null
sql() { docker exec -i "$name" psql -q -v ON_ERROR_STOP=1 -h 127.0.0.1 -U postgres -d charging -At "$@"; }
for _ in $(seq 60); do sql -c 'SELECT 1' > /dev/null 2>&1 && break; sleep 1; done
wrong=0
is() { if [ "$2" = "$3" ]; then echo "ok    $1"; else echo "FAIL  $1: $2, expected $3"; wrong=1; fi; }

last=75-partitions-after-a-pause.sql
for file in deploy/db/charging/*.sql; do
    [ "$(basename "$file")" = "$last" ] && break
    sql < "$file" > /dev/null 2> /tmp/"$name".log || { cat /tmp/"$name".log; exit 1; }
done
rm -f /tmp/"$name".log
table=balance_mgmt.adjust_balance
# As after a pause: the newest partition is that of yesterday.
pause() {
    sql -c "DO \$\$ DECLARE t text; BEGIN FOR t IN SELECT inhrelid::regclass FROM pg_inherits WHERE inhparent = '$table'::regclass
        AND inhrelid::regclass::text ~ '_p[0-9]{8}\$' AND right(inhrelid::regclass::text, 8) >= to_char(now(), 'YYYYMMDD')
        LOOP EXECUTE 'DROP TABLE ' || t; END LOOP; END \$\$"
}
partitions() { sql -c "SELECT count(*) FROM pg_inherits WHERE inhparent = '$table'::regclass AND right(inhrelid::regclass::text, 8) >= to_char(now(), 'YYYYMMDD') AND inhrelid::regclass::text !~ 'default'"; }

pause
sql -c "INSERT INTO $table (id) SELECT 'row-' || g FROM generate_series(1, 1000) g"
sql -c "CALL partman.run_maintenance_proc()" 2> /dev/null
is "before: the rows are in the DEFAULT partition" "$(sql -c "SELECT count(*) FROM ${table}_default")" 1000
is "before: no new partition" "$(partitions)" 0
{ echo 'BEGIN;'; cat "deploy/db/charging/$last"; echo 'COMMIT;'; } | sql 2> /dev/null
is "the migration leaves none there" "$(sql -c "SELECT count(*) FROM ${table}_default")" 0
is "and loses none" "$(sql -c "SELECT count(*), count(DISTINCT id) FROM $table")" "1000|1000"
sql -c "CALL partman.run_maintenance_proc()" 2> /dev/null
is "today and seven days ahead have a partition" "$(partitions)" 8
{ echo 'BEGIN;'; cat "deploy/db/charging/$last"; echo 'COMMIT;'; } | sql 2> /dev/null
is "the migration can run again" "$(sql -c "SELECT count(*) FROM $table")" 1000

sql -c "DELETE FROM $table"
pause
sql -c "CALL partman.run_maintenance_proc()" 2> /dev/null
is "after a pause without rows: the partitions are there" "$(partitions)" 8
exit "$wrong"
