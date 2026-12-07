## ADR-0755: AMF re-activates the user plane on a Service Request and a registration update, and deactivates it on AN release

**Date:** 2026-12-07. **Status:** Proposed.

**Context.** ADR-0754 lets a UE that lost its radio link get back in: the TAI list stops the UE
from refusing its own SERVICE REQUEST ("current TAI is not in the TAI list"), and the AMF now
answers a mobility registration update. It left step 17 open. TESTMASTER's log of a dead UE in the
ADR-0744 run (imsi-999700200000001, 2026-12-06) shows the path a UERANSIM UE takes after a radio
link failure: "Service request required due to [IDLE-UPLINK-DATA-PENDING]". So once ADR-0754 is in,
recovery runs through the AMF's SERVICE REQUEST handling, and that handling never touched the user
plane:

- the SERVICE ACCEPT went alone in a DownlinkNASTransport, so the gNB got no UE context, no KgNB
  and no PDU session (TS 23.502 V19.9.0 4.2.3.2 step 12 sends it in the N2 request that sets them
  up);
- the SMF was never told (step 4, `Nsmf_PDUSession_UpdateSMContext` with `upCnxState` ACTIVATING),
  and on an AN release it was never told the user plane went down either (4.2.6 step 5,
  DEACTIVATED). ADR-0660 built both answers on the SMF side; the AMF did not call them;
- `decode_service_request` read the Uplink data status only at the top level of the message. TS
  24.501 V19.8.0 4.4.6 makes it a non-cleartext IE: a UE with a security context sends it inside
  the NAS message container (IEI 0x71, 8.2.16.5), ciphered. The AMF would have seen no pending
  uplink data at all.

A recovered UE would be registered but its PDU sessions would carry no traffic, so no CDRs.

Approved by the user on 2026-12-07 ("approved"), with the procedure list from TS 23.502 V19.9.0
4.2.6, 4.2.3.2 and 4.2.2.2.2 step 17.

**Decision.**

1. **AN release, 4.2.6 step 5.** After UE CONTEXT RELEASE COMPLETE for a UE that is not
   deregistering, the AMF sends UpdateSMContext with `upCnxState` DEACTIVATED and `anType`
   3GPP_ACCESS for each PDU session it holds an SM context for (`deactivate_user_planes`). The SMF
   turns downlink buffering on at the UPF (steps 6a-7, ADR-0660). It does so only when this
   context still owned the UE's registry entry (ADR-0754 decision 8). A release that arrives after
   the UE has already reconnected, or the source gNB's release after an N2 handover, must not
   deactivate a user plane that is in use.
2. **SERVICE REQUEST container, TS 24.501 4.4.6.** `decode_service_request` takes KNASenc. A NAS
   message container is deciphered with the message's own NAS COUNT (4.4.3.4), and the Uplink data
   status (0x40) and PDU session status (0x50) are read from the SERVICE REQUEST inside it. A
   container that does not decipher to a SERVICE REQUEST fails the check.
3. **Steps 4 and 11.** For each PDU session in the Uplink data status, the AMF asks the SMF for
   `upCnxState` ACTIVATING (`activate_user_planes`). A 200 with `n2SmInfoType` PDU_RES_SETUP_REQ
   and its binary part gives the PDU Session Resource Setup Request Transfer. A session with no SM
   context, or with no transfer in the SMF's answer, is "not re-activated".
4. **Step 12.** The SERVICE ACCEPT goes in an INITIAL CONTEXT SETUP REQUEST
   (`encode_reconnect_initial_context_setup`, shared with ADR-0754's registration update):
   - KgNB is derived from the KAMF and the SERVICE REQUEST's uplink NAS COUNT (TS 33.501 V19.7.0
     6.8.1.2.2, as ADR-0754);
   - it carries the PDU Session Resource Setup Request List (TS 38.413 9.2.2.1, id 71), one item
     per re-activated session with its S-NSSAI and the SMF's transfer unchanged, and no PDU
     Session NAS-PDU;
   - the UE Aggregate Maximum Bit Rate (id 110, "C-ifPDUsessionResourceSetup") goes with the list.

   The DownlinkNASTransport is kept only as the fallback when the UE security capability does not
   map onto NGAP.
5. **SERVICE ACCEPT IEs.** The SERVICE ACCEPT carries the PDU session reactivation result (IEI
   0x26, TS 24.501 V19.8.0 table 8.2.17.1.1) whenever the request had an Uplink data status, as
   8.2.17.3 requires. A bit is set for each session that was not re-activated (9.11.3.42).
6. **Steps 14-15.** `decode_initial_context_setup_outcome` reads the RESPONSE's PDU Session Resource
   Setup Response List (id 72) and Failed to Setup List (id 55), and the FAILURE's Failed to Setup
   List (id 132). The AMF relays each transfer to the SMF as PDU_RES_SETUP_RSP or
   PDU_RES_SETUP_FAIL, with the existing `forward_n2_sm_info_to_smf`. The SMF moves the downlink FAR
   back to forwarding and marks the session ACTIVATED (ADR-0660).
7. **Registration update, 4.2.2.2.2 step 17.** ADR-0754's mobility and periodic registration
   update does the same in its own INITIAL CONTEXT SETUP REQUEST. Its REGISTRATION ACCEPT's
   reactivation result now reports only the sessions that really were not re-activated.
8. **S-NSSAI per session.** When the SM context is created, the AMF records the session's S-NSSAI
   next to its smContextRef (UE context store key `smContextSnssais`, internal to the AMF), because
   the setup list item needs it. A session created before this change falls back to the AMF's one
   allowed S-NSSAI (kSst/kSd), the only one a session here can be established on.

ADR-0754's decision 8 was corrected on its own branch while building this: `unregister_ue` now
matches the association as well as the AMF-UE-NGAP-ID. N2 handover keeps the AMF-UE-NGAP-ID, so
the source gNB's UE CONTEXT RELEASE COMPLETE used to remove the entry the target had re-pointed.
Decision 1 depends on that.

**Rejected alternatives.**

- *Keep the SERVICE ACCEPT in DownlinkNASTransport and follow it with a separate PDU SESSION
  RESOURCE SETUP REQUEST.* Step 12 puts both in one N2 request. Without INITIAL CONTEXT SETUP the
  gNB also never gets the UE context and KgNB, which a reconnecting UE needs.
- *Re-activate every PDU session the UE reports in its PDU session status.* The Uplink data status
  is the UE's request (TS 24.501 8.2.16.2). Sessions with only downlink data come back through
  network-triggered paging (ADR-0656/ADR-0660).
- *Deactivate on UE CONTEXT RELEASE REQUEST instead of COMPLETE.* 4.2.6 places step 5 after the
  release complete (step 4).
- *Per-subscriber UE-AMBR from the UDM's Access and Mobility Subscription Data.* That is the
  conformant source. The AMF does not fetch it today, so this would be a separate change. The
  fixed lab value the Handover Request already sends is reused, moved to one shared constant.

**Disclosed simplifications and stubs.**

- **UE-AMBR:** the fixed lab value (`kLabUeAmbrDlBitsPerSecond`/`UlBitsPerSecond`, 1 Gbit/s DL,
  500 Mbit/s UL), not the subscribed one (see rejected alternatives).
- **Deactivation scope:** every PDU session the AMF holds an SM context for is deactivated, not
  only the ones in the release complete's PDU Session Resource List (id 60). No `ngApCause` is
  passed on.
- **Association close:** when the gNB association itself closes, without UE CONTEXT RELEASE, the
  user plane is not deactivated.
- **Reactivation result timing:** "re-activated" in the reactivation result means "the SMF gave N2
  SM information". A session the gNB then fails to set up (step 14, Failed to Setup List) is
  relayed to the SMF, but the UE was already told it succeeded. No later message corrects that.
- **Not built:**
  - the PDU session reactivation result error cause (0x72);
  - the Allowed PDU session status (non-3GPP access);
  - LADN;
  - intermediate-UPF insertion (4.2.3.2 steps 6c-10, 17a-22);
  - reconciling the UE's PDU session status against the AMF's sessions (the status is echoed, as
    before).
- **UERANSIM unverified:** whether UERANSIM's gNB accepts a PDU session list inside INITIAL
  CONTEXT SETUP REQUEST has not been checked (its source is not read here). The UERANSIM run will
  show it.
- **First end-to-end use of ADR-0660:** ADR-0660's SMF side had only ever run against its own
  integration test, never behind the AMF. The new integration test only checks that each
  UpdateSMContext reaches the SMF (`smf_update_sm_context_total`); it does not check the UPF's
  forwarding state.

**Verified** (2026-12-07, this branch, mastermindAI; ASan/UBSan, built standalone against the CI
runner's build tree):

- `tests/conformance/test_nas_codec.cpp`: 44 of 44 pass, 2 of them new.
  `NasCodecServiceRequest.DecodeDeciphersTheNasMessageContainerWithTheMessagesCount` checks that
  the container is deciphered with the message's COUNT and that a wrong key is refused.
  `ServiceAcceptCarriesTheReactivationResultAfterTheStatus` checks table 8.2.17.1.1 order. The two
  existing SERVICE REQUEST tests are updated for the new KNASenc argument.
- `tests/integration/test_amf_initial_context_setup.cpp`: 5 of 5 pass, 2 of them new.
  `ReactivatingRequestCarriesTheSessionListAndTheUeAmbr` checks two items, their S-NSSAI and
  transfer, no NAS-PDU, and UE-AMBR only together with the list.
  `ResponseSessionListsAreDecoded` checks ids 72 and 55.
- `tests/integration/test_amf_ngap_handover.cpp`:
  `AmfNgapTestGnb.AServiceRequestAfterAnAnReleaseReactivatesTheUserPlane` runs with a real UPF:
  register, PDU session and its setup response; then UE CONTEXT RELEASE REQUEST with
  radio-connection-with-ue-lost, COMMAND, COMPLETE (an UpdateSMContext reaches the SMF). Then a
  SERVICE REQUEST at uplink COUNT 3 with Uplink data status and PDU session status in the
  container. It expects:
  - an INITIAL CONTEXT SETUP REQUEST with KgNB(COUNT 3), UE-AMBR and PDU session 5 carrying the
    same UPF N3 tunnel as at establishment;
  - a SERVICE ACCEPT at downlink COUNT 3 equal to `7e 00 4e 50 02 20 00 26 02 00 00`;
  - the INITIAL CONTEXT SETUP RESPONSE's setup item reaching the SMF.
- `tests/integration/test_amf_deregistration.cpp`: ADR-0754's registration-update test now asserts
  the no-UPF case: no session list, and PSI 5 still set in the reactivation result.
- These integration tests were not run locally (no current local build of the NFs). They ran in
  CI on 2026-12-07, run 47753549036 (head a57f5498), sanitize (asan-ubsan): "100% tests passed out
  of 1709". `AServiceRequestAfterAnAnReleaseReactivatesTheUserPlane` passed (18.95 s), and so did
  `ReactivatingRequestCarriesTheSessionListAndTheUeAmbr`, `ResponseSessionListsAreDecoded`, both
  `NasCodecServiceRequest.*`, ADR-0754's `AmfRegistrationUpdate.*` and
  `FullN2HandoverRelayThroughExecutionAndSourceRelease`.
- **Not yet verified end to end with UERANSIM.**
