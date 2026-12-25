## ADR-0861: Charging records are kept on disk until Doris has them

**Date:** 2026-12-23. **Status:** Proposed.

**Context.** CDRs that Doris had not taken were only in the CHF's memory (ADR-0829). A CHF killed during a
Doris outage lost them, and past 200,000 rows the oldest were lost. Gap BSS-03 of ADR-0860.

**Decision:**

1. With `cdr_journal_dir` (`config/chf.json`) every CDR is written to a file there before the charging answer
   is sent. A file is deleted once Doris has all its rows.
2. A starting CHF sends what an earlier one left. Sending a row twice is safe: the `cdr` table's UNIQUE KEY
   replaces it by itself.
3. Past `cdr_outage_buffer_rows` a row leaves the memory and is sent from the disk later. Nothing is lost.
4. A row Doris refuses for good goes to `refused.sql` in that directory, for an operator. If Doris says OK but
   stores fewer rows than it was sent, each is sent again by itself; before, they were only logged.
5. One CHF per directory: a second one does not start. The directory is readable by its owner only.
6. Compose keeps it in the volume `chf_state`, Helm in a volume claim, with the `Recreate` strategy.

**Not done (disclosed).**

- `cdr_journal_dir` is empty in `config/chf.json`, for a CHF started by hand: it warns at start and works as
  before. TESTMASTER must set it.
- The files are forced to disk about once per flush interval (1 s), not per CDR. A CHF that dies loses
  nothing; a host that loses power can lose about the last second.
- If the disk is full, the CDRs are held in memory only, and this is logged.
- A CHF still does not start while Doris is away (ADR-0829), so the replay waits for Doris.
- Its cost under load is not measured. The Helm templates were not rendered: no `helm` here.

**Verified (2026-12-23).** `CdrJournal` (4 tests) with a real Doris behind a relay: a process with the CHF's CDR
writer stores 10 CDRs, Doris goes away, it writes 20 more with room for 6 and is killed; the next one stores all 30,
none twice. The same outage without a kill, a file cut off by a crash, a second owner, and deletion of stored
files. `CdrDorisOutage` (4) and the CDR retention, gap and concurrency tests (5) pass. Not tested: killing the
whole `chf` program under charging load.

**Rejected alternatives.** Requiring the event bus (ADR-0355): a Kafka cluster only for this. PostgreSQL as an
outbox: one more transaction for every CDR on the database that holds the balances.

**Update 2026-12-24.** With a buffer smaller than ten batches, a burst pushed the oldest rows out of the memory although Doris
worked: later stored from the journal, lost without one. Rows now leave the memory only while Doris is away; otherwise the
writer waits for Doris. `CdrDorisOutage.ABurstPastTheBufferLosesNothingWhileDorisWorks` fails with the code of before.

**Update 2026-12-25 (ADR-0889).** With the journal the records go to Doris in batches and the charging answer no longer waits for it.

Gap BSS-03 is closed: the whole `chf` was killed under charging load while Doris was away, and nothing was missing or double
(`scripts/test/journal-in-containers.sh`, result in ADR-0889).

**Update 2026-12-25 (ADR-0892).** The records go to Doris with Stream Load, and the rows in the journal are JSON; older rows are still read.
