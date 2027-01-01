## ADR-1067: A session that uses nothing does not bring a speed limit forward

**Date:** 2027-01-01. **Status:** Accepted. User-directed: "yes, change the speed limits in v0.6.0". For v0.6.0. Builds on ADR-0833 and ADR-0950.

**Context.** A spending counter holds the grant of each open session, also of one that uses nothing (ADR-0950). In the v0.5.0 run on the test machine a phone had an idle IMS session beside its data session. It was slowed down at 0.80, 1.84 and 2.80 GB in place of 1, 2 and 3 GB; with the data session alone the first two steps came at 0.96 and 1.92 GB. What was charged was right.

**Decision:**

- **`countsIdleSessions`** for each entry of `policy_counters` in the CHF's settings, a field on the operator's screens. Without it: true, as before.
- **False:** what a session holds waits until the session first reports use. Then all of it counts, as in ADR-0950. A session that ends unused never counts.
- The shipped counter `speed-limit` has false. A counter that limits money keeps true: there, late is worse than early.
- Calls over CAP report use only at their end, so they count at once with either value.

**Limits.**

- A step can come late by what a session uses before its first report, for each such session; the SMF reports at 80 % of the first grant. Later grants of a session in use count at once, so there a step comes up to one grant early.
- Use is judged for the whole session: once one rating group is used, the grants of all its groups count.
- A session in use that falls idle keeps its last grant counted until it ends.
- A price that asks for `counter.speed-limit` (ADR-1004) sees the same status as the PCF.
- Each new entry made on the screens counts idle sessions unless the operator turns it off. Nothing stops an operator from turning it off for a limit on money; the field says not to.

**Verified:** `N28SpendingCounters.AThrottledBundleStepsDownThroughTheShippedSpeedLevels` with the real NRF, CHF and PCF and the shipped counter: two sessions that hold grants and use nothing, with a limit of one grant, change no speed; then each step comes where usage plus one grant reaches it; the end of the unused session changes nothing. The other two tests of that program keep a counter without the field and pass unchanged. Not yet tried with a phone.

**Rejected alternatives.** *Count only reported use:* a step would be late by up to a grant all the time, not only at the start. *Leave out IMS sessions:* an idle data session has the same effect, and a used voice session should count. *The same for all counters:* a limit on money could then be passed.
