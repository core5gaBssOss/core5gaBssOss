#!/usr/bin/env bash
# The upgrade test of gap OPS-01 as one command: upgrade the lab, go back, upgrade again. After each
# step a simulated phone sends data and must be charged for the exact octets, and nothing that was
# there before may be missing. The steps are those of docs/operations/lab-installation.md.
#
#   scripts/lab/upgrade-test.sh          from the folder the lab was started from
#   OLD=../core-old                      the folder of the old version (this is the default)
#   RANSIM=<dir>                         a UERANSIM build in another folder, as for `make lab-phone`
#
# The images of the new version must be there (make lab-build-fast). It deletes nothing. The folder has
# the new version's files, but the containers of the old one read their settings from this folder too: they
# are started with the old version's files, and then the new ones come back. After a failure, run it again: it goes on at the step that failed. The report, with the times, is in
# lab-backups/upgrade-test/.
set -euo pipefail
cd "$(dirname "$0")/../.."
: "${OLD:=../core-old}" "${WAIT:=10}"
export COMPOSE="${COMPOSE:-docker compose -f deploy/docker/docker-compose.yml -f deploy/docker/docker-compose.lab.yml}"
read -ra compose <<<"$COMPOSE"
mkdir -p lab-backups/upgrade-test; chmod 700 lab-backups lab-backups/upgrade-test
state=$PWD/lab-backups/upgrade-test
exec 9> "$state/lock"
flock -n 9 || { echo "The test is already running in another terminal."; exit 1; }
report="$state/report.txt"
current="the checks before the start"
say() { echo "$(date -u +%H:%M:%SZ) $1" | tee -a "$report"; }
fail() { say "FAIL: $1"; exit 1; }
finished() {
    local status=$?
    [ ! -e "$state/old-files" ] || new_files || true
    [ "$status" = 0 ] && return
    say "STOPPED in: $current"
    echo
    echo "Leave this terminal open. The cause is above; the report is $report"
    echo "To go on after the cause is gone: scripts/lab/upgrade-test.sh"
}
trap finished EXIT
trap 'exit 130' INT TERM

project=$("${compose[@]}" config --format json | python3 -c 'import json,sys; print(json.load(sys.stdin)["name"])')
lab=(--filter "label=com.docker.compose.project=$project")
container() { docker ps -aq "${lab[@]}" --filter "label=com.docker.compose.service=$1" | head -1; }

# Prices, top-ups, charging records and octets, of the time before the test began. One line.
facts() {
    local pg doris
    pg=$(docker exec "$(container postgres-chf)" psql -U postgres -d charging -At -F ' ' -c \
        "SELECT (SELECT count(*) FROM product_catalog.product_offering_price),
                (SELECT count(*) FROM balance_mgmt.topup_balance)") || return 1
    doris=$(docker exec "$(container doris)" mysql -h 127.0.0.1 -P 9030 -u root -N -e \
        "SELECT count(*), coalesce(sum(used_total_volume), 0) FROM chf_cdr.cdr
         WHERE recorded_at < '$(cat "$state/began")'" | tr '\t' ' ') || return 1
    echo "$pg $doris"
}

nothing_missing() {
    local before now i names=(prices top-ups "charging records" octets)
    read -ra before < "$state/facts"
    read -ra now <<<"$(facts)"
    [ "${#now[@]}" = 4 ] || fail "the databases gave no answer"
    for i in 0 1 2 3; do
        [ "${now[$i]}" -ge "${before[$i]}" ] || fail "${names[$i]}: ${before[$i]} before the test, ${now[$i]} now"
    done
    say "   nothing is missing: ${now[0]} prices, ${now[1]} top-ups, ${now[2]} records, ${now[3]} octets"
}

registered() {
    local i missing
    for i in $(seq 30); do
        make --no-print-directory lab-registered > "$state/registered.txt" 2>&1 && { say "   all registered"; return; }
        # This folder is the new version: the old one does not have all of its functions.
        missing=$(awk '/^NOT/ {print $NF}' "$state/registered.txt" | while read -r service; do
            [ -z "$(container "$service")" ] || echo "NOT registered  $service"; done)
        [ -z "$missing" ] && grep -q '^registered' "$state/registered.txt" && { say "   all registered that this version has"; return; }
        sleep "$WAIT"
    done
    echo "$missing" | tee -a "$report"
    fail "not every network function registered in $((30 * WAIT)) seconds"
}

# Right after a start the first call can come too early, so there are three attempts; the report says
# which one passed.
phone() {
    local i
    for i in 1 2 3; do
        if make --no-print-directory lab-phone 2>&1 | tee "$state/phone.txt"; then
            say "   phone, attempt $i: $(grep '^PASS' "$state/phone.txt")"; return
        fi
        say "   phone, attempt $i: $(grep '^FAIL' "$state/phone.txt" || tail -n 1 "$state/phone.txt")"
        sleep "$WAIT"
    done
    fail "the phone test did not pass"
}

# Starts the containers that are there, not `make lab-up`: that would start the new version. A program
# that ends because another one is not there yet is started again.
ensure_running() {
    local service down="" i ids
    for service in postgres-chf doris valkey nrf amf smf upf chf; do
        [ "$(docker inspect -f '{{.State.Running}}' "$(container "$service")")" = true ] || down="$down $service"
    done
    [ -n "$down" ] || return 0
    say "   not running:$down"
    start_all
}

start_all() {
    local i ids
    say "   starting the containers of the lab"
    mapfile -t ids < <(docker ps -aq "${lab[@]}")
    docker start "${ids[@]}" >/dev/null || true
    for i in 1 2 3 4 5 6; do
        sleep "$WAIT"
        mapfile -t ids < <(docker ps -a "${lab[@]}" --filter status=exited --format '{{.ID}} {{.Status}}' |
            awk '$3 != "(0)" {print $1}')
        [ "${#ids[@]}" -gt 0 ] || return 0
        docker start "${ids[@]}" >/dev/null || true
    done
    fail "these do not stay up: $(docker ps -a "${lab[@]}" --filter status=exited --format '{{.Names}} {{.Status}}' |
        grep -v 'Exited (0)' | xargs)"
}

# What the containers read from this folder. Not scripts/lab: this script is running.
mounted=(config deploy/db deploy/docker deploy/keycloak nfs scripts ':!scripts/lab')
new_files() {
    local old path
    old=$(git -C "$OLD" rev-parse HEAD)
    git restore --worktree -- "${mounted[@]}"
    # What only the old version has was put here by old_files.
    git diff --name-only --no-renames --diff-filter=D "$old" HEAD -- "${mounted[@]}" | while IFS= read -r path; do
        rm -f -- "$path"
    done
    rm -f "$state/old-files"
}
old_files() {
    local old
    old=$(git -C "$OLD" rev-parse HEAD)
    git cat-file -e "$old^{commit}" 2>/dev/null || git fetch -q "$OLD" HEAD
    touch "$state/old-files"
    git restore --worktree --source="$old" -- "${mounted[@]}"
}

# Also when the lab runs: a container that was started after the checkout has read the new files.
start_old() {
    local ids
    mapfile -t ids < <(docker ps "${lab[@]}" --format '{{.ID}} {{.Label "com.docker.compose.service"}}' |
        awk '$2 !~ /^(postgres-|doris$|valkey|kafka-[0-9])/ {print $1}')
    [ "${#ids[@]}" = 0 ] || docker stop -t 30 "${ids[@]}" >/dev/null
    old_files
    start_all
    registered
    new_files
    phone
    # Doris's own clock: the records carry its time.
    docker exec "$(container doris)" mysql -h 127.0.0.1 -P 9030 -u root -N -e 'SELECT now()' > "$state/began"
    [ -s "$state/began" ] || fail "Doris gave no answer"
    facts > "$state/facts"
}

upgrade() {
    local status=0
    if [ -s "$state/$1.tag" ]; then
        # The old images are kept and the new version was being started. A second lab-upgrade would
        # keep the new images as the old ones.
        make --no-print-directory lab-up
        return
    fi
    make --no-print-directory lab-upgrade 2>&1 | tee "$state/$1.txt" || status=$?
    sed -n 's/.*rollback: make lab-rollback .*TAG=\([0-9a-z]*\)$/\1/p' "$state/$1.txt" > "$state/$1.tag"
    [ "$status" = 0 ] || fail "make lab-upgrade ended with an error"
    [ -s "$state/$1.tag" ] || fail "lab-upgrade printed no TAG"
    say "   way back: TAG=$(cat "$state/$1.tag")"
}

go_back() {
    ensure_running
    make --no-print-directory lab-rollback FROM="$OLD" TAG="$(cat "$state/upgrade-1.tag")" 2>&1 | tee "$state/rollback.txt"
}

check() { registered; phone; nothing_missing; }

# What is changed while the old version runs again must be there after the second upgrade. The subscriber
# database can be on a server of its own (before v0.5.0). The mark is a comment on one of its tables.
subscriber_sql() {
    local id user
    id=$(container postgres-udr); [ -n "$id" ] || id=$(container postgres-chf)
    user=$(docker exec "$id" sh -c 'echo "${POSTGRES_USER:-postgres}"')
    docker exec "$id" psql -U "$user" -d udr -At -v ON_ERROR_STOP=1 -c "$1"
}
check_old() {
    local table
    check
    table=$(subscriber_sql "SELECT min(tablename) FROM pg_tables WHERE schemaname = 'public'")
    echo "$table" > "$state/marked"
    subscriber_sql "COMMENT ON TABLE public.$table IS 'upgrade-test $(cat "$state/began")'" >/dev/null
}
check_last() {
    check
    [ "$(subscriber_sql "SELECT obj_description('public.$(cat "$state/marked")'::regclass)")" = "upgrade-test $(cat "$state/began")" ] ||
        fail "a change made while the old version ran again is lost"
    say "   a change made while the old version ran again is there"
}

run() { # name, what it is, command
    local name="$1" began=$SECONDS
    current="$2"
    [ -e "$state/$name.done" ] && { echo "done before: $2"; return; }
    say "== $2"
    "${@:3}"
    say "   took $((SECONDS - began)) seconds"
    touch "$state/$name.done"
}

# A run that was killed can have left the old version's files.
[ ! -e "$state/old-files" ] || new_files
git diff --quiet -- "${mounted[@]}" ||
    fail "changed files in this folder, which the test would overwrite: $(git diff --name-only -- "${mounted[@]}" | head -5 | xargs)"
[ -n "$(container nrf)" ] || fail "no lab of project '$project' on this machine"
[ -f "$OLD/deploy/docker/docker-compose.lab.yml" ] || fail "$OLD is not the folder of the old version; set OLD"
[ -x "${RANSIM:-simulators/ransim/vendor/UERANSIM/build}/nr-ue" ] ||
    fail "no UERANSIM: run simulators/ransim/fetch-and-build.sh first, or set RANSIM"
missing=$(for image in $("${compose[@]}" config --images | sort -u | grep "^$project-"); do
    docker image inspect "$image" >/dev/null 2>&1 || echo "$image"; done)
[ -z "$missing" ] || fail "images of the new version are missing, run make lab-build-fast first: $(xargs <<<"$missing")"

say "new version $(git rev-parse --short=8 HEAD), old version $(git -C "$OLD" rev-parse --short=8 HEAD), $(nproc) threads"
run start "1 of 4: the old version runs and charges" start_old
run upgrade-1 "2 of 4: upgrade" upgrade upgrade-1
run check-1 "2 of 4: check the new version" check
run rollback "3 of 4: rollback to the old version" go_back
run check-2 "3 of 4: check the old version" check_old
run upgrade-2 "4 of 4: upgrade again" upgrade upgrade-2
run check-3 "4 of 4: check the new version" check_last
say "PASS: upgrade, rollback and upgrade again, with a phone and the data checked after each"
echo "The report: $report"
