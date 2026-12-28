## ADR-0961: The CDR journal is on disk every second, however seldom Doris is written to

**Date:** 2026-12-28. **Status:** Accepted. For v0.4.0.

**Context.** On TESTMASTER, Doris wrote about 97 MB a second to the disk for 60 CDRs a second, because the CHF sends it a small load every second
(`cdr_flush_interval_ms` 1000). A longer interval makes fewer and larger loads. But the thread that sends them also forces the CDR journal to the disk
(ADR-0861), once in each interval. With 10 seconds, a host that loses power would lose up to 10 seconds of CDRs and not about one.

**Decision.** That thread now runs at least once a second and forces the journal to the disk each time. Doris still gets its load when
`cdr_flush_interval_ms` has passed or a batch is full. So the interval only says how far Doris may be behind.

`cdr_flush_interval_ms` stays 1000 as shipped until the longer interval has been measured. It needs the journal (`cdr_journal_dir`): without one, each
charging answer waits for Doris (ADR-0889).

**Verified (2026-12-28).** `CdrDorisOutage.TheJournalIsOnDiskLongBeforeDorisIsWrittenTo`: with an interval of 60 seconds and a batch of 1000, a CDR's journal
is forced to the disk within 5 seconds, while Doris does not have the CDR yet.

**Rejected alternatives.** A setting of its own for the journal: nobody should want to lose more than a second of CDRs. Force each CDR to the disk
before the answer: each charging request would wait for the disk.
