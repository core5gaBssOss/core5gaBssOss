## ADR-0900: The NSSF avoids a full slice with the NWDAF's load figures

**Date:** 2026-12-25. **Status:** Accepted. Reference point N34, step 8 of the N1 to N100 program.

**Context.** The NWDAF computes the load of each slice, and no NF used it to decide anything. The NSSF allowed a slice until the NSACF
refused the phone that was one too many.

**The procedures**, TS 23.501 clause 5.15.5.2.1 (B) with TS 23.288 clause 6.3: the NSSF uses the load level of slices when it determines
the Allowed NSSAI of a registration.

**Decision.**

- NSSF setting `slice_load`: `enabled` (off as shipped), `nwdaf_base_url`, `max_load_percent` and `poll_interval_seconds`.
- The NSSF asks the NWDAF for `SLICE_LOAD_LEVEL` of its slices each interval (Nnwdaf_AnalyticsInfo), not during a request. So a slow
  NWDAF never delays a registration.
- At a registration a slice at or above the limit goes to `rejectedNssaiInTa`, as long as another requested slice is allowed. If all are
  full they stay allowed, and the NSACF decides: a load figure alone never leaves a phone without service.
- Figures older than three intervals are not used.

**Verified** on 2026-12-25: 3 new unit tests, and one new integration test with the real NRF and NSSF and a scripted NWDAF: the full slice is
avoided, and allowed again when its load is lower.

**Not done (disclosed).**

- Our own AMF asks the NSSF for a PDU session, not at a registration. So the effect is there for an AMF that asks at registration, and
  was not tried with a phone.
- A PDU session is not steered. TS 23.501 allows a choice between slice instances by load; the NWDAF here has no load per instance.
- The NSSF does not notify AMFs about a congested slice (TS 23.501 5.15.19), and does not use service experience or dispersion.
- The NWDAF needs `slice_quotas` in its settings, or it reports no load. Polling is used, not a subscription.

**Rejected alternatives.** To ask during each request: the registration would wait for analytics. To refuse a full slice in every case: the
NSACF counts exactly and already does that.
