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

**Addendum 2026-12-05: writers never run the INSERT.** The first version let the writer whose row
made a batch due (full, or the flush interval passed) run that INSERT itself. On the mastermind-007
L3 run (500 UEs, batch 5000, flush 1000 ms, about 255 CDR/s), the SMF logged a steady ~59 "could
not reach CHF ... Timeout" per minute, about one per flush interval. A traced case, as reported by
the run's session:

- the CHF logged the Update;
- the SMF's 30 s client timeout fired exactly 30 s later;
- the retry with the same sequence number was answered in 50 ms.

The first reading was that the victim request waited for its INSERT and for every INSERT queued
ahead of it on the one Doris connection. **The Doris audit log does not support that.** On the run,
09:00-09:10 IST, there were 594 `INSERT INTO cdr`, one per flush, each of about 250-290 rows. Their
times were average 521 ms, p99 1,625 ms and maximum 2,047 ms (maximum 2,481 ms over about 18.9K
INSERTs). Nothing on the write path waits anywhere near 30 s. The cause of the ~1/s timeouts is
therefore **not established**: the match with the flush interval may be coincidence.

A diagnostic-only logging patch for `libs/sbi-core/src/http2_server.cpp` was given to the run. It
logs a handler taking >5 s, a response waiting >5 s for its strand, a response dropped because its
stream had closed, and a failing `nghttp2_submit_response`, whose return value is ignored today. The
patch is not part of this PR. Each hang (whatever its cause) also froze the SMF charging worker that sent it (ADR-0668) for 30 s. That is
about 30 of 64 workers at any moment, so the cost reached other sessions too.

Change:

- `write()` only appends and, when a batch is due, wakes the flusher thread.
- The flusher waits for the interval or for a full batch, whichever comes first.
- A writer flushes itself only when more than `kBackpressureBatches` (10) batches are buffered, so
  memory stays bounded when Doris cannot keep up and the slowdown reaches the callers.
- This is the "dedicated flusher thread" alternative rejected above. It is taken now because CHF
  request latency should never include a Doris round trip, whether or not it causes the timeouts.

Limits:

- `detect_gaps` (ADR-0668) still flushes inline, once per session at Release.
- The gain on the run is to be measured, not claimed. This change may not remove the ~1/s SMF
  timeouts, whose cause is open (see above).

Verified (2026-12-05, against a local Doris 4.1.3 with `nfs/chf/schema.doris.sql`, scratch
database):

- `CdrConcurrentWrites.AFullBatchIsFlushedByTheFlusherWithoutWaitingForTheInterval` passes:
  batch 4, interval 60 s, all 4 rows in Doris in 262 ms.
- `CdrConcurrentWrites.*`, `CdrGapDetection.*` and `CdrBatching.*` pass, 3 runs of 5/5.
- `ManyWritersLoseNoRowAndLeaveNoGap` took 1.9 s, against 70–164 s for the first version. This is a
  test-scale observation, not a benchmark.

**Measured on the run, 2026-12-05.** mastermind-007 restarted at 10:08 IST with the flusher-thread
change (this addendum) and the diagnostic sbi-core logging. Both measurements cover 10:18:32-10:26:33
IST.

| | Before (inline flush) | After (flusher thread) |
|---|---|---|
| SMF "could not reach CHF" timeouts | about 59 per minute | 0 since the restart |
| CDR rate | about 255 CDR/s | 281 CDR/s |

- Sequence gaps stayed at 0, and no URR re-arm was needed.
- The diagnostic logging recorded nothing: no slow handler, no late response, no dropped response.

So the inline flush on the request path *was* the cause. Exactly why it held a request past 30 s,
when no INSERT took more than 2.5 s, is still not explained. The SMF's timeout was also lowered to
5 s at the same restart, but that alone could not remove timeouts; it only makes each one shorter.
The diagnostic patch stays out of this PR.
