## ADR-0938: NWDAF DN_PERFORMANCE: the traffic rate per DNN and slice from the UPF's usage reports

**Date:** 2026-12-27. **Status:** Accepted. For the version after v0.4.0 (user decision: the missing NWDAF parts on a branch of their own).

**Context.** DN_PERFORMANCE (TS 23.288 6.14) tells how well a data network serves the users: traffic rate, packet delay, packet loss. The NWDAF
already collects the usage reports of the UPF for UE_COMMUNICATION (ADR-0756). Delay and loss are measured nowhere: the delays in the SMF's
QOS_MON reports are made up for the lab (ADR-0379), and the AF's own performance data (table 6.14.2-1) is not collected.

**Decision.** The NWDAF computes statistics of the **traffic rate** per DNN and S-NSSAI, and says no to the rest by name.

- A rate is what one PDU session sent and received, both directions together, from one usage report to the next. Times without traffic do not
  count (NOTE 3 of table 6.14.3-1 for the minimum; used for all but the aggregate). The average is weighted by time.
- `avgTrafficRate` and `maxTrafficRate` as a rule. `aggTrafficRate` (all UEs, over the whole time observed), `varTrafficRate`, `minTrafficRate`
  and `numOfUe` belong to later features and are given only to a consumer that names such a subset in `listOfAnaSubsets`.
- The order by average or maximum rate, the DNN and S-NSSAI filters and the maximum number of objects are applied.
- A subscription starts the collection of its SUPIs at the SMF, the same one that UE_COMMUNICATION uses.

**Verified** on 2026-12-27. `NwdafDnPerformance.*`; with the real NWDAF and NRF
`NwdafUeCommunicationE2e.UpfUsageReportsBecomeUeCommunicationStatistics`, which now asks for both.

**Not done (disclosed).**

- No packet delay and no packet loss. A request for them is refused with 400, not answered with invented figures.
- For UEs named by SUPI only. Any UE and groups are refused: the SMF passes on usage reports for one SUPI at a time.
- Per DNN and S-NSSAI only: not per application, application server, DNAI, UPF or area, and no spatial or temporal granularity.
- No `reportThresholds`, no predictions. A request without a subscription for the SUPI finds only what was collected before.
- A short burst is averaged over the reporting period (`ue_communication.report_period_seconds`, 10 s).
- The rates were tried with reports sent by the test, not yet with a phone's traffic through the UPF.

**Rejected alternatives.** To use the SMF's delays: it would show made-up figures as the performance of the network. To answer "any UE" from the
UEs that happen to be collected: the figure would look complete and not be.
