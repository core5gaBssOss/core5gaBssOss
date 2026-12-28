## ADR-0953: A policy update during the set-up of a session waits and is applied

**Date:** 2026-12-28. **Status:** Accepted. Found in the v0.4.0 pilot, for v0.4.0.

**Context.** The SMF asks the CHF for the first grant after it has the PCF's decision and before it makes the N4 session. That grant can take a
policy counter over a step (ADR-0833). The CHF then tells the PCF, and the PCF sends its updated decision (TS 29.512 4.2.3.2) while the SMF still
sets the session up. The SMF stored it, logged "cannot be enforced -- no N4 session recorded", and went on with the first decision. In the
pilot 2 of 2 sessions whose first grant crossed a step ran at 10 Mbps in place of 1 Mbps until they ended. Charging was right.

**Decision.**

1. From the moment a session has its smContextRef until its set-up ends, the PCF's updated decisions wait in the SMF
   (`nfs/smf/src/policy_during_setup.hpp`), in their order. The PCF gets its 204.
2. Before the N4 session is made, the SMF takes the session AMBR from what waits. The UPF enforces that rate from the first packet, and the UE and
   the gNB are told the same rate.
3. When the set-up is over and decisions wait, 20 ms later, each of them goes the way of any other: its rate to the UPF, its PCC rules into a PDU session
   modification. One that comes meanwhile waits behind them. If the session did not come about they are dropped.
4. At most 16 wait for one session; another gets 503 with NF_CONGESTION.
5. An updated rate changes only its own members of the SM context (`SmContextStore::merge`). Before, the SMF wrote back the whole context as it was
   before the N4 message, so an answer of the gNB that came in between could be lost (by reading; not
   seen).

**Not done (disclosed).** The PCF's request to end the policy association (`/terminate`) during a set-up is handled as before, at once. A rate that
changes after the set-up is still not told to the UE and the gNB; the UPF enforces it. Decisions that wait are lost when the SMF stops, as is the
session that is being set up.

**Verified (2026-12-28).** `SmfVoiceSdfFlow.ADecisionThatComesDuringTheSetUpIsApplied` with real NRF and SMF processes and a scripted PCF, CHF and
UPF: the CHF causes the update before it answers. The N4 session is made with 1 Mbps, and the voice rule that the update removes leaves the UPF. With
the SMF from before this change the test fails: 10 Mbps, and the rule stays.

**Rejected alternatives.** Look at the stored update once after the N4 session is made: one that comes between that look and the end of the set-up
is lost in the same way, and so is the first of two. Answer the PCF with an error so that it asks again: our PCF does not, and TS 29.512 does not
say that it has to. Let the PCF's message wait for the set-up: the CHF's answer can depend on it, so both could wait for each other.
