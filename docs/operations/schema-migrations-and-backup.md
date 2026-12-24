# Schema migrations, backup and restore (PostgreSQL stores)

ADR-0762, v0.4.0 track B11. This covers the three PostgreSQL stores in `deploy/db/migrations.json`:

| Store | Database | Migrations |
|---|---|---|
| `udr` | `udr` | 0001 = `nfs/udr/schema.postgres.sql`, then `deploy/db/migrations/udr/NNNN-*.sql` |
| `adrf` | `adrf` | 0001 = `nfs/adrf/schema.sql`, then `deploy/db/migrations/adrf/NNNN-*.sql` |
| `charging` | `charging` (CHF rating and the BSS schemas) | `deploy/db/charging/NN-*.sql`, in numeric order; 0070 runs without a transaction |

Not covered yet: `operator_iam`, `orchestration`, `mediation`, the LI ADMF store and the MCP server
store. They are still created only by their initdb scripts. Doris and Valkey are not PostgreSQL and
are out of scope.

## Migrations

`scripts/db/migrate.py` needs `psql` on the PATH and no Python packages. Each store's connection
URL comes from `--url`, from its variable (`MIGRATE_URL_UDR`, `MIGRATE_URL_ADRF`,
`MIGRATE_URL_CHARGING`), or from libpq's `PG*` variables plus the store's database name.

```bash
python3 scripts/db/migrate.py status                 # every store: applied / pending / CHANGED
python3 scripts/db/migrate.py up --store udr         # apply what is pending, in order
python3 scripts/db/migrate.py up --store udr --to 3  # stop after 0003
```

- Each migration runs in one transaction together with its row in `public.schema_migrations`
  (version, file, SHA-256, time). A failure leaves neither the change nor the row.
- A migration listed under `non_transactional` (charging 0070, which calls
  `partman.run_maintenance_proc()`) runs without that transaction and is recorded only once it
  succeeds. A failure part-way through can leave part of it applied.
- `up` refuses to run, with exit 2, if an applied migration's file changed, if a recorded migration
  is no longer in the manifest, or if a pending migration is numbered below the newest applied one.
- To change a schema, add a new numbered file. Never edit a migration that has been released.

### A database created before the runner existed

Databases made by the compose initdb mounts or `deploy/db/init-domain-dbs.sh` already contain the
schema but have no `schema_migrations` rows. Record what they contain without running it again:

```bash
python3 scripts/db/migrate.py baseline --store udr --to 1
python3 scripts/db/migrate.py baseline --store charging --to 70
python3 scripts/db/migrate.py baseline --store adrf --to 1
```

`baseline` refuses a database that already has recorded migrations.

Or in one step, for a store with `initdb_through` in the manifest: `up --adopt` records what the
initdb scripts made, then applies the rest. An empty database gets everything (ADR-0874).

## Backup and restore

Use the PostgreSQL client tools of the server's major version. For the `postgres-chf` image, that
means running them inside the container. Use the custom format (`-Fc`), one file per database:

```bash
docker exec <pg-container> pg_dump -U postgres -Fc -d charging > charging-$(date -u +%Y%m%dT%H%MZ).dump
```

To restore into an empty server of the same image (the `charging` dump needs the `pg_partman`
extension, so restore it into `postgres-chf`, not plain `postgres:16`):

```bash
docker exec <new-container> psql -U postgres -c "CREATE DATABASE charging"
docker exec -i <new-container> pg_restore -U postgres -d charging --exit-on-error < charging-....dump
python3 scripts/db/migrate.py status --store charging --url postgresql://postgres@<host>:<port>/charging
```

The dump includes `public.schema_migrations`, so a restored database reports every migration as
applied, and later `up` runs continue from there.

### Measured once (2026-12-12, laptop, Docker, `postgres:16` + pg_partman 5.5.0)

| Database | Content | Dump | Size | Restore | Check after restore |
|---|---|---|---|---|---|
| `udr` | schema + 100,000 `udr_amf_context` rows | 0.22 s | 611,569 B | 0.81 s | live-row counts per table equal; 100,000 rows |
| `charging` | schema only (14 migrations), partitions premade | 1.08 s | 557,177 B | 2.62 s | live-row counts per table equal |
| `adrf` | schema only | 1.27 s | 4,917 B | 0.10 s | live-row counts per table equal |

These are tiny volumes, so they don't predict a production restore time.

## Not built yet

- Point-in-time recovery (WAL archiving).
- Scheduled backups and a backup retention policy.
- A disaster-recovery run with a measured RPO or RTO (P11, geo-redundancy, is deferred by the
  maintainer).
- A rolling upgrade without interruption. With one: `lab-installation.md` (ADR-0874).
- Wiring `migrate.py up` into Helm start-up. In compose the service `db-migrate` does it (ADR-0874).
