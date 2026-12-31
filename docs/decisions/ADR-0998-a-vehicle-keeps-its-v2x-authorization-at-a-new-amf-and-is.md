## ADR-0998: A vehicle keeps its V2X authorization at a new AMF and is paged for its policy

**Date:** 2026-12-30. **Status:** Accepted. Goes into v0.5.0.

**Context.** ADR-0976 left three gaps: an idle phone was not paged for its V2X policy, a phone that moved to another AMF
was not authorized there, and there was no V2X charging.

**Decision:**

- **Paging (TS 23.502 4.2.4.3 step 2, TS 29.518 5.2.2.3.1.2).** A UE policy container for an idle phone starts paging, as an
  N1 message of a session does. It is sent when the phone answers. When it does not, the PCF gets the notification of the
  failure.
- **When paging fails (4.2.4.3, TS 29.525 4.2.3.1).** The PCF asks for `CON_STATE_CH`. The AMF keeps that with the UE,
  also over a restart, and tells the PCF when the phone connects or goes idle. The PCF then sends the policy again and
  asks for no more reports; before, it would have heard of every change from then on.
- **Another AMF (TS 23.287 6.5.2, TS 29.518 `V2xContext`).** The old AMF gives the authorization with the PC5 QoS
  parameters. The new one asks the UDM, uses what the old one had when the UDM does not answer, and tells the gNB in the
  first message. It then makes its own UE Policy Association, so the PC5 QoS comes from its PCF.
- **The PCF sends to the AMF of the UE.** The AMF names itself in the association (`servingNfId`, TS 29.525), and the PCF
  asks the NRF where it is and keeps the answer for five minutes at most. Before, every message went to the one AMF in
  the PCF's settings (`amf_base_url`), so a UE of another AMF got nothing. That one is now used when the AMF is not named or
  not found.
- **A changed policy (TS 29.519, `applicationDataChangeNotif`).** The UDR took the PCF's subscription to service parameter
  data and never told it anything. Now every new, changed and deleted entry is told to the subscriptions whose data filter
  it fits, so the PCF sends the vehicle its new policy at once. The PCF heeds only its own subscription (`notifId`): one that
  an earlier PCF process left would make it send the policy again.
- **Charging.** TS 23.287 V19.1.0 and TS 32.255 V19.7.0 do not define V2X charging, and TS 32.291 has no field for it. We
  invent none. What a vehicle costs is charged by what exists: its data over the network with the rating group of its QoS
  reference, and each request of a vehicle application (both ADR-0997).

**Corrected on the way.** The AMF refused the PCF's notification about a UE policy with 401: it asked for a token, which
TS 33.501 13.4.1.0 does not have for notifications. It also took one for any association; now it must be the UE's.

**Limits.** The UDR tells of service parameter data only, not of the other kinds in such a subscription, and gives no
immediate report. The PCF does not renew its subscription, which the UDR ends after a day
(`subscription_max_lifetime_seconds`). A deleted policy is not taken back from the vehicle. The SMSF, DCCF and NEF still have
fixed AMF addresses. The AMF has no handover between two AMFs (N14 `CreateUEContext`); a phone moves with its registration. A
changed V2X subscription counts from the next registration (TS 23.287 6.5.6 is not built). One message waits for a phone that
is paged: a second gets 409, and the PCF sends it later. The PC5 QoS is not carried to the EPC. The phone and the gNB are the
test's.

**Rejected alternatives.** *Charging direct communication like ProSe (TS 32.277):* its fields are about ProSe, and a bill
would name a service that nobody used. *Paging again when the timer has expired:* the PCF gets it to the phone anyway, when
the phone is back.

**Verified:** 2026-12-30, with our own NFs and the test gNB: `V2xOverPc5.*` (5), `ChangeOfAmf.*` (2),
`PcfUePolicyDelivery.CreateSendsTheV2xpCommandAndUdrChangesResendIt`, `UdrServiceParam.WhoAsksForTheDataIsToldOfItsChange`. The
paging test failed before the UDR told of changes, and the one with two AMFs before the PCF asked the NRF. The 175 tests of
the AMF, PCF, UDR and NRF in `integration_tests`, the 954 of `conformance_tests` and the 8 of `nrf_other_networks_integration_tests`
pass. No load test and no real vehicle.
