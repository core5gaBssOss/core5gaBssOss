## ADR-1007: The balance writes the answer to a request once

**Date:** 2026-12-30. **Status:** Accepted.

**Context.** The balance keeps the answer to each request with an `Idempotency-Key` for 7 days (ADR-0862). It inserted the key first, so that
a second request waited, and wrote the answer into the row at the end. Each request left a dead row. In the run of 8 million CDRs after v0.4.0
`balance_mgmt.idempotent_request` had 8.56 million inserts and as many updates. Its vacuums took 80 to 257 s, wrote up to 1.88 GB of WAL and
started checkpoints; in two of the five, commits took so long that 63 calls failed.

**Decision:** A request takes a transaction lock on its key (`pg_advisory_xact_lock`), looks for an answer, and inserts the row with the answer
at its end. A concurrent request with the same key waits for the lock and gets the first answer. Nothing is updated.

**Rejected alternatives.**

- A lower fillfactor: the update stays in its page, but the dead rows and the second WAL record stay too.
- Partitions by day with `DROP`: the primary key would have to contain the day, and then the key alone is not unique. It can still
  come for the deletion after 7 days, which is a `DELETE`.
- Only a larger `max_wal_size`: fewer checkpoints, the same vacuum.

**Verified.** `IncludedAmount.ARequestThatComesManyTimesAtOnceTakesOnce` (30 at once). In 37 tests of the balance the table had 12 inserts and no
update. `scripts/test/packages-in-containers.sh`: 435 charges, 0 wrong.

**Not done.** No load run yet: that calls no longer fail in a vacuum is expected, not shown. PostgreSQL also vacuums a table that only grows
(`autovacuum_vacuum_insert_scale_factor`), with less work. `balance_mgmt.audit_record`, whose vacuum fell together with 6 failed calls, is unchanged.
