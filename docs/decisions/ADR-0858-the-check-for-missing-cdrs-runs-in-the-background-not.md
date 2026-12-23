## ADR-0858: The check for missing CDRs runs in the background, not inside a release

**Date:** 2026-12-23. **Status:** Accepted.

**Context.** When a charging session ends, the CHF checks that Doris has every CDR of it and raises an alarm when one is
missing (ADR-0282). It did so inside the Release request: it flushed the CDR batch to Doris and queried it before it
answered. In a local trial with calls and SMS the SMSF got through about two SMS outcomes a second, some of them after its
3 s timeout, and 72 of 338 SMS charges were settled when the trial ended. The SMSF drops outcomes when 1,000 wait, so at
load SMS would not have been charged. Every release over Nchf waited the same way, data sessions included.

**Decision.** `CdrGapChecker` does the check on its own thread. A release only puts the session in a queue. Once a second
the checker flushes and asks Doris about up to 500 sessions in one query. The alarm and the
`chf_cdr_sequence_gap_total` counter are the same. While Doris is away the sessions wait and are checked when it is back;
before, they were never checked. The queue holds 200,000 sessions; past that the oldest are not checked, and that is logged.

**Consequences.** The alarm comes about a second later. Sessions still queued when the CHF is killed are not checked; at a
normal stop they are. As before, sessions charged over Diameter and CAP are not checked.

**Rejected alternatives.** More SMSF workers: it hides the wait and loads Doris more. No check when batching is on: a
missing CDR is lost revenue.

**Verified.** `CdrDorisOutage.SessionsReleasedDuringAnOutageAreCheckedForGapsAfterIt`: with Doris cut off a release does
not wait, nothing is reported, and after the outage exactly the session with a hole is reported, once.
`CdrGapDetection` and the other `CdrDorisOutage` tests pass unchanged. In the same trial after the fix, 338 of 338 SMS charges
were settled with no timeout and nothing left reserved. Not measured: a run of hours.
