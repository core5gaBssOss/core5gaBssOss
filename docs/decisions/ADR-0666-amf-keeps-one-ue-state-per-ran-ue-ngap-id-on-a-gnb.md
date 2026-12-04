## ADR-0666: AMF keeps one UE state per RAN-UE-NGAP-ID on a gNB association, so more than one UE per gNB can register

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** The UERANSIM E2E run on mastermind-007 (2026-12-04, 12:56Z) ran two UEs on one gNB.
UE 1 registered with RAN-UE-NGAP-ID 1. A second UE on the same gNB (RAN-UE-NGAP-ID 2) received
its AuthenticationRequest, but its Authentication Failure (an SQN resync) was dropped. The AMF
logged:

> received an UplinkNASTransport in Phase::Done that is not a decodable DeregistrationRequest

The same subscriber registered fine when it was alone on a fresh gNB.

The cause is in `handle_association`. It held a single `UeAuthState` for the whole SCTP
association. This was ADR-0031's "single UE at a time" lab scope, which the code comments stated.
Two consequences followed:

- Every UplinkNASTransport was dispatched on that one state's phase.
- A second InitialUEMessage overwrote the first UE's state.

This blocks the 100-/1000-UE pilots and the bulk CDR phase of the load run. A real gNB carries
many UEs on one association.

**Decision.**

1. **One state per UE.** `handle_association` keeps `std::map<RAN-UE-NGAP-ID, UeAuthState>`.
   RAN-UE-NGAP-ID identifies the UE association within the gNB (TS 38.413 9.3.3.2).
2. **Routing.** `ue_message_key` reads the RAN-UE-NGAP-ID of every UE-associated message this loop
   dispatches by UE state:
   - InitialUEMessage, UplinkNASTransport and UEContextReleaseRequest;
   - UEContextReleaseComplete, PDUSessionResourceSetupResponse and InitialContextSetupResponse;
   - InitialContextSetupFailure.
3. **State lifecycle.**
   - An InitialUEMessage starts a fresh state for its RAN-UE-NGAP-ID.
   - The other messages must name a UE the association knows. Otherwise they are logged and
     ignored, as is a message whose RAN-UE-NGAP-ID does not decode.
   - UEContextReleaseComplete erases the UE's state.
   - Closing the association unregisters every UE it held.
4. **Bound.** The map holds at most 262,144 UE states per association; this is a resource limit,
   not a 3GPP value. It is above the 100K-subscriber load run on a single gNB. An InitialUEMessage
   beyond the bound is logged and ignored.

The handlers themselves are unchanged: each still receives one `UeAuthState&`, now the one for its
UE. The handover, path switch and paging paths already used the process-wide stores, keyed by
AMF-UE-NGAP-ID, TMSI or SUPI.

Disclosed limits:

- **One thread per association, synchronous SBI calls.** UEs on one gNB are still served one
  message at a time. A UE waiting on AUSF, PCF or SMF delays the next UE's message on that gNB.
  This is a throughput limit, not a correctness one. The load run will measure it, not assume it.
- **Linear phase per UE.** The phase enum is still linear, not a full 5GMM state machine (ADR-0031).
  Every UE now has its own, but a UE that skips a step is still handled only by the paths that
  exist.
- **No check that the AMF-UE-NGAP-ID matches the RAN-UE-NGAP-ID.** The AMF does not check that a
  message's AMF-UE-NGAP-ID belongs to the UE its RAN-UE-NGAP-ID names. A gNB that mixes them up
  gets the RAN-UE-NGAP-ID's UE.
- **IDs are never reused.** `g_next_amf_ue_ngap_id` still counts up from 1, process-wide. It is
  unique, but nothing is ever reused.

**Rejected alternatives.**

- *Key by AMF-UE-NGAP-ID.* The InitialUEMessage has none, the AMF allocates it. RAN-UE-NGAP-ID is
  present in every one of these messages from the first.
- *A thread per UE.* This would make the whole AMF concurrent per UE without the stores and SBI
  clients being reviewed for it. It is out of scope for a fix that unblocks the run.
- *A process-wide UE map.* RAN-UE-NGAP-IDs are only unique per gNB, so it would need a (gNB, RAN
  ID) key and locking. Per association, neither is needed.

**Verified** (2026-12-04, this branch):

- `AmfMultiUe.TwoUesRegisterInterleavedOnOneAssociation` in
  `tests/integration/test_amf_deregistration.cpp` runs two registrations on one association,
  interleaved:
  - both RegistrationRequests first;
  - then both AuthenticationResponses;
  - then both SecurityModeCompletes.

  It checks that each UE gets its own SecurityModeCommand and its own Initial Context Setup
  Request, with its own IDs and KgNB and a RegistrationAccept whose MAC verifies with that UE's
  keys. With one state per association, the second InitialUEMessage replaces the first UE's
  state, so the first UE's RES* is checked against the second's AUSF context and the test fails at
  the first SecurityModeCommand. Both UEs use the seeded SUPI, because the test UDR has one
  subscriber; the AMF keys this dispatch by RAN-UE-NGAP-ID, not by SUPI.
- The test and `ngap_task.cpp` compile syntax-only against the regenerated NGAP headers. CI is the
  test's first run; it has not been run locally.
- The real check is the mastermind-007 100-UE pilot. It has not been run yet.
