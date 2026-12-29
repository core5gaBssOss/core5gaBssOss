## ADR-0980: Ambient IoT: the AMF carries NGAP between the AIOTF and the gNBs

**Date:** 2026-12-29. **Status:** Accepted.

**Context.** TS 23.369 4.2.2 lets the AIOTF reach a gNB through an AMF. `Namf_AIoT` (TS 29.518) was there, but only
checked its input. The five NGAP procedures of Ambient IoT came with Release 19; our ASN.1 is of Release 17.

**Decision:**

- `specs/NGAP/ngap-17.9.asn` has the Ambient IoT procedures 82 to 86 now, with their messages, transfers and IEs, from
  the ASN.1 of TS 38.413 V19.4.0. Containers are patched as in ADR-0031, which does not change what is sent.
- `ngap::aiot` in `libs/ngap-core` codes them. The AMF uses the messages, the AIOTF the transfers inside.
- The AMF sends what it is given to the gNB that is named, and what the gNB answers to the `notifUri` of the AIOTF. It
  knows a session by the gNB, the AIOTF and the correlation ID. It forgets it when it is released or fails, and
  when the gNB sets up again or is lost.
- Answers: a gNB that is not there is 504, a message that does not fit its type is 400, and too many sessions
  (`aiot_max_sessions`) is 503.

**Verified.** The Ambient IoT messages are byte for byte those of an independent encoder (asn1tools), in
`test_ngap_aper_reference` (7). `Aiotf.TheAmfDeliversBothWays` runs them over SCTP between the real AMF and a simulated reader.
The 99 tests of the neighbours (handover, public warning, V2X, NEF, NGAP) still pass. No real gNB with Ambient IoT was available.

**Limits.** The sessions are in memory. One thread sends all notifications, so a slow AIOTF holds up the others. When
a gNB is lost, the AIOTF is not told and finds out by its own time limit. What a gNB says at NG Setup about its support
for Ambient IoT is not read, and areas of non-public networks (NID) are not coded.

**Rejected alternatives.** *An N2 of the AIOTF's own:* TS 23.369 allows it, but every gNB would need a second
connection. *The whole ASN.1 of Release 19:* it changes all messages that are tested today; that is a step of its own.
