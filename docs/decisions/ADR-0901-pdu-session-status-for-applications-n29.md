## ADR-0901: PDU session status for applications (N29)

**Date:** 2026-12-25. **Status:** Accepted. Reference point N29, step 8 of the N1 to N100 program.

**Context.** The SMF could report the start and the end of PDU sessions, and nobody asked it for an application. An AF that asked the NEF for
`PDN_CONNECTIVITY_STATUS` was refused.

**The procedures**, TS 23.502 clause 4.15.3.2.3 steps 1 to 3c and 6e to 6f, TS 29.503 clause 5.5.2.2, TS 29.522 clause 4.4.2: AF to NEF to
UDM to SMF for the subscription; the SMF reports to the NEF directly, and the NEF to the AF.

**Decision.**

- NEF: `PDN_CONNECTIVITY_STATUS` goes to the UDM (Nudm_EventExposure) with the DNN the AF names. The SMF's notification
  (NsmfEventExposureNotification) becomes `pdnConnInfoList`: status, DNN, type and IPv4 address. The SUPI stays inside the network. If no
  SMF can be asked, the AF gets an error, and the NEF keeps nothing.
- UDM: it forwards the subscription to each SMF of the new setting `smf_base_urls`, with the NEF's address for the reports, and ends it
  there when the NEF ends it. Our SMF does not register itself at the UDM, so the UDM cannot know the serving one.
- SMF: `pduSessType` is in its notifications. A subscription now ends at its `expiry` and after `maxReportNbr` reports; both were
  accepted and ignored for these events.

**Verified** on 2026-12-25: 3 new unit tests, and one new integration test with the real NRF, UDR, UDM, AUSF, PCF, SMF, AMF and NEF and a
scripted gNB and UPF: a registered phone starts and ends a session, and the AF is told both. A subscription for another DNN and an ended one
report nothing; one with a limit of one report ends after it; an unknown phone number is refused.

**Not done (disclosed).**

- A session that is already up is not reported at the start of the subscription (features IERSR and ERIR).
- With several SMFs the limit of reports counts at each SMF. A change of the subscription at the UDM (PATCH) does not reach the SMFs.
- An SMF that starts later than the subscription does not get it. Our SMF keeps its subscriptions over a restart (ADR-0873).
- No report of a changed radio type, no IPv6 prefix towards the AF (TS 29.122 has addresses only), and no groups of phones.
- N29 for NIDD: the SMF's side only, as before.

**Rejected alternatives.** The NEF asks the SMFs itself: TS 23.502 gives this event to the UDM. To register the SMF at the UDM first
(Nudm_UECM): needed for N10 in full, a change of its own.
