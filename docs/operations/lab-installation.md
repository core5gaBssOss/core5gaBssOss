# Install, check, upgrade and roll back the lab

ADR-0874, gap OPS-01 of ADR-0860. The whole core, the charging system, the BSS and their databases
on one Linux machine with Docker Compose. It is a lab: one host, test keys, test subscribers.

## What the machine needs

- Linux on x86-64 with `/dev/net/tun`, Docker with Compose v2 and Buildx, `git`, `make`,
  `python3`, `openssl`. No other compiler or library: the images build everything.
- Memory: 30 GB was enough. Less was not tried. Disk: about 60 GB free for the build.
- The internet, for the first build. The ports in `deploy/docker/docker-compose.yml` must be free,
  and so must the network 172.30.0.0/24. For another one, `export LAB_SUBNET=172.31.9.0/24` before every `make lab-...`.
- All ports are open on this machine only (127.0.0.1). `export LAB_BIND=0.0.0.0` opens them to others: the databases too.
- Your user in the group `docker`. Nothing below needs `sudo`.

## Install

```bash
git clone https://github.com/core5gaBssOss/core5gaBssOss.git && cd core5gaBssOss
make lab-build-fast LAB_BUILD_JOBS=8   # once; 2 to 4 hours, see below
make lab-up                            # 1 minute; the first time it also downloads the databases (5 min 23 s)
make lab-registered                    # must end with: 0 service(s) not registered
```

`lab-up` creates the keys and passwords that are missing, under `certs/`. They are for this lab only.
Each compile job can take 2 GB or more of memory: choose `LAB_BUILD_JOBS` for the machine.
The build took 1 h 53 min with 8 jobs on a machine of 24 threads, and 3 h 45 min with 8 jobs on one of 8 threads.
A machine with fewer threads was not measured; expect longer.

## Check that a phone works and is charged

The phone and the base station are UERANSIM, a separate program under AGPL-3.0. The script fetches
and builds it (its needs: `simulators/ransim/README.md`).

```bash
simulators/ransim/fetch-and-build.sh   # once; 6 min 45 s on 8 threads
make lab-phone                         # about half a minute
```

All of it, from the build to the phone, as one command that stops at the first step that fails:

```bash
make lab-build-fast LAB_BUILD_JOBS=8 && make lab-up && make lab-registered &&
    simulators/ransim/fetch-and-build.sh && make lab-phone
```

The last line must be `PASS: the charging record has <n> octets`. The phone registered, sent and
received packets, and its charging record has exactly the octets that the phone counted. The first
time it also creates test prices and a test balance.

## The operator console

```bash
make lab-operators
```

It makes two test logins and prints how to open the console: `operator.lab` sees all screens and proposes changes, `approver.lab`
approves them. Both need a password, a code that is new every 30 seconds, and the certificate of the terminal in the browser.
`bash scripts/lab/open-console.sh` does all of it in one step. How to use the console: [its manual](../console-manual/README.md).

## IPv6 (optional, off by default)

In `config/smf.json` set `"ue_ipv6_prefix_pools": {"internet": "2001:db8:45::/48"}`, in `config/upf.json` add the
same network to `n6.ue_pools`, and give the UPF's service in the Compose file the sysctl
`net.ipv6.conf.all.forwarding: 1`. Then `make lab-config`. Use a network of your own; the data network must route it to the UPF.
This was tested with programs in containers (`scripts/test/dual-stack-in-containers.sh`), not with the Compose lab.

## Upgrade

Work in the folder the lab was started from: `certs/` belongs to it. Keep the old version in a second
folder, for the way back.

```bash
git worktree add ../core-old HEAD      # the version that runs now
git pull                               # or: git checkout <version>
make lab-build-fast LAB_BUILD_JOBS=8   # as for the installation; the running lab needs memory too
make lab-upgrade                       # about 2 minutes; prints the TAG for the way back
make lab-registered && make lab-phone
```

`lab-upgrade` stops what writes, makes a backup, keeps the images in use, starts the new version and
adds what is new to the databases. There is no service meanwhile, and phones register again.

An old version without `lab-upgrade`, such as v0.3.3, needs nothing: the command of the new version
does it all. If it says that a volume exists but is not in use, it has changed nothing. Look at both
sets of data and decide.

If it stops before the end, the data is as it was. Look at the message, and repeat `make lab-upgrade`. The
old version need not run for that: its databases are started if they are down.

The containers read their settings from this folder. A container of the old version that is started after
`git pull` reads those of the new one, and may not start or not work. To run the old version again, check it
out in this folder first (`git checkout <old version>`), and then start its containers.

The first upgrade to a version with ADR-0892 copies all charging records into a table with a new key. It
compares every day before it uses the new table, and keeps the old one. So Doris needs free disk space for
a second copy, and the upgrade takes longer: 44,000 records took 35 seconds. When you are sure, delete the old table:

```bash
docker exec $(docker ps -qf label=com.docker.compose.service=doris) \
    mysql -h127.0.0.1 -P9030 -uroot -e 'DROP TABLE chf_cdr.cdr_before_adr0892'
```

The first upgrade to a version with ADR-1085 makes three servers of Doris out of one. The records stay where they are
and are copied to the two new servers, the coming days first. Each server needs the same disk space and about 3 GB of
memory (`DORIS_FE_HEAP` and `DORIS_BE_MEMORY` in the environment of `make` set less or more). This shows what is still
to be copied: the third number is all parts of tables, the fourth those with all copies.

```bash
docker exec $(docker ps -qf label=com.docker.compose.service=doris) \
    mysql -h127.0.0.1 -P9030 -uroot -N -e "SHOW PROC '/cluster_health/tablet_health'" | tail -1
```

`docker logs` of the service `doris-schema-init` shows what it did. If Doris takes the records from Kafka
(`cdr_from_event_bus`), the script stops and says what to do.

## Roll back

```bash
make lab-rollback FROM=../core-old TAG=<TAG printed by lab-upgrade>
```

The old programs start on the present data: what was charged since the upgrade stays. This works
because migrations only add to a database. A migration that removes or changes something must say so
in its ADR and in the changelog, and then the way back is the backup.

Roll back while Doris runs. Charging records that still wait in the CHF's journal have a format that a CHF
from before ADR-0892 does not read; it would put them into `refused.sql`.

To try all of it once, upgrade, way back and upgrade again, with a phone and a look at the data after each:

```bash
scripts/lab/upgrade-test.sh            # OLD=<folder of the old version>, ../core-old if not given
```

It needs the images of the new version. After a failure run it again: it goes on at the step that failed.

## Backup and restore

`make lab-backup`, and each upgrade and rollback, write `lab-backups/<time>/`: one dump for each
PostgreSQL database, the files of Doris and Valkey, and `SHA256SUMS`. The folder holds subscriber
data and keys: it is readable by you only, and is never deleted by a script.

The passwords and keys of the nodes are in `openbao.snap` (ADR-1025). It opens only with the key
`/build/certs/openbao/seal.key` on the certificate volume, which is not in the backup: without it the SIM keys
are lost. Keep a copy of it, and of `recovery.txt` next to it, somewhere else than the backup:

```bash
docker run --rm -v <project>_certs_data:/c:ro ubuntu:26.04 cat /c/openbao/seal.key
```

To restore one PostgreSQL database, into a new one next to the old:

```bash
pg=$(docker ps -qf label=com.docker.compose.service=postgres-chf)
docker exec $pg createdb -U postgres charging_restored
docker exec -i $pg pg_restore -U postgres -d charging_restored --exit-on-error \
    < lab-backups/<time>/postgres-chf.charging.dump
```

Compare the two, then rename them while the programs that use them are stopped. The files of Doris and
Valkey go back into their volumes (`doris_fe`, `doris_be`, `valkey_data`) with both stopped.

Doris has three servers (ADR-1085), and the backup holds the first one, which has every record. To restore it, and also
when two of the three are lost for good: stop all three, delete the volumes `doris_2_fe`, `doris_2_be`, `doris_3_fe` and
`doris_3_be`, and start the first one alone. It forgets the two others. Then start all three as usual; the two new ones
join and get their copies.

```bash
DORIS_SERVERS=doris docker compose -f deploy/docker/docker-compose.yml -f deploy/docker/docker-compose.lab.yml up -d --no-deps doris
# when it answers on port 9030:
make lab-up
```

## New certificates and keys

They are good for a year. To change them while the lab runs (ADR-0875):

```bash
docker compose -f deploy/docker/docker-compose.yml -f deploy/docker/docker-compose.lab.yml run --rm --no-deps \
    --entrypoint bash pki-init -c 'apt-get update >/dev/null && apt-get install -y openssl >/dev/null &&
    scripts/rotate-lab-pki.sh ca && scripts/rotate-lab-pki.sh token'
```

`token` takes an hour: the old key goes when its last token has ended. Valkey, PostgreSQL, Keycloak and
the operator GUI keep the certificate they started with.

The new key for access tokens is a file until you move it into OpenBao, like every password or key that you
put in place of its link:

```bash
docker compose -f deploy/docker/docker-compose.yml -f deploy/docker/docker-compose.lab.yml run --rm --no-deps secrets changed
docker compose -f deploy/docker/docker-compose.yml -f deploy/docker/docker-compose.lab.yml restart nrf
```

## Remove

`make lab-down` keeps the data. `make lab-clean` deletes it.

## Measured on 2026-12-23 and 2026-12-24

One laptop, 24 threads, 30 GB memory, a fresh clone, two test customers, 19 charging records at the end.

| Step | Time | Check after it |
|---|---|---|
| Build of all images, nothing cached | 1 h 53 min | |
| `lab-up` on an empty machine | 1 min 2 s | all registered, `lab-phone` passed |
| Upgrade v0.3.3 to this version | 1 min 56 s | records, prices, balances kept; phone charged for the exact octets |
| Rollback to v0.3.3 | 1 min 51 s | the same data, with the records made since; phone works |
| Upgrade again | 1 min 43 s | the same |

The amount of data was tiny. A big database takes longer to back up, and the lab is down meanwhile.

For v0.5.0 (2026-12-31, the same laptop, two customers, 17 charging records; ADR-1033):

| Step | Check after it |
|---|---|
| Upgrade from v0.4.0 | all registered; prices, top-ups and records kept; phone charged for the exact octets |
| Way back to v0.4.0, 2 min 38 s | the same, and a change in the subscriber database is made |
| Upgrade again | the same, and that change is there |
| A new, empty lab | all registered; two phone sessions charged for the exact octets |

## Record of the second person

The gap is closed when somebody else has done this on another machine from this page alone.

| Date | Who | Machine | Version | Result, and what was unclear |
|---|---|---|---|---|
| 2026-12-24 | The commands were run from this page by a script, not typed by a person | 8 threads | `bc23f1a5` | Every step passed, `lab-phone` with 205600 octets. `lab-phone` then waited at a question of `rm` for the log files: corrected. The times of the build on 8 threads, of the first `lab-up` and of the simulator were missing, and so was one command for all: added |
| 2026-12-26 | A person, with one command: `scripts/lab/upgrade-test.sh` | the same one | `bc23f1a5`, upgraded to images of `da093e84` with the scripts of `9b61a3fb` | Upgrade, rollback and upgrade again passed. After each a phone was charged for the exact 205600 octets, and no price, top-up or record was missing. Three earlier attempts had stopped, see below |

Times of that run: the first upgrade 11 min 20 s, most of it for the old images, which had to be made from the containers' files; the
rollback 1 min 47 s; the second upgrade 2 min 9 s. Before, on the same machine: clone 49 s, build of all images 3 h 44 min, `lab-up`
5 min 23 s, simulator 6 min 45 s. The data was tiny here too.

What had stopped the earlier attempts, all without loss of data, and is corrected:

- The build of the new images had deleted the old ones, so there was no way back to keep. `lab-upgrade` makes them from the containers now,
  and from their files when Docker has deleted the layers too.
- After `git pull` the containers of the old version read the settings of the new one, and two did not start.
