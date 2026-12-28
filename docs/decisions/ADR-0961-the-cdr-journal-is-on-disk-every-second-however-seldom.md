## ADR-0961: The CDR journal is on disk every second, however seldom Doris is written to

**Date:** 2026-12-28. **Status:** Accepted. For v0.4.0.

**Context.** On TESTMASTER, Doris wrote about 97 MB a second to the disk for 60 CDRs a second, because the CHF sends it a small load every second
(`cdr_flush_interval_ms` 1000). A longer interval makes fewer and larger loads. But the thread that sends them also forces the CDR journal to the disk
(ADR-0861), once in each interval. With 10 seconds, a host that loses power would lose up to 10 seconds of CDRs and not about one.

TESTMASTER then measured 10 seconds against 1 second at 20 calls a second (65 CDRs a second): no difference, 81 and 76 MB a second, 3.5 and 3.7
loads a second. `CdrWriter::flush_pending()` went on until no row was left. A load takes about 0.3 seconds, in which some 20 new CDRs arrive, so under
traffic one small load followed the other and the interval never counted. By the code, two more things followed: the journal was not forced to the disk
while this went on, and a bill, which sends the waiting CDRs first, could wait for as long as there was traffic.

**Decision.**
1. A thread of its own forces the journal to the disk every second. The first version did it in the thread that sends the CDRs; a slow load held it up.
2. The thread that sends the CDRs sends one request in a turn, when `cdr_flush_interval_ms` has passed or a batch is full. What arrives meanwhile waits for the next
   one. So the interval says how far Doris may be behind.
3. A bill and the search for missing CDRs send the rows that wait when they ask, and not those that come later.

`cdr_flush_interval_ms` stays 1000 as shipped until the longer interval has been measured. It needs the journal (`cdr_journal_dir`): without one, each
charging answer waits for Doris (ADR-0889).

**Verified (2026-12-28).** `CdrDorisOutage.TheJournalIsOnDiskLongBeforeDorisIsWrittenTo`: with an interval of 60 seconds and a batch of 1000, a CDR's journal
is forced to the disk within 5 seconds, while Doris does not have the CDR yet. `CdrDorisOutage.UnderTrafficTheIntervalHolds`: about 400 CDRs
a second for 8 seconds with an interval of 2 seconds give no more than 5 requests to Doris, the
journal is forced to the disk at least 6 times, and a bill during that traffic has all CDRs written before it and causes no more than 3 requests.
The disk figures with this version are not measured yet; TESTMASTER repeats its measurement.

**Rejected alternatives.** A setting of its own for the journal: nobody should want to lose more than a second of CDRs. Force each CDR to the disk
before the answer: each charging request would wait for the disk.
