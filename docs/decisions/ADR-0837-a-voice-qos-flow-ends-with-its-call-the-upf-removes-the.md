## ADR-0837: A voice QoS flow ends with its call: the UPF removes the flow's rules

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** A call gets its own voice QoS flow through an AF session at the PCF (ADR-0745, phase 2).
Nothing takes it away again. The PCF forgets the AF session without telling the SMF, the SMF has no
release of a single flow, and the UPF ignores Remove PDR and Remove URR while it answers "accepted".
The flow would stay until the PDU session ends. This ADR records the fix, which comes in three parts:
UPF, SMF, PCF. This is the UPF part.

**Decision:**

1. A Session Modification Request's Remove PDR, Remove URR and Remove QER (TS 29.244 V19.6.0 7.5.4.6,
   7.5.4.8, 7.5.4.9) remove the rules of a service data flow. They are applied before the Create PDRs
   of the same request, so an ID can be used again at once.
2. The response carries a Usage Report for each removed URR (7.5.5.2, IE type 78) with the trigger
   TERMR and what was not reported before, so the last seconds of a call can be charged.
3. A Remove PDR or Remove URR for a rule that is not a service data flow's is rejected.
4. Remove QER goes by its QER ID. Before, any Remove QER took away the session's own QER, and with it
   the session's rate limit, whatever ID it named.

**Verified.** Debug build, locally; the full suite and the sanitizers are left to CI.

- `UpfSdf.ARemovedFlowReportsItsUsageAndLeavesTheRestAlone` and
  `UpfSdf.TheRemoveIesOfAModificationTakeOneFlowAway` in
  `tests/integration/test_upf_sdf_classifier.cpp`.

**Disclosed.**

- Nothing sends these messages yet. The SMF and PCF parts follow.
- The rules are tested, the complete N4 exchange is not: a UPF with a datapath needs kernel privileges
  that the tests do not have.
- The session's default PDR and URR cannot be removed on their own.
- The Usage Report has no Start Time and End Time, like the other reports of this UPF (7.5.5.2 asks for
  both).
- Without a datapath the UPF accepts the request and reports no usage, as for every other rule.
- A request that is rejected for one rule keeps the changes already made for the others.

**Rejected alternatives.**

- *Close the flow's gates instead of removing it.* The GBR resources would stay reserved, and after
  eight calls the PDU session would have no room for another flow.
- *Wait for the PDU session to end.* The IMS session lasts as long as the phone is registered.
