## ADR-0856: Charged VoNR, VoLTE, 2G, 3G and SMS traffic for the load runs

**Date:** 2026-12-23. **Status:** Accepted.

**Context.** The v0.4.0 run on TESTMASTER is to charge voice, SMS and data for 100,000 subscribers. UERANSIM gives
data and simulated IMS media over 5G only. Nothing produced IMS calls, 2G/3G calls or SMS at a rate.

**Decision.** `tools/service-traffic-gen` makes them at a fixed rate, from one settings file
(`scripts/e2e-voice/service-traffic.json`), with the same calls for the same seed.

| Service | Way in | Told apart by |
|---|---|---|
| VoNR, VoLTE | Diameter Ro at the CHF (TS 32.260 5.3.2.2, SCUR), with the IMS-GWF's own client | `Access-Network-Information` (TS 32.299 7.2.1): `3GPP-NR-FDD`, `3GPP-E-UTRAN-FDD`; rating groups 12 and 13 |
| 3G, 2G | CAP at the CHF (TS 29.078): InitialDP, ApplyCharging, ApplyChargingReport | the CAMEL service key, 21 and 20 |
| SMS | Nsmsf_SMService at the SMSF, then the SMSC, UDM and UDR; the recipient acknowledges | the CHF's `sms_rating_group` |

It counts completed, cut short, refused and failed calls and the seconds reported per service, and the SMS delivered,
so a run can be compared with the CDRs and the balances. `seed-voice-data-offering.sh` prices each service.

**Not done (disclosed).**

- A call's length is reported, not waited for. There is no SIP, radio or voice packet in these calls: "VoNR" and
  "VoLTE" here mean charging of such a call at the CHF. SIP calls through the P-CSCF and S-CSCF have their own tests
  and are not part of this load.
- The IMS-GWF itself does not send `Access-Network-Information` yet, so real calls cannot be priced by radio.
- An InitialDP as the CHF reads it has no radio type: 2G and 3G differ only by the service key that the operator gives them.
- The CHF keeps one open CAP call per SCTP association; a second one on the same association replaces the first. The
  generator uses an association per worker. A real MSC sends many calls on one association, so this is a limit
  of the CHF that needs its own change.
- When the CHF gives no more time in a CAP call it sends nothing, so the generator waits for the answer timeout.
- For SMS the generator is the AMF: the SMSF's `amf_base_url` must point at it, it does not check the SMSF's
  token, and phones are always reachable.

**Rejected alternatives.** Writing CDRs into the store: it would test nothing (ADR-0337). SMS charging requests sent straight
to the CHF: the SMSF's own charging is what needs the load. One rating group for VoNR and VoLTE: possible, and tested,
but then the CDRs do not show which was which.

**Verified.** `ServiceTraffic` and `ServiceTrafficPlan` (5 tests) with the real nrf and chf, and for SMS also the real udr, udm,
smsf and smsc; the product catalogue and the balance are scripted. 60 calls of the four kinds: the amount charged equals the
reported seconds times each service's own price, with VoNR and VoLTE on one rating group and told apart by access network, and
nothing stays reserved. Without credit every call is refused and nothing is paid. 12 SMS arrive and are charged at both
phones. The generator stays registered at the
NRF: with heart-beats that carry no token the test finds it missing. Not measured: the rate it can hold, a run of hours, and 100,000 subscribers.
