## ADR-0817: Balance audit record partitioned by day and charging Postgres autovacuum tuned for append-heavy tables

**Date:** 2026-12-19. **Status:** Proposed. Accepted only if the A/B run below shows a gain.

**Context.** The v0.3.3 main run on the test machine (build 8c6da321, 250 UEs, started
2026-12-19 06:53:44Z) slowed as its tables grew. Measured by the session driving that machine,
read-only, at 15:11Z:

- 5,115-5,160 CDR/min from 07Z to 11Z, then about 4,800 at 12Z and about 4,670 at 13-14Z (-9%).
- SMF-to-CHF timeouts: 22 by 11:20Z, 147 by 15:11Z (0 gave up), in bursts. The largest burst
  was 85 between 14:30Z and 15:10Z.
- An alert at 14:41:58Z (CHF SBI timeouts up 80 in ten minutes). It coincided with autovacuum of
  `balance_mgmt.audit_record` (14:40Z, 6.2M rows) and of `reserve_balance_p20261219` (14:48Z,
  4.2M rows). In the same period `doris_be` CPU rose from about 42% to about 90%.

The correlation is measured; the cause is not. That build serves balance management on one thread
(fixed on `main` by ADR-0808), so any CPU taken from it slows every grant.

Two facts from the repository:

- `balance_mgmt.audit_record` (`deploy/db/charging/41-balance-lossless.sql`) is one unpartitioned
  table. Balance management writes a row with a JSONB `after_snapshot` for every mutation
  (`bss/balance-management/src/store.cpp`, `write_audit`), so it is the largest table in the run.
  `topup_balance`, `adjust_balance` and `reserve_balance` are already partitioned by day under
  pg_partman (ADR-0392).
- `postgres-chf` (`deploy/docker/docker-compose.yml`) runs with PostgreSQL's default autovacuum
  and memory settings: a table is vacuumed after 20% of it changed (or, for inserts, 20% of it was
  added), `shared_buffers` is 128 MB and `max_wal_size` is 1 GB.

**Decision:**

1. `balance_mgmt.audit_record` is `PARTITION BY RANGE (recorded_at)` with a DEFAULT partition,
   and joins the pg_partman set in `70-partition-management.sql`: daily, 7 premade, no
   retention. Its primary key becomes `(recorded_at, id)`, because PostgreSQL requires the
   partition key in it. `id` still comes from `audit_record_id_seq`, so it stays unique. The audit
   row stays in the same transaction as the balance change it records (ADR-0060).
2. `postgres-chf` starts with these settings. They are candidate values for the A/B run, not
   measured ones:
   - `autovacuum_vacuum_scale_factor=0.05`, `autovacuum_vacuum_insert_scale_factor=0.02` and
     `autovacuum_analyze_scale_factor=0.05`: smaller, more frequent passes;
   - `autovacuum_vacuum_cost_limit=2000`: each pass finishes sooner (default 200);
   - `shared_buffers=1GB`, sized for a 16 GiB lab machine;
   - `max_wal_size=4GB`: fewer forced checkpoints under a steady write load.

No code, route, body or configuration key changes. The service's own test schema
(`bss/balance-management/schema.sql`) is unchanged; the deployed schema is in `deploy/db/charging/`.

**A/B run (to accept or reject this ADR).** On one machine, the same UE count and traffic for
each arm, run for at least 4 hours so the tables reach vacuum-triggering size:

- A: `main` as it is.
- B: A plus this ADR.
- C: B plus the multi-threaded BSS services (ADR-0815, ADR-0808 already on `main`).

Compare CDR/min per hour, SMF-to-CHF timeouts, reserve p99 latency, autovacuum durations
(`pg_stat_user_tables`, `log_autovacuum_min_duration`) and Postgres CPU. The results, whatever
they are, are recorded here as a dated update; the settings are kept only where B beats A.

**Disclosures.**

- **Existing deployments** keep their unpartitioned `audit_record`: the DDL is
  `CREATE TABLE IF NOT EXISTS` and the init scripts run only on an empty volume. Migrating one is
  a manual, operator-run step: rename the old table, create the partitioned one, copy the rows
  across in batches, then register it with pg_partman. No script for it ships with this ADR. The
  live test-machine run is not touched.
- **Helm** has no charging PostgreSQL chart. An operator's managed PostgreSQL needs the same
  settings applied there.
- **Retention** stays unset, as for the other charging tables (ADR-0283 reasoning, restated in
  `70-partition-management.sql`).
- `autovacuum_vacuum_cost_limit=2000` makes each pass use more I/O while it runs. The A/B run
  measures whether that helps or hurts.

**Verified (2026-12-19, local).** The `postgres-chf` image (postgres:16 + pg_partman 5.5.0) built
from `deploy/docker/postgres-chf.Dockerfile` and initialised from `deploy/db` with the new
settings. `70-partition-management.sql`'s own check passed, `partman.part_config` lists six
tables, and `audit_record` had 16 child partitions. The `write_audit` INSERT shape went into
`audit_record_p20261219`, and an `entity_type`/`entity_id` lookup with a `recorded_at` bound was
pruned to one partition's index (`Subplans Removed: 7`). `SHOW shared_buffers` and
`SHOW autovacuum_vacuum_insert_scale_factor` returned 1GB and 0.02. No load test has been run yet.

**Rejected alternatives.**

- **Normalizing the balance tables.** They hold TMF654 resource shapes. Splitting them adds joins
  to every request; the measured cost is write volume and vacuum, not redundancy.
- **Moving the audit trail out of PostgreSQL** (event bus or Doris). It would break ADR-0060's
  rule that the audit row commits with the change it records.
- **More balance-management containers on the test machine.** They would compete for the same
  CPU and the same PostgreSQL. One process using all cores (ADR-0808) comes first; horizontal
  scaling belongs to the Kubernetes design.
- **Per-table autovacuum storage parameters** instead of server-wide ones. On a partitioned table
  they must be set on each partition, including those pg_partman creates later; server-wide values
  on a database that serves only charging are simpler. Revisit if the A/B shows other tables
  suffer.

**Update 2026-12-30.** Taken into v0.5.0. In the 8 million CDR run of v0.4.0, which has neither the partitions nor the settings, two short phases of slow commits cost 62 calls their answer in time. One of them came minutes
before autovacuum passes over `audit_record` and `idempotent_request` (4.4 million rows each) ended, the other with a checkpoint forced by the default `max_wal_size` (ADR-0991). The cause is still inferred, not shown: the v0.5.0 load run has to show it.
`idempotent_request` stays one table; it is emptied of keys older than 7 days.
