## ADR-0946: NWDAF SIGNALLING_STORM: which AMF gets too many requests, and from which phones

**Date:** 2026-12-27. **Status:** Accepted. For the version after v0.4.0 (user decision: the missing NWDAF parts on a branch of their own).

**Context.** SIGNALLING_STORM (TS 23.288 6.22) tells which NF gets an abnormal number of requests, and who sends them. Since ADR-0945 the AMF
reports how many requests each UE sends.

**Decision.**

- The NWDAF subscribes to these counts of the AMF through the DCCF, for any UE, once per `report_period_seconds`, and keeps per report the sum of each UE.
- A storm is more requests at one AMF than `sigFreqThr`, or more than `ueNumThr` UEs with more than `ueReqThr` requests each, in any stretch of
  `thrPeriod` within the target period (TS 29.520 table 5.1.6.2.108-1: "higher than"). `thrPeriod` must be a multiple of the report period.
- A request without a threshold gets those of the operator (`signalling_storm`, on the operator screen). 10000 requests, 10 per UE and 100 UEs a
  minute are values of ours, not of the specification. They need to be set for each network.
- Told per AMF: the UEs above their threshold, and of the worst stretch the number of requests and its growth. No storm: nothing is told or notified.

**Verified** on 2026-12-27. `NwdafSignallingStorm.*`; with the real NRF and NWDAF `NwdafSignallingStormE2e.TheUesThatCauseAStormAreNamed`, where the
test brings the AMF's report. The AMF's side is tested in ADR-0945. Both together, through the DCCF and with phones, are not tried yet.

**Not done (disclosed).**

- Only storms that UEs cause at an AMF. Storms between NFs, at the SMF, the NRF or the SCP are not seen: nothing here counts those requests.
- Requests refused before the UE is certain are not in the counts (ADR-0945), so a storm of failed logins is not seen.
- No groups, DNNs, slices, areas, NF sets, timers, priority or capacity, and no predictions. `sigGrowthRate` is left out when the number fell.
- A consumer cannot tell "no storm" from "no counts yet": in both cases nothing is told.
- Each busy UE takes about 30 octets per report in Valkey for the observation window: by calculation 180 MB for 100,000 UEs active every minute of an
  hour. Not measured. `report_period_seconds` 0 switches it off.
- Nothing acts on it: neither the AMF nor the SMF asks for these analytics.

**Rejected alternatives.** A learned normal level instead of thresholds: there is no recorded traffic of a real network to learn from.
