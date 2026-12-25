## ADR-0892: The CDR table keeps one record for each service, and takes and gives records faster

**Date:** 2026-12-25. **Status:** Accepted, asked for by the user before v0.4.0: distributed, for maximum performance of both
writing and retrieval. Changes the table of ADR-0348 and the writer of ADR-0338 and ADR-0861.

**Context.** The unique key of `chf_cdr.cdr` had no rating group. Since ADR-0890 a session is charged for each service by its
own rating group, and one request (TS 32.290 `MultipleUnitUsage`) can report two of them. The second record of the request
replaced the first. The table lost records that way without any error; balances were right, as they do not use it. The writer sent
INSERT statements through the Doris frontend, about 1000 records/s for each connection.

**Decision.**

- **`rating_group` is part of the key** of `nfs/chf/schema.doris.sql`. The table stays spread by customer over 32 buckets for
  each day, and Doris spreads the buckets over its backends.
- **The CHF loads records with Stream Load** (`nfs/chf/src/cdr_loader.cpp`), 5000 at a time, and names the days they belong to:
  that name is what makes it fast. `doris_load_urls` lists the backends. They are used in turn, one that does not answer is passed
  over, and when none answers the CHF uses INSERT as before. An empty list means INSERT only.
- **A row that Doris refuses does not cost the others**: the part is halved until the bad row is alone; it goes to
  `refused.sql` as before.
- **The question for one customer's records names the days**, so that Doris reads only these.
- **Existing tables are migrated** by `deploy/db/doris/migrate-cdr-key.sh`, started by the Compose service
  `doris-schema-init`. It copies day by day, compares the counts of each day, swaps the tables in one step and keeps the old
  one as `cdr_before_adr0892`.

**Measured** with `scripts/benchmark/cdr-table/layouts.py` on 2026-12-25: 1 million records of 30 days and 100000 customers for each
layout, one Doris in a container with 8 GB, on a
laptop that also ran CI. So only large differences mean something.

| Layout | INSERT, 1 and 8 connections | Stream Load, 1 and 8 | bill of a month | one day | check of 50 sessions |
|---|---|---|---|---|---|
| old key | 831, 2059 records/s | 7443, 11180 | 47 ms | 22 ms | 86 ms |
| **new key** | 851, 1873 | 7742, 12398 | 28 ms | 14 ms | 84 ms |
| new key, bloom filter, 16 buckets | 814, 2101 | 5810, 18261 | 47 ms | 17 ms | 98 ms |

An earlier run reached 18891 records/s with Stream Load from 8 connections. The new key costs nothing, and the other layout
shows no gain that is larger than the noise, so the number of buckets stays. The variants with 64 buckets and with buckets by session were
not measured to the end.

**Rejected alternatives.**

- Buckets by session instead of by customer: a bill would have to read all buckets.
- Doris group commit: 47 records/s with one connection.
- INSERT that names the day: no faster.
- A limit by date for the check for missing numbers: 32 instead of 84 ms, but it would not see records lost early in a long
  session. The check runs in the background, so nobody waits for it.
- Changing the key in place: Doris cannot do that.

**Not done (disclosed).**

- Records that replaced each other before this change are lost. So the count of v0.3.3's test run may be too low.
- The migration needs disk space for a second copy. It refuses to run while a Routine Load job writes the table: stop the job
  and create it again from `routine_load.doris.sql`.
- Rows in the CHF's journal are JSON now. This CHF reads the older ones too; an older CHF does not read the new ones and would
  put them into `refused.sql`. So roll back while Doris runs.
- One backend was used in all measurements; several backends are tested with one that does not answer, not for their speed.
- Stream Load uses HTTP with a user and password, as the lab has it: no TLS to Doris.
- Amounts are stored with their full precision now, before with 6 decimals.
- The tool server (`tools/mcp-server`) shares the code and only reads.
- Without `cdr_journal_dir` a charging answer still waits for Doris, as before. In one integration run Doris took about 2 s, so
  an SMS was refused; its reservation was given back.

**Verified.** `tests/integration/test_cdr_doris_outage.cpp`, for INSERT and for Stream Load: two services of one request are two
records, a bad row does not cost the others, rows of an older CHF in the journal are stored, a backend that does not answer is
passed over, and records written while Doris is away are stored later. The migration: 44049 records of a used database in 35 s with
the same counts, and 20000 made-up ones with the same counts, sums and checksum. The phone tests pass: in the journal
test 204 records, none double, none missing, octets and money equal to the UPF's count and the balances.
