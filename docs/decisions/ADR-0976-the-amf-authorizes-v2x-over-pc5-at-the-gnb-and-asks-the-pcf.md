## ADR-0976: The AMF authorizes V2X over PC5 at the gNB and asks the PCF for its UE policy

**Date:** 2026-12-29. **Status:** Accepted. Goes into v0.5.0.

**Context.** TS 23.287 V19.1.0 6.5 gives the AMF a part in V2X over PC5, the direct link between vehicles: it takes
the UE's PC5 capability, reads the V2X subscription, and tells the gNB what the UE may do. ADR-0551 built the PCF's
part, which starts with a UE Policy Association. Our AMF never made one, so against our own AMF that part never ran.

**Decision:**

- The AMF reads V2XCEPC5 and V2XCNPC5 of the 5GMM capability (TS 24.501 9.11.3.1).
- At a registration with one of them it gets `v2x-data` from the UDM (TS 29.503 5.2.2.2.18). It keeps what both the
  phone can do and the subscription allows as `v2xContext` (`V2xContext` of TS 29.518). No answer of the UDM: the UE
  is registered and not authorized.
- The gNB gets NR and LTE V2X Services Authorized, both sidelink bit rates and the PC5 QoS Parameters (TS 38.413 IEs
  215 to 219) in INITIAL CONTEXT SETUP REQUEST, HANDOVER REQUEST and PATH SWITCH REQUEST ACKNOWLEDGE.
- After the registration the AMF makes a UE Policy Association with `pc5Capab` (TS 29.525), for UEs authorized for V2X
  alone, and deletes it with the registration.
- `N1N2MessageTransfer` of the class `V2X`, a 400 until now, takes the PC5 QoS Parameters. They are kept with the UE
  and sent in UE CONTEXT MODIFICATION REQUEST, or with the next context setup of an idle UE.
- UE policy containers go both ways without a change (TS 24.501 5.4.5.2.3 e, 5.4.5.3.2 g): from the PCF by
  `N1N2MessageTransfer` of the class `UPDP`, from the UE by N1MessageNotify to the PCF that subscribed. So the phone
  gets its V2X policy (V2XP, ADR-0555) and can ask for it (ADR-0563).

**Limits.** A handover to another AMF does not carry the V2X context: there the UE is not authorized until it
registers anew. A changed V2X subscription counts from the next registration (6.5.6 is not built).
**An idle UE is not paged for its policy:** the PCF gets 504 `UE_NOT_REACHABLE`, asks to be told when the UE connects
(CON_STATE_CH), and the AMF does not tell it yet. The AMF reports no other trigger of the UE policy either, and does
not serve its `terminate` callback. It does not look for a PCF by its
V2X support. A2X, for drones, is not in the NGAP release used here (17.9). There is no V2X charging. No radio and no
vehicle were used: the gNB and the phone are the test's.

**Rejected alternatives.** *A UE Policy Association for every UE:* it is what TS 23.502 4.2.2.2.2 step 21b allows, but
the PCF has no URSP rules to give yet, so it would be load and nothing else. *Refusing the registration when the UDM does not answer for
V2X:* V2X is one service of many.

**Verified:** with the real NRF, UDR, UDM, AUSF, PCF and AMF and a scripted phone and gNB:
`V2xOverPc5.AVehicleIsAuthorizedAtItsGnb` (authorized in the context setup, the PCF's QoS in the modification, both
again after idle), `V2xOverPc5.APhoneThatDoesNotSayItGetsNothing`, `V2xOverPc5.ThePhoneGetsItsPolicyAndAsksForIt` (a
policy from the UDR reaches the phone; its own request is answered). `AmfV2x.OnlyWhatThePhoneHasAndTheSubscriptionAllows`
and `AmfV2x.GoesWithBothHandovers` check the mapping and the two handover messages without a network. Not verified: a
real handover of a V2X phone.

**Update 2026-12-30:** ADR-0998 pages an idle phone for its policy, reports `CON_STATE_CH`, and keeps the authorization at a new AMF.
