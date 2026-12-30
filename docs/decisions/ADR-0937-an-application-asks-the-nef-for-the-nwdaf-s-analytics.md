## ADR-0937: An application asks the NEF for the NWDAF's analytics

**Date:** 2026-12-27. **Status:** Accepted. For the version after v0.4.0 (user decision: the missing NWDAF parts on a branch of their own).

**Context.** An application function (AF) outside the core gets analytics only through the NEF (TS 23.288 6.1.1.2, 6.1.2.2). Our NEF did not offer
`AnalyticsExposure` (TS 29.522 4.4.14), so nothing the NWDAF knows could leave the core.

**Decision.** The NEF offers the API `3gpp-analyticsexposure`: `fetch`, and subscriptions to create, replace and delete. Each subscription of the
AF is one at the NWDAF (`Nnwdaf_EventsSubscription`); its notifications come back to the NEF, which passes them on.

- **Who.** A GPSI or an external group is turned into the SUPI or the internal group by the UDM, and SUPIs in results into GPSIs. A user for whom
  the UDM names no GPSI is not told. No SUPI goes to the AF, also not in the lists of UEs inside the performance data.
- **What is hidden.** Setting `analytics_exposure`: `hide_dnn_and_slice` and `hide_network_area`, both on as shipped. The UPF is never named
  (TS 29.520 table 5.1.6.2.46-1, NOTE 1).
- **Errors.** As in TS 29.522 table 5.6.5.3-1. No data at the NWDAF is 500 `UNAVAILABLE_DATA`, an empty answer 204. A subscription that the NWDAF
  refuses to end stays at the NEF too.
- `nwdaf_base_url` names the NWDAF; without it the API answers 501. Both settings are on the operator screen of the NEF.

**Verified** on 2026-12-27. `NefAnalytics.*` with a scripted NWDAF and UDM. With the real NRF, NEF and NWDAF:
`NefAnalyticsE2e.AnAfLearnsWhereItsPhoneWasAndIsToldAgain` (fetch, notification, and the end of the subscription at the NWDAF).

**Not done (disclosed).**

- One NWDAF, from the configuration; the NEF does not look for one per analytics ID at the NRF.
- Geographic and civic areas are refused; an area is given in tracking areas or cells. `nsLevelThrds` and `nsiIdInfos` are refused.
- Subscriptions are in memory: after a restart of the NEF the old ones stay at the NWDAF until they end there.
- With the area hidden, `locArea` is there and empty, because the API demands it. The load of a slice names the slice in any case.

**Rejected alternatives.** To let AFs ask the NWDAF directly: it would give them SUPIs and cells. To show slice and area unless hidden: what leaves
the core should be the operator's choice, not an oversight.
