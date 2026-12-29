## ADR-0965: The search for missing CDRs no longer cuts the loads into Doris into small ones

**Date:** 2026-12-29. **Status:** Accepted. For the version after v0.4.0. Completes ADR-0961.

**Context.** ADR-0961 made `cdr_flush_interval_ms` hold in the thread that sends the CDRs. TESTMASTER measured again at 20 calls a second (65 CDRs a
second), five minutes each: 1.94 loads a second with 1 second and 1.80 with 10 seconds, about 35 rows in each. So the interval still had no effect.

The cause is `CdrGapChecker` (ADR-0858). Every second it looks for missing CDRs of the sessions that ended, and first sends all waiting CDRs to Doris,
because a CDR that still waits would be reported as missing (ADR-0668). It went on until no ended session was left. A query takes about 0.1 seconds,
in which more sessions end, so it sent a handful of CDRs again and again. No CDR was lost or stored twice; the disk had more to write.

**Decision:** The search runs once per `cdr_flush_interval_ms`, at least 1 second apart, and takes only the sessions that had ended when it began. The
next ones wait for the next search. So Doris gets at most about two requests per interval from both threads together; a full batch, a bill and a stop
still send at once. The CHF writes the interval and the batch size in force into its log at the start.

A missing CDR is therefore reported up to one interval later than before.

**Verified (2026-12-29).** `CdrDorisOutage.SessionsThatEndAllTheTimeDoNotShortenTheInterval`: for 8 seconds sessions end one after the other, at least 5 ms apart, each with
one CDR missing, with an interval of 2 seconds. Doris gets no more than 10 requests, and each missing CDR is reported once. With the old loop the
test fails with 51 requests. The other tests of `test_cdr_doris_outage.cpp` pass. The disk figures of a loaded system are not measured with this version.

**Rejected alternatives.** Search without sending the waiting CDRs first: they would be reported as missing. Remember for each session when its last CDR
reached Doris: more state for each session, for a search that may well wait. A setting of its own: nothing gains from a search more often than the loads.
