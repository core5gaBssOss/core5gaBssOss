## ADR-0874: A clean installation, upgrade and rollback that anyone can repeat

**Date:** 2026-12-24. **Status:** Accepted. Gap OPS-01 of ADR-0860, closed on 2026-12-26.

**Context.** Nobody had installed the lab from a fresh clone. When it was tried, the build stopped at one Dockerfile, and
`make lab-up` left 7 services down. There was no upgrade. Doris had no volume, so an upgrade deleted the charging records.

**Decision.**

- The guide is `docs/operations/lab-installation.md`. Commands: `make lab-up`, `lab-phone`, `lab-upgrade`, `lab-rollback`,
  `lab-backup`.
- `lab-up` creates the operator login files. The builder stages of all images must be alike; CI checks it.
- Compose: a volume for Doris, 300 PostgreSQL connections, `/dev/net/tun` for the UPF. The UPF holds the network namespace of
  its N3 peer by a file descriptor, so it needs no AppArmor exception.
- The service `db-migrate` brings the databases up to date before the programs start (`migrate.py up --adopt`). A database
  made by the initdb scripts is taken over at the migration that `initdb_through` in `deploy/db/migrations.json` names.
- An upgrade makes a backup, moves the files of Doris and Valkey into volumes when they have none, and keeps the old images
  under a tag. A rollback starts those images on the present data. Migrations must therefore only add.
- CHF: a reference counter that is gone from Valkey starts at the present time in microseconds, not at 1. Before, a CHF with
  an empty Valkey gave out `chg-1` again, and Doris replaced the old record of that customer and day by the new one.
- CHF: Diameter Device-Watchdog and Disconnect-Peer are answered (RFC 6733 5.5, 5.4). Before, a watchdog closed the
  connection.

**Rejected alternatives.**

- Rollback from the backup: loses what was charged since the upgrade. It remains the way back after a migration that removes
  something.
- An upgrade without interruption: needs two of each function. Not part of a one-host lab.
- Emptying Valkey at an upgrade: open charging sessions and SMS reservations would be lost.

**Not done (disclosed).**

- On the second machine the steps ran from scripts. A person started them (2026-12-26), but did not type each step from the guide.
- Kafka's messages are not carried over or backed up. The CHF's record journal and the SMSF's spool are in volumes that stay,
  but are not in the backup.
- `operator_iam`, `orchestration`, `mediation` and the LI store are backed up, but have no migrations yet.
- Restoring was tried for the `charging` database only, not for Doris or Valkey.
- Helm: no upgrade was tried. The amount of data was tiny.
- Images are built on the machine; none are published.
- v0.3.3 records a session that the phone ends without its volume. Those records stay as they are.

**Verified.** `scripts/db/test_migrate.py` (15); `ChfReferenceNumbers.AreNotUsedTwiceWhenTheCounterIsLost`;
`ChfDiameterBase.AWatchdogDoesNotEndTheConnection`; `upf-datapath-in-container.sh` and `traffic-in-containers.sh` under
Docker's standard profile. By hand, on a fresh clone: installation, v0.3.3 to this version, back, and again, each with a
phone; the times are in the guide. The loss of a record was seen before the fix: `chg-1` of one phone replaced another.

**Update 2026-12-25.** The first upgrade by a person, on the test machine, stopped after the backup. Docker with the containerd
image store deletes an image that a build replaces, also when a container still uses it, so there was no image to keep. The script
makes one from the container now (`docker commit`). Such an image has the container's environment in it, so it stays on the
machine. The script tells how to start the old version when it stops before the end. Tried with a small project in both states
(image there, image gone); the upgrade of the whole lab is repeated on the test machine.
