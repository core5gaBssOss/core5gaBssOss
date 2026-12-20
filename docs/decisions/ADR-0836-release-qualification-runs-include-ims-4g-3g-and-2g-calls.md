## ADR-0836: Release qualification runs include IMS, 4G, 3G and 2G calls and SMS

**Date:** 2026-12-20. **Status:** Proposed. User-directed (2026-12-20): "Make sure that TESTMASTER
test all IMS/4G/3G/2G/SMS calls."

**Context.** Each release is qualified by one end-to-end run (ADR-0744), from the release after
ADR-0751 with two network slices. No rule asks for calls or messages. The run of v0.3.3 is under way
on TESTMASTER and keeps its tagged build, so nothing is added to it.

**Decision.** The first qualification run of a release that contains the parts below tests all of them
on TESTMASTER. A part that is not in the release is listed in the results as not tested.

| Traffic | What the run does | Needs first |
|---|---|---|
| 5G voice (IMS) | Phones register and call each other: answered, cancelled, not reachable, ended by the network. Each call gets its own voice QoS flow and is charged per minute. | The CSCFs and calls (ADR-0824, ADR-0825, ADR-0831, ADR-0832, ADR-0835), N5 voice QoS, voice charging, an IMS phone as traffic source |
| 4G voice | Charging requests for calls from an IMS on Diameter Ro | Diameter Ro with time units in the CHF |
| 3G and 2G voice | Prepaid calls over CAP and location updates over MAP | The simulated switch |
| SMS | Messages over 5G NAS and over IMS, delivered and charged; 4G SMS charging over Diameter Ro | The message centre, SMS over NAS and IMS, SMS charging |

For every kind of traffic the run shows:

1. Attempts, successes and failures, with the reason of each failure.
2. One closed charging record for each charged call or message, with no gap and none lost.
3. Balances that match: what was charged equals duration or message count times the price.
4. No call, voice QoS flow or reservation left open when the traffic has stopped.
5. Calls where the money runs out, which must end.
6. Speech packets arriving in both directions of an IMS call, with the number lost. The v0.3.3 run sends
   voice media in one direction only.

The share of each kind of traffic and the totals are set before the run, after a short calibration,
and published with the results.

**Disclosed.**

- Nothing of this is tested on TESTMASTER by this decision. It is a requirement for a later run.
- 4G, 3G and 2G are tested at their charging and signalling interfaces, with simulated network nodes.
  This project has no 4G core and no 2G or 3G radio, and UERANSIM simulates 5G only.
- The traffic sources for calls and messages do not exist yet. Each comes with its build step.
- No speech quality is measured.

**Rejected alternatives.**

- *Add the traffic to the running v0.3.3 test.* That build has no CSCFs, and the run would no longer
  qualify its tag.
- *A separate test for voice and SMS only.* It would not show that data and voice charging work side by
  side on the same balances.
