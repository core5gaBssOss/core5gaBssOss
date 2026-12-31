## ADR-1033: An installation of v0.4.0 is upgraded to v0.5.0 and brought back, for real

**Date:** 2026-12-31. **Status:** Accepted. Before the release, as ADR-0874 asks. Corrects ADR-0817, ADR-1022, ADR-1023 and ADR-1025.

**Context.** The way from v0.4.0 to the pair of databases (ADR-1023), the settings service (ADR-1022) and OpenBao (ADR-1025) was written, not run. Each part had its own test, but the whole Compose lab of v0.5.0 was never started. `scripts/lab/upgrade-test.sh` did both, and stopped at one fault after another.

**Found, and what is decided.**

Of a new installation too:

- **Nodes with a hyphen in their name had no settings.** The start of a node (ADR-1025) ran in `sh`, which drops variables such as `LI-MDF_CONFIG_FILE`. The settings service, the LI functions, the console, the catalogue and the balances ran with addresses of a single machine. It runs in `bash` now.
- **The CHF ended at its start.** It reads its settings twice, and the second time started a second reporting thread. A program that asks again gets the settings that it runs with.
- **Keycloak could not read its key** for the database.
- **OpenBao could not read its key in a new lab.** A new certificate volume takes the mode of the folder in our images, which
  shuts out users outside group 0. The setup step opens the way through the folder; each key keeps its own rights.
- **OpenBao after a restart.** The three servers need some seconds to choose one that leads; the setup waits for it.

Of an upgrade:

- **A released migration never changes.** Three had (`charging/41`, `charging/70`, `operator_iam/10`), and an existing database refused all others. They are as in v0.4.0 again, with new files 74 and 21. `deploy/db/released-migrations.sha256` lists what a release has shipped, and `test_migrate.py` fails in CI when one changes.
- **Migration 74 copies nothing.** The old audit table becomes one partition of the new one. 3,000,000 rows took 1.6 seconds.
- **The login of the standby** is made in an existing database too.

Of the way back:

- The migrations of the old version are not run: they refuse a database with newer ones.
- The old version knows one PostgreSQL and one Valkey. When the second server leads, the script lets the first one take over.
- A second try starts the databases, and does not need an image that a build has deleted.
- **What was changed while the old version ran again is kept** at the second upgrade. The copy of the first upgrade had been used for the UDR, ADRF, SMSC and MMSC. The test leaves a mark in the UDR's database and looks for it.

**Rejected alternatives.**

- *Accepting a changed migration with a warning.* Then nobody knows which tables an installation has.
- *Copying the audit rows into daily partitions.* Millions of rows, while nobody can charge.

**Limits.**

- A new, empty lab was started too: all functions registered, two phone sessions charged for the exact octets.
- One machine, two customers, 17 charging records. A big database takes longer, for its backup and for the copy of the standby.
- A planned change of the primary with `patronictl switchover` does not work: each server's Patroni answers inside its own container only. Stopping the primary does it.
- The way back needs v0.5.0 to be able to start, for its secrets.

