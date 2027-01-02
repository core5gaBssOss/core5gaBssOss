#!/usr/bin/env bash
# Upgrade the compose lab to this source tree, and go back (ADR-0874, gap OPS-01).
#
#   scripts/lab/upgrade.sh backup              only write a backup
#   scripts/lab/upgrade.sh images              only keep the images in use
#   scripts/lab/upgrade.sh upgrade             backup, keep the old images, start this version
#   scripts/lab/upgrade.sh rollback <old tree> start the kept images with the old version's files
#
# Run it through `make lab-upgrade` / `make lab-rollback FROM=<old tree>`, in the folder the lab was
# started from: certs/ and the volumes belong to it. COMPOSE names the compose files, and the
# project if it is not the default one. Phones lose their connection meanwhile and register again.
#
# What it takes care of:
#   - the PostgreSQL databases are dumped, and the files of Doris and Valkey copied, into
#     lab-backups/<time>/;
#   - before v0.4.0 Doris and Valkey had no volume: their files are copied into the new volumes. Else
#     the charging records and the open charging sessions would go with the old containers;
#   - the images in use are kept as 5gc-rollback/<service>:<time>, whatever their name was. A build of
#     the new version can delete them while the containers use them (Docker with the containerd image
#     store): then an image is made from the container, or from its files when the layers are gone too;
#   - a rollback keeps the data. Migrations only add (docs/operations/lab-installation.md), so the old
#     version works on the new schema, and it gets the volumes that its own files do not name.
set -euo pipefail
cd "$(dirname "$0")/../.."
root=$PWD
: "${COMPOSE:=docker compose -f deploy/docker/docker-compose.yml -f deploy/docker/docker-compose.lab.yml}"
read -ra compose <<<"$COMPOSE"
fail() { echo "upgrade: $1" >&2; exit 1; }
step() { echo "== $1"; }
project=$("${compose[@]}" config --format json | python3 -c 'import json,sys; print(json.load(sys.stdin)["name"])')
container() { docker ps -aq --filter "label=com.docker.compose.project=$project" --filter "label=com.docker.compose.service=$1" | head -1; }
running() { docker ps --filter "label=com.docker.compose.project=$project" --format '{{.Label "com.docker.compose.service"}}'; }
doris_files=(/opt/apache-doris/fe/doris-meta /opt/apache-doris/be/storage)
doris_volumes=(doris_fe doris_be)

# Before anything is stopped: a volume that is there but not in use holds other data, and which of the
# two is the right one is for a person to say.
check_volumes() {
    local pair volume id
    for pair in doris:doris_fe doris:doris_be valkey:valkey_data; do
        volume="${project}_${pair#*:}"
        id=$(container "${pair%:*}"); [ -n "$id" ] || fail "no lab of project '$project' on this machine"
        docker volume inspect "$volume" >/dev/null 2>&1 || continue
        grep -qw "$volume" <<<"$(docker inspect -f '{{range .Mounts}}{{.Name}} {{end}}' "$id")" ||
            fail "volume $volume exists, but ${pair%:*} does not use it. Look at both, then remove or rename one"
    done
}

stop_writers() {
    # Everything that writes; the databases go on, for the dumps.
    local ids
    ids=$(docker ps --filter "label=com.docker.compose.project=$project" \
        --format '{{.ID}} {{.Label "com.docker.compose.service"}}' |
        awk '$2 !~ /^(postgres-|doris|valkey|etcd-|kafka-[0-9]|openbao-)/ {print $1}')
    [ -z "$ids" ] || docker stop -t 30 $ids >/dev/null
}

# The backup needs the databases, not the old version: in a folder that has the new version's files
# already, its programs would read those and not start.
start_databases() {
    local ids id user i
    mapfile -t ids < <(docker ps -a --filter "label=com.docker.compose.project=$project" --filter status=exited \
        --format '{{.ID}} {{.Label "com.docker.compose.service"}}' | awk '$2 ~ /^(postgres-|doris(-[23])?$|valkey$)/ {print $1}')
    [ "${#ids[@]}" -gt 0 ] || return 0
    echo "   starting the databases"
    docker start "${ids[@]}" >/dev/null
    for id in $(docker ps -q --filter "label=com.docker.compose.project=$project"); do
        case "$(docker inspect -f '{{index .Config.Labels "com.docker.compose.service"}}' "$id")" in
        postgres-*)
            user=$(docker exec "$id" sh -c 'echo "${POSTGRES_USER:-postgres}"')
            for i in $(seq 60); do
                docker exec "$id" psql -U "$user" -d postgres -c 'SELECT 1' >/dev/null 2>&1 && break
                [ "$i" -lt 60 ] || fail "a PostgreSQL database does not start: $(docker inspect -f '{{.Name}}' "$id")"
                sleep 1
            done ;;
        doris)
            for i in $(seq 180); do
                docker exec "$id" mysql -h 127.0.0.1 -P 9030 -u root -e 'SHOW DATABASES' >/dev/null 2>&1 && break
                [ "$i" -lt 180 ] || fail "Doris does not start"
                sleep 1
            done ;;
        esac
    done
}

# ADR-1085: every record is on each of the three servers, so the files of the first one are the whole. Not while it still
# makes its copies: after a server was away, or after the upgrade from one server.
first_doris_is_whole() {
    local i missing
    [ -n "$(container doris-2)" ] || return 0
    for i in $(seq 180); do
        missing=$(docker exec "$(container doris)" mysql -h 127.0.0.1 -P 9030 -u root -N \
            -e "SHOW PROC '/cluster_health/tablet_health'" 2>/dev/null | awk '$1 == "Total" {print $3 - $4}')
        [ "$missing" = 0 ] && return 0
        [ $((i % 12)) -ne 1 ] || echo "   Doris still copies ${missing:-?} parts of its tables"
        sleep 5
    done
    fail "Doris has not made all its copies; try again later"
}

backup() {
    local service id user db free need
    dir="$root/lab-backups/$(date -u +%Y%m%dT%H%M%SZ)"
    mkdir -p "$dir"; chmod 700 "$root/lab-backups" "$dir"
    id=$(container doris); [ -n "$id" ] || fail "no lab of project '$project' on this machine"
    [ "$(docker inspect -f '{{.State.Running}}' "$id")" = true ] || fail "the lab is not running: start it first"
    need=$(docker exec "$id" du -scm "${doris_files[@]}" | awk 'END {print $1 * 2}')
    free=$(df -m --output=avail "$dir" | tail -1)
    [ "$free" -gt "$need" ] || fail "$need MB of free disk needed, $free MB there"
    for service in $(running | grep '^postgres-' | grep -v '^postgres-chf-2$' | sort); do
        id=$(container "$service")
        user=$(docker exec "$id" sh -c 'echo "${POSTGRES_USER:-postgres}"')
        for db in $(docker exec "$id" psql -U "$user" -d postgres -Atc \
            "SELECT datname FROM pg_database WHERE NOT datistemplate AND datname <> 'postgres'"); do
            docker exec "$id" pg_dump -U "$user" -Fc -d "$db" > "$dir/$service.$db.dump"
        done
    done
    if [ -n "$(container openbao-1)" ]; then # opens only with certs/openbao/seal.key, which is not in here
        "${compose[@]}" run --rm --no-deps -T secrets snapshot > "$dir/openbao.snap"
    fi
    first_doris_is_whole
    docker stop -t 60 $(container doris-3) $(container doris-2) "$(container doris)" >/dev/null # its files are only consistent when it is down
    docker stop -t 60 "$(container valkey)" >/dev/null # writes its data when it stops
    docker cp "$(container valkey):/data" - | gzip -1 > "$dir/valkey.tar.gz"
    docker cp "$(container doris):${doris_files[0]}" - | gzip -1 > "$dir/doris_fe.tar.gz"
    docker cp "$(container doris):${doris_files[1]}" - | gzip -1 > "$dir/doris_be.tar.gz"
    for f in "$dir"/*; do [ -s "$f" ] || fail "$f is empty"; done
    (cd "$dir" && sha256sum -- * > SHA256SUMS)
    echo "   $dir ($(du -sh "$dir" | cut -f1))"
}

doris_into_volumes() {
    local id image i volume
    id=$(container doris); image=$(docker inspect -f '{{.Image}}' "$id")
    for i in 0 1; do
        if grep -qF "${doris_files[$i]}" <<<"$(docker inspect -f '{{range .Mounts}}{{.Destination}} {{end}}' "$id")"; then
            continue
        fi
        volume="${project}_${doris_volumes[$i]}"
        docker volume create --label "com.docker.compose.project=$project" \
            --label "com.docker.compose.volume=${doris_volumes[$i]}" "$volume" >/dev/null
        docker run --rm -i -v "$volume:/to" --entrypoint tar "$image" \
            -xz --strip-components=1 -C /to < "$dir/${doris_volumes[$i]}.tar.gz"
        echo "   Doris: ${doris_files[$i]} is in the volume $volume now"
    done
}

valkey_into_volume() {
    local id image volume="${project}_valkey_data"
    id=$(container valkey); image=$(docker inspect -f '{{.Image}}' "$id")
    grep -qw "$volume" <<<"$(docker inspect -f '{{range .Mounts}}{{.Name}} {{end}}' "$id")" && return
    docker volume create --label "com.docker.compose.project=$project" \
        --label "com.docker.compose.volume=valkey_data" "$volume" >/dev/null
    docker run --rm -i -v "$volume:/data" --entrypoint tar "$image" -xz --strip-components=1 -C /data \
        < "$dir/valkey.tar.gz"
    # This version keeps an append-only file, and a Valkey that has none starts empty, whatever is in
    # its dump. So one is made from the dump here.
    docker run --rm -v "$volume:/data" --entrypoint sh "$image" -ec '
        cd /data; valkey-server --port 6399 --bind 127.0.0.1 --dir /data --daemonize yes >/dev/null
        cli() { valkey-cli -p 6399 "$@"; }
        until [ "$(cli ping 2>/dev/null)" = PONG ]; do sleep 0.2; done
        cli config set appendonly yes >/dev/null
        until cli info persistence | grep -q "aof_rewrite_in_progress:0" &&
            cli info persistence | grep -q "aof_rewrite_scheduled:0"; do sleep 0.2; done
        [ "$(cli info persistence | tr -d "\r" | sed -n "s/^aof_last_bgrewrite_status://p")" = ok ]
        echo "   Valkey: $(cli dbsize) keys in database 0 are in the volume now"
        cli shutdown save'
}

# ADR-1023: these had a PostgreSQL server of their own until v0.4.0 and are on the pair now.
moved_databases=(udr adrf smsc mmsc)

databases_into_pair() {
    local db id
    [ -z "$(container postgres-chf-2)" ] || return 0 # already on this version
    # The old server's volume goes to `postgres-chf`; the second server copies it.
    docker stop -t 60 "$(container postgres-chf)" >/dev/null
    "${compose[@]}" up -d --wait postgres-chf
    id=$(container postgres-chf)
    # The old version ran until now, so its servers have the present data. A copy on the pair is from
    # before a way back.
    for db in "${moved_databases[@]}"; do
        [ ! -s "$dir/postgres-$db.$db.dump" ] ||
            docker exec "$id" psql -q -v ON_ERROR_STOP=1 -U postgres -d postgres -c "DROP DATABASE IF EXISTS $db WITH (FORCE)"
    done
    docker exec -i "$id" psql -q -v ON_ERROR_STOP=1 -U postgres -d postgres < "$root/deploy/db/databases.sql"
    for db in "${moved_databases[@]}"; do
        [ -s "$dir/postgres-$db.$db.dump" ] || continue
        docker exec -i "$id" pg_restore -U postgres -d "$db" --no-owner --role="$db" --single-transaction \
            < "$dir/postgres-$db.$db.dump"
        echo "   PostgreSQL: the database $db is on the pair now"
    done
}

# Before v0.5.0 `postgres-chf` was one server without Patroni, and the four had their own.
databases_out_of_pair() {
    local id db own image
    [ -n "$(container postgres-chf-2)" ] || return 0
    grep -q postgres-chf-2 "$dir/old-compose.json" && return 0 # that version has the pair too
    id=$(container postgres-chf)
    image=$(docker inspect -f '{{.Config.Image}}' "$id") # by name: a build can have deleted the one it runs with
    docker stop -t 60 "$(container postgres-chf-2)" "$id" >/dev/null
    docker run --rm --user postgres -v "${project}_postgres_chf_data:/data" --entrypoint sh "$image" -ec '
        cd /data; [ ! -f postgresql.base.conf ] || mv postgresql.base.conf postgresql.conf
        rm -f patroni.dynamic.json
        printf "local all all trust\nhost all all all trust\n" > pg_hba.conf'
}

fill_old_databases() { # the four servers of the old version get what the pair had
    local db own
    for db in "${moved_databases[@]}"; do
        own=$(container "postgres-$db"); [ -n "$own" ] || continue
        for _ in $(seq 60); do docker exec "$own" psql -U "$db" -d "$db" -c 'SELECT 1' >/dev/null 2>&1 && break; sleep 1; done
        docker exec -i "$own" pg_restore -U "$db" -d "$db" --no-owner --clean --if-exists --single-transaction \
            < "$dir/postgres-chf.$db.dump"
        echo "   PostgreSQL: $db is on its own server again"
    done
}

# The old version knows one server of each kind, so that one must be the primary now.
first_servers_lead() {
    local id
    id=$(container postgres-chf-2); [ -n "$id" ] || return 0
    local first; first=$(container postgres-chf)
    # After a start it takes a moment until one leads and the other one follows.
    pair_is() { # who leads: t is "this one follows"
        [ "$(docker exec "$first" psql -U postgres -Atc 'SELECT pg_is_in_recovery()' 2>/dev/null)" = "$1" ] &&
            [ "$(docker exec "$id" psql -U postgres -Atc 'SELECT pg_is_in_recovery()' 2>/dev/null)" = "$2" ]
    }
    for _ in $(seq 60); do pair_is f t && break; pair_is t f && break; sleep 1; done
    if pair_is t f; then
        # A commit waits for the standby, so the first server has everything when it takes over.
        echo "   postgres-chf takes over from postgres-chf-2"
        docker stop -t 60 "$id" >/dev/null
        for _ in $(seq 60); do
            [ "$(docker exec "$first" psql -U postgres -Atc 'SELECT pg_is_in_recovery()' 2>/dev/null)" = f ] && break
            sleep 1
        done
        docker start "$id" >/dev/null
        for _ in $(seq 60); do pair_is f t && break; sleep 1; done
    fi
    pair_is f t || fail "postgres-chf does not lead: docker exec $first patronictl -c /etc/patroni.yml list"
    valkey_follows() { docker exec "$(container valkey)" grep -q '^replicaof\|^slaveof' /data/valkey.conf; }
    if valkey_follows; then # the watchers make the other one the primary
        echo "   valkey takes over from valkey-2"
        docker start "$(container valkey-watch-1)" "$(container valkey-watch-2)" "$(container valkey-watch-3)" >/dev/null
        docker stop -t 30 "$(container valkey-2)" >/dev/null
        for _ in $(seq 60); do valkey_follows || break; sleep 1; done
        docker start "$(container valkey-2)" >/dev/null
        ! valkey_follows || fail "valkey does not take over from valkey-2: docker logs $(container valkey-watch-1)"
    fi
}

# The settings of a container as the --change arguments of `docker import`, one in a line. CMD is last:
# an ENTRYPOINT resets it.
settings_of() {
    docker inspect -f '{{json .Config}}' "$1" | python3 -c '
import json, sys
c = json.load(sys.stdin)
for entry in c.get("Env") or []:
    name, _, value = entry.partition("=")
    if "\n" in value:
        sys.exit(f"{name} has more than one line")
    for special in ("\\", "\"", "$"):
        value = value.replace(special, "\\" + special)
    print(f"ENV {name}=\"{value}\"")
for port in c.get("ExposedPorts") or {}: print("EXPOSE", port)
for path in c.get("Volumes") or {}: print("VOLUME", json.dumps([path]))
if c.get("WorkingDir"): print("WORKDIR", c["WorkingDir"])
if c.get("User"): print("USER", c["User"])
if c.get("StopSignal"): print("STOPSIGNAL", c["StopSignal"])
check = c.get("Healthcheck") or {}
test = check.get("Test") or []
if test and test[0] in ("CMD", "CMD-SHELL") and "\n" not in "".join(test):
    names = {"Interval": "interval", "Timeout": "timeout", "StartPeriod": "start-period"}
    times = [f"--{names[k]}={check[k]}ns" for k in names if check.get(k)]
    if check.get("Retries"): times.append("--retries=" + str(check["Retries"]))
    print("HEALTHCHECK", *times, "CMD", json.dumps(test[1:]) if test[0] == "CMD" else test[1])
if c.get("Entrypoint"): print("ENTRYPOINT", json.dumps(c["Entrypoint"]))
if c.get("Cmd"): print("CMD", json.dumps(c["Cmd"]))'
}

image_from_files() { # container, name of the new image
    local line settings changes=()
    settings=$(settings_of "$1") || return 1
    while IFS= read -r line; do changes+=(--change "$line"); done <<<"$settings"
    docker export "$1" | docker import "${changes[@]}" - "$2" >/dev/null
}

keep_images() {
    local service id image remade=0 tag="$1"
    for service in $(docker ps -a --filter "label=com.docker.compose.project=$project" \
        --format '{{.Label "com.docker.compose.service"}}' | sort -u); do
        id=$(container "$service"); image=$(docker inspect -f '{{.Image}}' "$id")
        if docker image inspect "$image" >/dev/null 2>&1; then
            docker tag "$image" "5gc-rollback/$service:$tag"
        else
            docker commit "$id" "5gc-rollback/$service:$tag" >/dev/null 2>&1 ||
                image_from_files "$id" "5gc-rollback/$service:$tag" || fail "no image of $service can be kept"
            remade=$((remade + 1))
        fi
    done
    [ "$remade" = 0 ] || echo "   $remade images were gone after the build and are made from their containers"
    echo "   rollback: make lab-rollback FROM=<folder of the old version> TAG=$tag"
}

stopped_midway() {
    echo "upgrade: stopped before the end; the data is as it was and the old containers are still there." >&2
    echo "Find the cause above and repeat. The old version starts again with its own files only: check it" >&2
    echo "out in this folder (git checkout <old version>), and then:" >&2
    echo "  docker start \$(docker ps -aq --filter label=com.docker.compose.project=$project)" >&2
}

case "${1:-}" in
images)
    [ -n "$(docker ps -aq --filter "label=com.docker.compose.project=$project")" ] || fail "no lab of project '$project' on this machine"
    keep_images "$(date -u +%Y%m%dt%H%M%Sz)" ;;
backup)
    step "stopping what writes"; stop_writers
    step "backup"; backup
    step "starting again"; docker start "$(container doris)" $(container doris-2) $(container doris-3) "$(container valkey)" >/dev/null; "${compose[@]}" up -d --no-build ;;
upgrade)
    check_volumes
    trap '[ $? = 0 ] || stopped_midway' EXIT
    trap 'exit 130' INT TERM
    step "stopping what writes"; stop_writers
    start_databases
    step "backup"; backup
    step "charging records and open sessions"; doris_into_volumes; valkey_into_volume
    step "keeping the images in use as 5gc-rollback/<service>"
    keep_images "$(basename "$dir" | tr 'A-Z' 'a-z')" # one set for each upgrade, so a second try keeps the first
    step "customer and subscriber data"; databases_into_pair
    trap - EXIT
    step "starting this version"
    "${compose[@]}" up -d --remove-orphans ;;
rollback)
    old=$(cd "${2:?usage: upgrade.sh rollback <folder of the old version>}" && pwd)
    [ -f "$old/deploy/docker/docker-compose.lab.yml" ] || fail "$old is not a source tree of this project"
    tag="${TAG:?name the images to go back to: make lab-upgrade printed TAG=...}"
    docker image inspect "5gc-rollback/nrf:$tag" >/dev/null 2>&1 || fail "there are no images 5gc-rollback/*:$tag"
    # The lab's keys and the operator's login files are not in git: a fresh folder does not have them.
    mkdir -p "$old/certs" "$old/deploy/keycloak/import"
    cp -a --update=none "$root/certs/." "$old/certs/"
    cp -a --update=none "$root/deploy/keycloak/import/." "$old/deploy/keycloak/import/"
    start_databases # a second try finds them stopped
    first_servers_lead
    step "passwords and keys back into files (ADR-1025)"; "${compose[@]}" run --rm --no-deps -T secrets back
    step "stopping what writes"; stop_writers
    step "backup"; backup
    override=$(mktemp --suffix=.yml)
    trap 'rm -f "$override"' EXIT
    old_compose=()
    for word in "${compose[@]}"; do old_compose+=("${word/#deploy\//$old/deploy/}"); done
    "${old_compose[@]}" config --format json > "$dir/old-compose.json"
    python3 -c '
import json, sys
services = json.load(open(sys.argv[2]))["services"]
now = sys.argv[3]
out = {"services": {}, "volumes": {"doris_fe": {}, "doris_be": {}, "valkey_data": {}}}
for name in services:
    out["services"][name] = {"image": f"5gc-rollback/{name}:{sys.argv[1]}", "pull_policy": "never"}
out["services"]["doris"]["volumes"] = ["doris_fe:/opt/apache-doris/fe/doris-meta",
                                       "doris_be:/opt/apache-doris/be/storage"]
# ADR-1085: a version with one Doris. The first of the three goes on alone, with the scripts of this version.
if "doris-2" not in services:
    out["services"]["doris"].update(hostname="doris", environment={"DORIS_SERVERS": "doris", "SKIP_CHECK_ULIMIT": "true"},
                                    entrypoint=["/usr/bin/tini", "--", "bash", "/scripts/server.sh"])
    out["services"]["doris"]["volumes"].append(f"{now}/deploy/db/doris:/scripts:ro")
    out["services"]["doris-schema-init"].update(
        volumes=[f"{now}/deploy/db/doris:/scripts:ro", f"{now}/deploy/helm/doris/files:/sql:ro"],
        entrypoint=["bash", "/scripts/tables.sh", "doris", "1", "/sql"])
# The migrations of the old version would refuse a database with newer ones (ADR-1033). It needs none.
if "db-migrate" in services: out["services"]["db-migrate"]["entrypoint"] = ["true"]
# The Valkey of this version, that is with its append-only file: the old one would not read it.
out["services"]["valkey"].update(volumes=["valkey_data:/data"], command=[
    "valkey-server", "--aclfile", "/etc/valkey/users.acl", "--appendonly", "yes", "--appendfsync", "everysec"])
print(json.dumps(out))' "$tag" "$dir/old-compose.json" "$root" > "$override"
    step "starting the kept images with the files of $old"
    databases_out_of_pair
    "${old_compose[@]}" -f "$override" up -d --no-build --remove-orphans postgres-udr postgres-adrf postgres-smsc postgres-mmsc 2>/dev/null || true
    [ ! -s "$dir/postgres-chf.udr.dump" ] || fill_old_databases
    "${old_compose[@]}" -f "$override" up -d --no-build --remove-orphans ;;
*)
    sed -n '2,10p' "$0"; exit 2 ;;
esac
