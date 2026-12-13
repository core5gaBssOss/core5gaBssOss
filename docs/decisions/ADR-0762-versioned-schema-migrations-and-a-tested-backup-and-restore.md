## ADR-0762: Versioned schema migrations and a tested backup and restore for the PostgreSQL stores (v0.4.0 track B11)

**Date:** 2026-12-12. **Status:** Accepted (maintainer-approved 2026-12-12: "B11 as described").

**Context.** ADR-0572 item B11: there is no backup/restore, DR, rolling-upgrade or
schema-migration procedure. Schemas are `CREATE TABLE IF NOT EXISTS` files applied once, by the
compose initdb mounts and `deploy/db/init-domain-dbs.sh`. Nothing records which schema version a
database is at, and changing a released schema has no path except editing the original file, which
an existing database never re-runs.

**Decision:**
- *Manifest.* `deploy/db/migrations.json` lists each store's ordered migrations. It covers `udr`,
  `adrf`, and `charging` (CHF rating plus the BSS schemas: party, product catalog, subscriber,
  balance, roaming).
  - The existing schema file of each store is its first migration, left where it is, so the compose
    mounts and CI keep working unchanged. For `udr` and `adrf` that is 0001. For `charging` it is
    `deploy/db/charging/00..70`, numbered by file prefix.
  - Later migrations are new numbered files: `deploy/db/migrations/<store>/NNNN-*.sql`, or the next
    `deploy/db/charging/NN-*.sql`.
- *Runner.* `scripts/db/migrate.py` (Python standard library plus `psql`) has `status`, `up [--to]`
  and `baseline --to`.
  - Each applied migration is recorded in the store's `public.schema_migrations` with its file's
    SHA-256.
  - A migration runs in one transaction with its record (`psql --single-transaction`).
  - Exception: a migration listed under `non_transactional` runs without the wrapping transaction
    and is recorded afterwards. Only charging 0070 is listed, because `partman.run_maintenance_proc()`
    commits by itself.
  - `up` refuses (exit 2) on three conditions: an applied file was changed, a recorded version is
    gone from the manifest, or a pending version is below the newest applied one.
  - `baseline` records versions without running them. It is for databases the initdb scripts
    created, and it refuses a database that already has records.
- *Backup and restore.* `docs/operations/schema-migrations-and-backup.md` sets out the procedure:
  `pg_dump -Fc` per database, with the server's own client tools, and `pg_restore` into an empty
  server of the same image, then `migrate.py status`. It records one measured run.

**Rejected alternatives.**
- *Flyway, Liquibase or sqitch.* They add a JVM or Perl runtime, or another tool on every host, for
  what is three stores and a version table. Keycloak's own Liquibase stays Keycloak's.
- *Move the existing schema files into `deploy/db/migrations/`.* That would touch every compose
  mount, CI step, Dockerfile and test that names them, in a PR about adding a mechanism.
- *Run every migration non-transactionally.* That would lose the guarantee that a failed migration
  leaves nothing behind for the 15 that can run in a transaction.
- *A Python database driver (psycopg).* It would be a new dependency, and `psql` is already wherever
  these databases are administered.

**Disclosed.**
- Stores not covered yet: `operator_iam`, `orchestration`, `mediation`, the LI ADMF store and the
  MCP server store.
- `migrate.py up` is not wired into compose or Helm start-up. Databases are still created by the
  initdb scripts, and `baseline` bridges an existing one.
- Not built: point-in-time recovery (WAL archiving), scheduled backups and retention, a measured
  RPO/RTO (P11 is deferred by the maintainer), and a rolling-upgrade procedure across NF versions.
  B11 is therefore partly closed, not closed.
- A failure part-way through a `non_transactional` migration can leave part of it applied.
- The measured backup/restore uses tiny volumes (100,000 UDR rows, empty charging and ADRF
  schemas), so it says nothing about production restore times.

**Verified.**
- `scripts/db/test_migrate.py`: 12 unit tests with an in-memory executor, all passing on
  2026-12-12. They cover order, idempotence, `--to`, a failing migration (stops the run and is not
  recorded), a changed applied file, a late lower number, baseline then `up`, baseline refused on a
  recorded database, an unknown store, two files with one number, `non_transactional` parsing, and
  that the shipped manifest loads every store. CI's lint job runs them.
- Against a real PostgreSQL 16 with pg_partman 5.5.0 (the `deploy/docker/postgres-chf.Dockerfile`
  image, built locally), on 2026-12-12:
  - The first `up` on empty `udr`, `adrf` and `charging` databases applied all 16 migrations in
    10.8 s. A second `up` changed nothing, and `status` exited 0.
  - On plain `postgres:16`, charging 0070 failed for want of pg_partman and was left pending with
    nothing recorded.
  - A probe migration whose third statement failed left no table and no record. Once corrected, it
    applied (1 row). After its file was edited, `up` refused it.
  - `baseline --to 1` on a UDR database built with plain psql recorded 0001 without running it. A
    second `baseline` was refused.
  - `pg_dump -Fc` of the three databases (udr with 100,000 rows) and `pg_restore` into a fresh
    container of the same image all returned rc 0. Every table's live-row count matched the source,
    and `status` on the restored databases showed every migration applied. Timings are in the
    operations doc.
