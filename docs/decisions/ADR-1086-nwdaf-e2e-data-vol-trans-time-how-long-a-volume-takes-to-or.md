## ADR-1086: NWDAF E2E_DATA_VOL_TRANS_TIME: how long a volume takes to or from a phone

**Date:** 2027-01-02. **Status:** Accepted (point 5 of the v0.6.0 scope, ADR-1024).

**Context.** An application that sends a large file, such as a model for machine learning, wants to know how long that takes for which phones. TS 23.288 V19.8.0 6.18 has the analytics for it; the NWDAF did not serve it.

**Decision.** `nfs/nwdaf/src/transfer_time.cpp`, statistics over `Nnwdaf_AnalyticsInfo` and `Nnwdaf_EventsSubscription`.

- The time is the volume divided by the throughput per UE (`DRB.UEThpDl`, `DRB.UEThpUl` of TS 28.552, for the 5QI if one is given) of the cell in which the phone was longest in that granularity period. The cell comes from the AMF's location reports, the throughput from the operations data (ADR-0741).
- With `repeatDataTrans` or `tsIntervalDataTrans`, the answer is one mean with its variance over all periods that were measured in the target period; without them, one time per granularity period.
- Classes of phones (`highTransTmThr`, `lowTransTmThr`), their places, order and `maxNumberUes` are served.
- `networkArea`, `qosRequ` and a volume are required. What cannot be served is answered with 400 and the attribute's name.
- The analytics is announced in the NRF only if the operations data is collected and cells are configured.

**Rejected alternatives.** The throughput of the charging records: it says what a phone used, not what it could have had. The delays that the SMF reports: this SMF generates them (`synth_delay_ms`).

**Limits.** No predictions. `appIds` and `dnns` are refused: the throughput of a cell is not known per application or data network. The way from the UPF to the application is not in the time. In the lab the operations data comes from a simulator (`simulators/oam-pm`, ADR-0740), so lab figures describe no real radio cell.

**Not served, because nothing in this core measures the input** (TS 23.288):

- `RELATIVE_PROXIMITY` (6.19): needs the phones' positions, speed and heading from applications; `Naf_EventExposure` of release 19 has no event for it.
- `LOC_ACCURACY` (6.17): needs a true position to compare with; the standard leaves open where it comes from.
- `WLAN_PERFORMANCE` (6.11): needs the signal strength that phones measured in Wi-Fi networks, from the operations system.
- `QOS_POLICY_ASSIST` (6.23): predicts the quality that a user perceives, and needs that quality from applications to learn from.
- `RED_TRANS_EXP` (6.13): its delays and losses are for a single phone (table 6.13.3-1, note 2). This core has no redundant transmission on N3, and the delay per session that the SMF reports is generated, not measured.
- `PFD_DETERMINATION` (6.16): finds new addresses of an application in traffic that the UPF recognised by other means. This UPF recognises an application only by the descriptions it was given, and reports volumes per session, not per flow.

The NWDAF does not announce these six in the NRF.

**Verified.** 2027-01-02: `NwdafTransferTime.*`, five tests without processes, and `NwdafTransferTimeE2e.TheTimeOfAVolumeComesFromTheMeasuredCell` with the real NRF, NWDAF and the simulator of the operations data, in which the test brings the AMF's location report. Not tried: a phone of UERANSIM whose place the real AMF reports.
