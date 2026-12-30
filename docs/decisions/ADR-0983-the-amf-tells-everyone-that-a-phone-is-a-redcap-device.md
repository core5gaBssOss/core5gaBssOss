## ADR-0983: The AMF tells everyone that a phone is a RedCap device

**Date:** 2026-12-29. **Status:** Accepted.

**Context.** Watches, cameras and sensors use a simpler 5G radio, NR RedCap or NR eRedCap. TS 23.501 5.41 makes it a RAT type of its own, so
it can have its own price and policy. The CHF had a price for `NR_REDCAP`, but the AMF said `NR` for every phone, so only a scripted
session could get that price.

**Decision:**

- The AMF reads the RedCap (id 333) and the eRedCap Indication (id 427) of TS 38.413 V19.4.0 in the INITIAL UE MESSAGE, and in a
  PATH SWITCH REQUEST. The phone has the RAT type `NR_REDCAP` or `NR_EREDCAP` from then on, else `NR`.
- The SMF hears it when a session starts, and hands it to the PCF and the CHF as it does with every RAT type. The SMSF, the UDM and the PCF for the
  phone's access policy hear it at registration, and the CHF in the registration charging (N41).
- Another AMF that takes the phone over gets `redCapInd` or `eRedCapInd` in the UE context (TS 29.518).
- The indication is not decoded: it has one value, so being there says it all. The eRedCap one is newer than our ASN.1 (V17.9.0).

**Verified.** `AmfReducedCapability.EveryoneHearsWhatThePhoneIs`: a simulated gNB connects one phone as RedCap, as eRedCap and as neither; a
scripted CHF, SMSF and SMF and the real UDM have the right RAT type each time. `AmfReallocation.TheNextAmfHearsThatThePhoneIsASimpleDevice`: the
UE context for another AMF. All 44 registration tests, 9 reallocation tests and 95 other AMF tests pass. The path switch is not tested on its own.

**Limits.** The indication in a HANDOVER REQUEST ACKNOWLEDGE is not read; it is for phones that come from 4G by a handover, which is not
built. A phone that changes its kind is known by its new kind from its next registration; sessions that run keep the RAT type they
started with. After a restart of the AMF, a connected phone that then moves to another gNB counts as `NR` until it connects anew. Longer sleep
times for RedCap devices (extended DRX, TS 23.501 5.31.7.2) are not built. No real RedCap phone was available.

**Rejected alternatives.** *Taking it from the phone's radio capabilities:* TS 23.501 5.41 names the gNB's indication, and the AMF does not
read the capabilities. *A newer ASN.1 for one IE:* it changes all generated NGAP code.
