## ADR-0942: NWDAF PDU_SESSION_TRAFFIC from volumes per flow, and calls in the UPF's usage reports

**Date:** 2026-12-27. **Status:** Accepted. For the version after v0.4.0 (user decision: the missing NWDAF parts on a branch of their own).

**Context.** PDU_SESSION_TRAFFIC (TS 23.288 6.20) tells whether a phone sends in a session what the policy expects there. It needs volumes per flow, and
the UPF told only volumes per session (ADR-0661). These lacked the flows with a URR of their own (ADR-0745), such as calls, so UE_COMMUNICATION,
DN_PERFORMANCE and DISPERSION counted too little.

**Decision.**

- UPF: counts of its own per flow description of the session's SDF PDRs, and of what the flows' URRs took. They are apart from charging: quota, usage
  reports to the SMF and bills use what they used before. They only grow while the session lasts, also when a call ends, because the NWDAF takes a
  smaller number for a restart. At most 256 descriptions per session; a flow that has ended makes room, else a new one is counted in the session only.
- `USER_DATA_USAGE_MEASURES` tells the whole session, and with `granularityOfMeasurement` `PER_FLOW` also each flow that had traffic, by `flowInfo`.
- The NWDAF asks for `PER_FLOW` and has one collection for all four analytics.
- PDU_SESSION_TRAFFIC as statistics for UEs named by SUPI, one entry per UE, DNN and S-NSSAI: the volume of the flows that the request describes, and
  of the others, each list by descending volume. What the UPF has no rule for is one volume without a description.
- Two descriptions are the same if their text is, but for spaces.

**Verified** on 2026-12-27. `UpfSdf.TheVolumePerFlowOutlivesItsRuleAndUrr`, `UpfSdf.FlowsWithoutARuleMakeRoom`, `UpfUsageExposure.*`,
`NwdafPduSessionTraffic.*`; with the real UPF and packets `UpfIdleDatapath.TheUsageReportHasTheSessionAndItsFlows`; with the real NWDAF
`NwdafUeCommunicationE2e.UpfUsageReportsBecomeUeCommunicationStatistics`.

**Not done (disclosed).**

- No applications (`appId`) and no domains (`domainDescs`), which the UPF does not detect; no packets counted; no area; no any UE and groups.
- `trafficFilters` (flows chosen by the subscriber) are refused by the UPF.
- Descriptions that mean the same in other words are taken for different flows.
- Each packet of a described flow takes the lock of the classifier once more. What that costs has not been measured.
- Not tried with a simulated phone from end to end.

**Rejected alternatives.** The volumes of the URRs as they are: flows of one rating group share a URR, and it goes with the call.
