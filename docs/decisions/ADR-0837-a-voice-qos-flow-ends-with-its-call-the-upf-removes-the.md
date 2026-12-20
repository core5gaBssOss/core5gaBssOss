## ADR-0837: A voice QoS flow ends with its call: the UPF removes the flow's rules

**Date:** 2026-12-20. **Status:** Proposed.

**Context.** A call gets its own voice QoS flow through an AF session at the PCF (ADR-0745, phase 2).
Nothing takes it away again. The PCF forgets the AF session without telling the SMF, the SMF has no
release of a single flow, and the UPF ignores Remove PDR and Remove URR while it answers "accepted".
The flow would stay until the PDU session ends. This ADR records the fix, which comes in three parts:
UPF (decisions 1 to 4), SMF (5 to 10) and PCF (11 to 13).

**Decision:**

1. A Session Modification Request's Remove PDR, Remove URR and Remove QER (TS 29.244 V19.6.0 7.5.4.6,
   7.5.4.8, 7.5.4.9) remove the rules of a service data flow. They are applied before the Create PDRs
   of the same request, so an ID can be used again at once.
2. The response carries a Usage Report for each removed URR (7.5.5.2, IE type 78) with the trigger
   TERMR and what was not reported before, so the last seconds of a call can be charged.
3. A Remove PDR or Remove URR for a rule that is not a service data flow's is rejected.
4. Remove QER goes by its QER ID. Before, any Remove QER took away the session's own QER, and with it
   the session's rate limit, whatever ID it named.

5. SMF: a PCC rule that is null in the PCF's update ends its flow (TS 29.512 V19.7.0 4.2.6.1; a rule the
   update does not name stays). The SMF first removes the flow's rules from the UPF, then sends one
   PDU SESSION MODIFICATION COMMAND: "delete existing QoS rule" and "delete existing QoS flow
   description" for the UE (TS 24.501 V19.8.0 9.11.4.13, 9.11.4.12), and the QoS Flow to Release List for
   the radio (TS 38.413 9.3.4.3, cause NAS "normal release").
6. The last usage goes to the CHF at once, on the flow's own rating group. With cumulative usage
   reporting, the default, the SMF also repeats it in the session's Release: the CHF settles a session
   on that message (ADR-0804), so a call reported only in an Update would be free.
7. When the AMF does not take the command, the flow stays marked as not synchronized with the UE (TS
   23.502 4.3.3.2 step 1d), and the next modification carries its release.
8. A flow keeps its position (and so its PDR, QER, URR and QoS rule IDs) while others come and go. A new
   flow takes the lowest free position, never one that the same message releases.
9. A flow is dropped only when the radio names it as failed. Before, any answer that did not list it
   dropped it, so the answer to one call's release would have dropped the next call.
10. A PCC rule whose content changed (a new port after a hold) is replaced: the old flow ends and the
    same command brings the new one. Before, the change was ignored.
11. PCF: when an AF session is deleted, the PCF sends the SMF an update with null for its PCC rules,
    QosData and ChargingData (TS 29.512 4.2.6.1, TS 23.502 4.16.5.2).
12. When the AF changes its media components (Npcf_PolicyAuthorization_Update), the PCF sends what is new
    or changed and null for what is gone. A component with the flow status REMOVED has no rule.
    An uplink filter ("permit in", RFC 6733 4.3.1) becomes the "permit out" form that N7 and N4 take.
13. Every rule of an AF session gets a precedence no other rule of the PDU session has, from the operator's
    value on. The UE takes two equal ones as an error (TS 29.512 4.2.6.2.1 NOTE 2).

While at it, a charged flow added to a running session now has its usage reports charged. They were
discarded because the SMF did not know the flow's URR; only the Release carried its usage.

**Verified.** Debug build, locally; the full suite and the sanitizers are left to CI.

- `UpfSdf.ARemovedFlowReportsItsUsageAndLeavesTheRestAlone` and
  `UpfSdf.TheRemoveIesOfAModificationTakeOneFlowAway` in
  `tests/integration/test_upf_sdf_classifier.cpp`.
- `tests/conformance/test_pdu_session_modification.cpp` and `test_smf_pcc_flows.cpp`: the N1 and N2 bytes
  (derived by hand from the specifications), the positions, the N4 removal.
- `SmfVoiceSdfFlow.ARemovedPccRuleTakesItsFlowOffTheUpfTheUeAndTheAnAndIsCharged` in
  `tests/integration/test_smf_voice_sdf_flow.cpp`: the real SMF, PCF and NRF with a scripted UPF, AMF and
  CHF, including a UE that cannot be reached at first, and the Release.
- `PcfMediaPolicy.*` in `tests/conformance/test_pcf_media_policy.cpp` and
  `PcfIntegration.PccRulesFollowTheAfSessionThroughChangeAndDelete` in
  `tests/integration/test_pcf_policy_control.cpp`: two calls on one PDU session, a changed port, one call
  ending, with a scripted SMF.

**Disclosed.**

- The P-CSCF does not open AF sessions yet, so no real call uses this. That is the next step.
- The SMF and the UPF are each tested against a scripted peer, not against each other.
- A changed rule gets a new QoS flow instead of "modify existing QoS rule", so the radio sets the bearer
  up again and the media can lose a moment.
- The AF gets 204 also when the SMF cannot be reached; the PCF logs it and does not try again.
- All packet filters go to the UE, also those without `packetFilterUsage` (since ADR-0745).
- A UE that missed the command gets it with the next modification, not already when it wakes up.
- The CHF answers the last usage with a new grant, as for every Update, and keeps that money reserved
  until the PDU session ends.
- TS 32.291 has no trigger type called "termination of service data flow"; the SMF sends FINAL on the
  used unit container. That is this project's reading.
- If the UPF does not answer the removal, the flow still ends for the UE and the radio. The UPF keeps its
  rules, and a later flow at the same position can be refused.

**Rejected alternatives.**

- *Close the flow's gates instead of removing it.* The GBR resources would stay reserved, and after
  eight calls the PDU session would have no room for another flow.
- *Wait for the PDU session to end.* The IMS session lasts as long as the phone is registered.
