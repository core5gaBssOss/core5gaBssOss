## ADR-0672: CHF batch CDR insert runs outside the writer lock; a short Doris load is reported

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** With CDR batching on (ADR-0338), `CdrWriter::write()` appended a row under
`mutex_`, and the writer that filled a batch ran the Doris INSERT while still holding `mutex_`.
Every other CHF request that writes a CDR waited for the INSERT. The mastermind-007 L2 run
(2026-12-04, 500 UEs) showed:

- `doris_be` was the top CPU user;
- the CDR rate fell from 109/s to 64/s;
- the CHF and SMF were nearly idle.

Each Doris INSERT into the merge-on-write `cdr` table takes hundreds of milliseconds, and the CHF
waited on it.

A second problem appeared while testing this change. A freshly created Doris had no partition yet
for the day's rows. It answered the INSERT with OK and loaded fewer rows than were sent. The writer
logged nothing, so those CDRs were missing from the store with no trace.

**Decision.**

1. **Two locks.**
   - `mutex_` guards only the batch: `pending_`, `last_flush_`, `in_flight_` and `stopping_`.
   - `conn_mutex_` serializes every use of the connection: inserts, gap checks, retention and
     queries.
   - `flush_pending()` takes the batch under `mutex_` and runs the INSERT under `conn_mutex_`
     alone, so other writers keep appending meanwhile.
   - Rows are rendered (BER, escaping) outside both locks.
2. **`flush()` waits for in-flight batches.** It flushes, then waits until no batch taken by
   another thread is still being inserted. `detect_gaps` (ADR-0668) and the destructor rely on this:
   the gap check sees every row this writer has written.
3. **A pure escape function** replaces `mysql_real_escape_string`. That call reads connection
   state that a query on another thread updates. For a UTF-8 connection with backslash escapes
   (Doris' default), the replacement escapes exactly the same bytes: NUL, `\n`, `\r`, `\`, `'`,
   `"` and `\x1a`. A multi-byte UTF-8 sequence never contains them.
4. **A short load is logged.** After each batch INSERT, `mysql_affected_rows` is compared with the
   rows sent; a shortfall is logged at error level with the number of missing CDRs.

Disclosed limits:

- **Batches can land out of order.** Two batches taken by different threads may be inserted in
  either order. Nothing depends on row order; the gap check waits for both.
- **The filling writer still waits.** The writer whose row fills a batch runs that INSERT itself,
  so it waits for Doris; only the others are freed.
- **The escape assumes a UTF-8 connection** with backslash escapes. A connection with
  NO_BACKSLASH_ESCAPES, or a non-UTF-8 multi-byte charset, would need the real call again.
  Neither is used.
- **A short load is reported, not repaired.** The missing rows are not retried.

**Rejected alternatives.**

- *A dedicated flusher thread doing every INSERT.* It serializes the same way and adds a hand-off.
  It remains an option if the filling writer's wait matters.
- *Keep `mysql_real_escape_string` under `conn_mutex_`.* Writers would then wait for the INSERT
  again, the very thing this removes.

**Verified** (2026-12-04, this branch, against a private local Doris `apache/doris:all-in-one-4.1.3`
with `nfs/chf/schema.doris.sql`):

- `CdrConcurrentWrites.ManyWritersLoseNoRowAndLeaveNoGap`: 8 threads write 250 rows each (batch
  64, flush every 50 ms). After `flush()`, every session has no gap and all 2,000 rows are there.
  It passed 3 runs out of 3.
- `CdrConcurrentWrites.EscapedValuesRoundTripUnchanged`: a value containing every escaped character
  is written and read back unchanged.
- `CdrGapDetection.SeesUnflushedRowsAndStillReportsARealHole` (ADR-0668) passes.
- The first run against the freshly started Doris lost rows. The table had no partition yet for
  the day, and the old writer loses them the same way. The affected-rows check now reports this.
- The concurrency test checks correctness, not speed. It cannot fail against the old single-lock
  code, which was correct, only slower. The throughput gain is to be measured on the mastermind-007
  run, not claimed here.
