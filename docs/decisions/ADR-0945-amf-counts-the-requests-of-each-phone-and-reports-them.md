## ADR-0945: AMF counts the requests of each phone and reports them (SIGNALLING_MEASUREMENT_UE_RELATED_REPORT)

**Date:** 2026-12-27. **Status:** Accepted. For the version after v0.4.0 (user decision: the missing NWDAF parts on a branch of their own).

**Context.** Signalling storm analytics (TS 23.288 6.22) need to know how many requests each UE sends. TS 29.518 has an event for it,
SIGNALLING_MEASUREMENT_UE_RELATED_REPORT, and the AMF did not count anything per UE.

**Decision.**

- The AMF counts for each subscription and reports once per its `repPeriod` (trigger PERIODIC): per UE and type (initial, mobility and periodic
  registration, service request, UL NAS transport) the requests and those it refused. A period without any is reported too.
- Only a request whose UE is certain counts: authenticated, or with a valid integrity check. Anybody can send one that merely names a UE.
- At most 1000 UEs in a notification; more go in further ones with the same time. Without a subscription nothing is counted and no lock is taken.
- Another trigger, no `repPeriod`, or a `twList` is refused with 400. The other events keep their rules: PERIODIC is stored and not reported.

**Verified** on 2026-12-27. `AmfEventExposure.Signalling*`; with the real NRF, UDR, UDM, AUSF and AMF and the test gNB
`AmfNgapTestGnb.RegistrationIsNotifiedToNamfEventExposureSubscribers`: one registration, one counted request.

**Not done (disclosed).**

- Requests refused before the UE is certain (failed authentication, an unknown 5G-GUTI or 5G-S-TMSI) are in no count, although a storm can consist of them.
- No response times, unanswered requests, reasons, posterior requests, state changes, timers, DNNs or slices of the UE. No SIGNALLING_MEASUREMENT_REPORT
  (between NFs). The SMF has no such report.
- Handovers and other N2 messages without a UE's NAS message do not count, nor do deregistrations: the enumeration has no type for them.
- The counts are in the memory of one AMF. What was counted before a restart is lost; the subscription is not.
- One mutex for all counts; its cost under load is not measured.

**Rejected alternatives.** Counting in the OpenTelemetry metrics: they are not per UE, and a label per SUPI would be personal data in the monitoring.
