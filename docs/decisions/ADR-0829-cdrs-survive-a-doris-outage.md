## ADR-0829: CDRs survive a Doris outage

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** PostgreSQL clients did not reconnect after the outage of the v0.3.3 main run (ADR-0828),
so the Doris clients were checked too. The CHF's `CdrWriter` opened one connection at start-up and
never another: after a Doris restart every CDR was logged as lost until the CHF was restarted. The
NWDAF's feature store reader had the same fault for ABNORMAL_BEHAVIOUR. The ADRF already reconnects.

A CHF writing only to the event bus (`cdr_direct_insert` false) is not affected.

**Decision:**

1. `CdrWriter` closes a connection that broke and opens it again, at most once a second.
2. Rows Doris does not take are held in memory, up to `cdr_outage_buffer_rows` (`config/chf.json`,
   default 200,000), and sent again every second. Past that the oldest are lost, and the log counts
   them. Only the flusher thread tries, so charging requests do not wait for Doris.
3. Sending a batch again is safe: the `cdr` table's UNIQUE KEY replaces a row by itself.
4. Doris' frontend answers before its backends do, so a refusal is also tried again, for about five
   minutes. Then the rows go one by one, and only those still refused are lost and logged. This also
   keeps the first CDRs of a day whose partition Doris has not created yet; they were lost before.
5. The gap check at Release is skipped while rows are held: they would be reported as missing.
6. The NWDAF's reader connects again and repeats its read once.

**Not covered (disclosed).**

- Held rows are in memory: a CHF that stops or is killed during the outage loses them. The event
  bus is the durable path (ADR-0355).
- At the main run's 84 CDRs a second the default buffer lasts about 40 minutes.
- A session released during the outage gets no gap check later.
- A row refused for good holds back the rows behind it for up to five minutes.
- A CHF or NWDAF that cannot reach Doris at start-up still exits.

**Rejected alternatives.**

- Hold the rows on disk: a second store to size, secure and replay; the event bus already does it.
- Stop charging while Doris is away: the CDR store must not stop calls and data (ADR-0058).

**Verified.** `CdrDorisOutage` (3 tests) against a real Doris behind a relay that is cut and restored:
ten CDRs before, ten during and ten after, all stored once, with and without batching; past a buffer
of 6 the oldest are lost. They fail without reconnecting and holding. The 6 tests of
`test_cdr_retention.cpp` pass. The NWDAF change was built, not run through an outage.
