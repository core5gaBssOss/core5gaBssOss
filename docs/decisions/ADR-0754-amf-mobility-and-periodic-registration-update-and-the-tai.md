## ADR-0754: AMF mobility and periodic registration update, and the TAI list in the Registration Accept

**Date:** 2026-12-07. **Status:** Proposed.

**Context.** The v0.3.0/v0.3.1 qualification run (ADR-0744, TESTMASTER, 2026-12-06) kept only
about 100-170 of 620 UERANSIM UEs producing CDRs. UEs that lost their radio link never came back,
and their gNBs kept logging errors for them. The release notes blamed a missing Service Request,
but the AMF has handled SERVICE REQUEST since ADR-0075 (and ADR-0656). The cause is elsewhere, in
TS 24.501 V19.8.0 5.5.1.3.2: a registered UE starts the *mobility registration update*, not a
service request,

- a) "when the UE detects that the current TAI is not in the list of tracking areas that the UE
  previously registered in the AMF" -- and this AMF's REGISTRATION ACCEPT carried no TAI list
  (nas_codec.hpp: "Still-disclosed IEs left out: allowed NSSAI, TAI list ..."), so the list was
  empty and every new RRC connection met trigger a);
- f) "when the UE receives an indication of "RRC Connection failure" from the lower layers" --
  the radio link failure case itself.

That REGISTRATION REQUEST identifies the UE by its 5G-GUTI. `decode_registration_request` accepts
only a null-scheme SUCI, so the message fell through to `handle_service_request`, which logged
"neither a supported RegistrationRequest nor a ServiceRequest, ignoring" and sent nothing. The UE
never got an answer. Confirmed from the specification and the code; the run's own UE and AMF logs
were requested from TESTMASTER to confirm it in the field (read-only).

Approved by the user on 2026-12-07 ("approve"), with the procedure list from TS 23.502 V19.9.0
4.2.2.2.2. Step 17 (re-activating the user plane) is split out, see the disclosure below.

**Decision.** The AMF handles the same-AMF mobility and periodic registration update (TS 23.502
V19.9.0 4.2.2.2.2; TS 24.501 V19.8.0 5.5.1.3) and sends a TAI list.

1. **Step 1.** An InitialUEMessage whose NAS-PDU is an integrity protected (security header type
   1) REGISTRATION REQUEST identified by a 5G-GUTI (9.11.3.4) goes to the new
   `handle_guti_registration_request`. `peek_guti_registration_request` reads the cleartext IEs
   (registration type 9.11.3.7, ngKSI, the 5G-GUTI) without a key, as TS 24.501 4.4.6 b) allows.
   Only registration types "mobility registration updating" (010) and "periodic registration
   updating" (011) are handled.
2. **Security.** The 5G-GUTI must be this AMF's (PLMN 999/70, its AMF Region, Set and Pointer).
   The stored security context of its 5G-TMSI checks the MAC with the NAS COUNT estimated from the
   sequence number (4.4.3.1), and the ngKSI must match. A NAS message container (IEI 0x71) is
   deciphered with that same COUNT (4.4.3.4, 4.4.6), and the REGISTRATION REQUEST inside it is
   the one that triggered the procedure (4.4.6): its Uplink data status (0x40) and PDU session
   status (0x50) are read from it. Step 8 (authentication) is skipped when the check passes.
3. **Reject.** An unknown 5G-GUTI, one from another AMF, a failed integrity check or an ngKSI
   mismatch gets an unprotected REGISTRATION REJECT with 5GMM cause #9 "UE identity cannot be
   derived by the network" (`encode_registration_reject_plain`). TS 24.501 4.4.4.2 e) has the UE
   accept it unprotected, and 5.5.1.3.5 has it delete its 5G-GUTI and TAI list and then
   "automatically initiate the initial registration procedure" with its SUCI.
4. **Steps 9c and 21.** A new 5G-GUTI ("The 5G-GUTI reallocation shall be part of the registration
   procedure for mobility registration update", 5.5.1.3.4; "should" for a periodic one -- done for
   both). The stored context is copied to the new 5G-TMSI. The REGISTRATION ACCEPT carries the new
   5G-GUTI, a TAI list, the PDU session status and, when the UE sent an Uplink data status, the
   PDU session reactivation result (table 8.2.7.1.1 order). It goes in an INITIAL CONTEXT SETUP
   REQUEST as for an initial registration (ADR-0665), with KgNB from the current KAMF and "the
   uplink NAS COUNT ... corresponding to the NAS message that initiated transition from CM-IDLE to
   CM-CONNECTED state" (TS 33.501 V19.7.0 6.8.1.2.2), since no NAS SMC ran.
5. **Step 22.** The new phase `AwaitingRegistrationUpdateComplete` takes the REGISTRATION COMPLETE
   that acknowledges the new 5G-GUTI. It then removes the old 5G-TMSI's context and moves the UE to
   `Phase::Done`. The old context stays until then, so a UE that misses the Accept can retry. The
   PCF, SMSF and NSACF are not called again: the UE never left this AMF.
6. **TAI list.** Both REGISTRATION ACCEPTs (initial and update) carry a TAI list (IEI 0x54,
   9.11.3.9): one partial list of type "00" with one element, the TAI of the message's NR User
   Location Information. With it, trigger a) fires only when the UE really enters another tracking
   area.
7. **Downlink NAS COUNT across a reconnect.** The live association counts its downlink messages
   in `NgapUeRegistry`, and that count was never written back to the stored security context. A
   reconnect (this procedure, and the existing SERVICE REQUEST path) so reused a COUNT the UE had
   already received; the UE's estimate (4.4.3.1) then lands one overflow higher and the MAC check
   fails. Now `UeSecurityContextStore::advance_downlink_count` raises the stored COUNT from the
   registry when the UE context is released or its association closes, and from the live entry
   when a reconnect finds one (the gNB has not released the old context yet).
8. **Registry entry ownership.** `NgapUeRegistry::unregister_ue` removed the entry by SUPI. A late
   UE CONTEXT RELEASE COMPLETE (or an association closing) for the context a UE has already left
   would then remove the entry its reconnect had just registered. It now takes the AMF-UE-NGAP-ID
   and the association, and removes only that context's entry. The association matters for N2
   handover, which keeps the AMF-UE-NGAP-ID: the source gNB's UE CONTEXT RELEASE COMPLETE must not
   remove the entry the target's HANDOVER NOTIFY re-pointed (found while building ADR-0755).

**Rejected alternatives.**

- *Send only the TAI list.* It stops trigger a), but not f): after a radio link failure TS 24.501
  still has the UE send a mobility registration update, which would still be ignored.
- *Answer an unknown 5G-GUTI with the identification procedure (IDENTITY REQUEST for the SUCI)
  and a fresh authentication* (4.4.4.3), instead of reject #9. That is the fuller behaviour; reject
  #9 reaches the same end (an initial registration with the SUCI) with existing code paths. Kept
  as a follow-up.
- *Keep the old 5G-GUTI on a periodic update* ("should" reallocate). Allowed by 5.5.1.3.4, but one
  path for both types is simpler and the Complete handling is the same.
- *Re-use the initial registration's Registration Complete handler.* It calls the PCF to create
  an AM policy association and fixes uplink COUNT 1; neither applies to an update.

**Disclosed simplifications and stubs.**

- **Step 17 is not done.** PDU sessions the UE lists in its Uplink data status are not
  re-activated (no `Nsmf_PDUSession_UpdateSMContext` with `upCnxState` ACTIVATING, no PDU Session
  Resource Setup). The Accept says so truthfully: their PSI bits are set in the PDU session
  reactivation result (9.11.3.42: "establishment of user-plane resources of the PDU session was
  requested in the Uplink data status IE but ... is not successful"). The SERVICE REQUEST path has
  the same gap (ngap_task.cpp, "task #101"), and the AMF also never sends `upCnxState` DEACTIVATED
  on an AN release (TS 23.502 4.2.6); ADR-0660 built the SMF side of both. That is the next PR,
  with its own procedure list. Until then a UE that recovers is registered and reachable, but its
  existing PDU sessions carry no user-plane traffic over the new connection.
- The PDU session status in the Accept is the UE's own, echoed, as `handle_service_request` does;
  the AMF does not reconcile it against its own sessions or release the ones the UE reports
  inactive (5.5.1.3.4 a) 1)).
- An INITIAL registration identified by a 5G-GUTI is logged and ignored: it needs the
  identification procedure (5.5.1.2.5 does not list cause #9 for it).
- The TAI list holds one TAI, the UE's current one. A registration area of several tracking areas
  (e.g. all TACs the gNBs announced in NG Setup) is not built.
- No T3512 value is sent; the UE uses its default periodic registration timer.
- The REGISTRATION ACCEPT of an update sets "SMS over NAS allowed" to false: the SMSF is not asked
  again.
- If REGISTRATION COMPLETE never arrives, both 5G-TMSIs keep a stored context (no T3550
  retransmission or expiry), as an unanswered initial registration already does.
- The MAC compare is the existing `==` on two 32-bit values, not constant time (unchanged).

**Verified** (2026-12-07, this branch, mastermindAI):

- `tests/conformance/test_nas_codec.cpp`: 42 of 42 pass under ASan/UBSan, 8 of them new
  (`NasCodecRegistrationUpdate.*`): the peek of type, ngKSI and the whole 5G-GUTI without a key,
  and that the SUCI decoder still refuses it; a SUCI registration and a SERVICE REQUEST are not
  taken for one; a periodic update's MAC; a NAS message container deciphered with the message's
  COUNT (and refused with a wrong key); a tampered MAC; the Accept's TAI list, PDU session status
  and reactivation result in table order; an Accept without extras is unchanged (26 octets); the
  plain REGISTRATION REJECT. Built standalone against the CI runner's build tree.
- `tests/integration/test_amf_deregistration.cpp`: `AmfRegistrationUpdate.
  AMobilityRegistrationUpdateAfterARadioLinkFailureIsAccepted` (the TS 23.502 4.2.2.2.2 call flow
  through a test gNB, including the TAI list in the initial Accept, KgNB from uplink COUNT 3, the
  Accept at downlink COUNT 3 after the PDU session's Accept used 2, and a deregistration with the
  new 5G-GUTI) and `AnUnknownGutiOrAFailedIntegrityCheckIsRejectedWithCause9`. They compile
  against the CI runner's headers; they were not run locally (no current local build of the NFs).
  CI runs them.
- Not yet verified end to end with UERANSIM.
