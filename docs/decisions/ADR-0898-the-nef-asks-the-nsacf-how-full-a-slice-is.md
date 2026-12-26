## ADR-0898: The NEF asks the NSACF how full a slice is

**Date:** 2026-12-25. **Status:** Accepted. Reference point N82, step 8 of the N1 to N100 program.

**Context.** The NSACF counts the phones and sessions of each slice and reports them to who subscribes. Only the DCCF did. An
application function (AF) that asked the NEF for it got a refusal, so a slice customer could not see how full its slice is.

**The procedures**, TS 29.522 clause 4.4.2, network slice status reporting (TS 23.502 4.15.3.2.10): subscribe, change, one-time
report, notify, unsubscribe.

**Decision.**

- The AF uses the MonitoringEvent API (TS 29.122) with `NUM_OF_REGD_UES` or `NUM_OF_ESTD_PDU_SESSIONS`. The NEF makes the
  subscription at the NSACF (`Nnsacf_SliceEventExposure`) and sends the AF each report.
- Reports come when a threshold is reached or periodically, as a number or a percentage. With `maximumNumberOfReports` 1 and
  `immediateRep` the report is in the answer (200) and nothing is kept.
- PUT and PATCH of the AF change the subscription at the NSACF first. DELETE, expiry and the last report end it there.
- An AF names the slice by its S-NSSAI, or by an AF service identifier. NEF setting `af_services` holds the slice of each
  identifier. NEF setting `nsacf_base_url` is the NSACF; empty means not offered.
- If the NSACF does not take the request the AF gets 502 and the NEF keeps nothing.
- The NSACF now reports the percentage beside the number, and ends a subscription at its `expiry`. Before, it ignored that time.

**Verified** on 2026-12-25: 5 new unit tests, and 4 new integration tests with the real NRF, NEF and NSACF and a scripted AF: one-time
reports in both formats, threshold reports before and after a PATCH and none after DELETE, periodic reports that end with the
last one, refusals, and an NSACF that is down.

**Not done (disclosed).**

- One NSACF. The NEF does not add up the reports of several (TS 29.522 NOTE 7).
- The NEF does not know which AF is trusted: any AF may name a slice by S-NSSAI, and see its load.
- After the threshold is reached the NSACF reports each further change above it, not only the first one.
- The feature eNSAC (phones with at least one session) and `addnMonTypes` are not built. An AF that asks for the same slice in two
  formats is not refused (NOTE 5).
- Subscriptions are in memory at both NFs. After a restart of the NSACF the AF gets no reports until it subscribes again.

**Rejected alternatives.** Through the DCCF: TS 29.522 names the NSACF, and the DCCF would be one more NF that can fail. A
percentage computed by the NEF: only the NSACF knows the maximum of the slice.
