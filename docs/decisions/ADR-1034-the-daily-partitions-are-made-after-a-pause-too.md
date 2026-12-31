## ADR-1034: The daily partitions are made after a pause too, and Doris makes no statistics of the records

**Date:** 2026-12-31. **Status:** Accepted. Both before the load run of v0.5.0.

**Context.** Two faults of the databases that show only with time.

- **After a pause.** pg_partman makes new daily partitions of a table only while the table gets data. After seven days without a row, the next row went into the DEFAULT partition, and so did all others from then on. There was no error. Amounts and records stayed right, but the table grew in one piece, and old days could not be taken away. A new installation that is first used after a week has the same.
- **Statistics.** Doris reads whole columns of a table for its query planner, again when the table has grown. In the 10 million run of v0.4.0 this took 51 to 91 seconds an hour until 7 million rows were near, then 481 to 951, then 2,786, and the processor had under 5 % left. No call failed.

**Decision:**

- Migration 75 lets pg_partman make the partitions whether there is data or not. Where rows are in a DEFAULT partition, it moves them to the partitions of their days.
- The CDR table has `auto_analyze_policy = disable`. The schema sets it at each start, so an existing table gets it too.

**Rejected alternatives.**

- *Statistics at night only.* A network has traffic at night, and the time that a scan takes grows with the table.
- *No statistics for any table.* The others are small, and reports join them.

**Limits.**

- The move runs while the CHF is stopped by the upgrade. 67,000 rows took under two seconds; millions were not tried.
- That the processor stays free with the setting is to be shown by the load run of v0.5.0. Here it is shown that Doris leaves the table alone.
- Large reports over the CDR table may choose a slower plan. `ANALYZE TABLE cdr WITH SYNC` by hand is still possible.
- pg_partman's own job writes `cannot drop portal` after each run, when its work is done. It is harmless.

**Verified.** 2026-12-31:

- `scripts/test/partitions-after-a-pause.sh`: 7 of 7. It shows the fault first, then the migration.
- Two equal tables of 200,000 rows in Doris 4.1.3: the plain one got its statistics within two minutes, the one with the setting none.
