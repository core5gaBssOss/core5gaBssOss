## ADR-0939: The SMF refuses sessions under congestion and says how long to wait

**Date:** 2026-12-27. **Status:** Accepted. For the version after v0.4.0 (needed by ADR-0940).

**Context.** An SMF may refuse session requests of a congested DNN or slice and give the phone a back-off time (TS 23.501 5.19.7.3, 5.19.7.4). Ours
could not: a refused phone tried again at once. The NWDAF's analytics on this (TS 23.288 6.12) had nothing to report on either.

**Decision.**

- Setting `congestion_control` of the SMF, on its operator screen, empty as shipped: for a DNN, a slice, or a DNN on a slice, how many new sessions
  a minute this SMF takes, and the range of the back-off time. 0 sessions refuses all.
- A request above that gets PDU SESSION ESTABLISHMENT REJECT with the Back-off timer value (GPRS timer 3, TS 24.008 table 10.5.163a) and 5GSM cause
  #26 (DNN), #69 (slice) or #67 (both). To the AMF it is 503 `DNN_CONGESTION` or `S_NSSAI_CONGESTION` (TS 29.502 table 6.1.7.3-1).
- The time is random within the range, "so that deferred requests are not synchronized". It is rounded up to what the timer can say.
- Never refused: emergency sessions, priority users (`priorityUserInd`), and sessions that the phone has already and moves here.
- The check comes after the subscription and before anything is set up at the UPF, NSACF, PCF or CHF. Refused requests do not count.
- `Nsmf_EventExposure` has the event SMCC_EXP: for each request of a UE, what it asked and, if refused so, the time and the kind of control.

**Verified** on 2026-12-27. `SmfCongestion.*` (conformance tests); with the real SMF
`SmfCongested.ASessionAboveTheLimitIsRefusedWithABackOffTime`.

**Not done (disclosed).**

- The limits are the operator's. The SMF does not find out by itself that a DNN is congested, and counts for itself, not for all SMFs together.
- Minutes follow each other from the first request on, so up to twice the number can come within 60 seconds across two of them.
- Requests to establish only: no refusal of modifications, no release of running sessions with a back-off time.
- Sessions that this SMF serves for an anchor elsewhere (I-SMF, V-SMF) are not limited here.
- No indication that the home network is congested (5GSM congestion re-attempt indicator), so the phone applies the slice's timer in this network.
- The SMF does not ask the NWDAF for the experience of a phone to choose its time.
- The AMF's own congestion control (5GMM cause #22, #67, #69) is not built. Not tried with a simulated phone: whether UERANSIM keeps to the timer is
  unknown.

**Rejected alternatives.** One fixed time: all refused phones would return in the same second. HTTP 429 or `Retry-After` for the AMF: the phone has to
wait, not the AMF.
