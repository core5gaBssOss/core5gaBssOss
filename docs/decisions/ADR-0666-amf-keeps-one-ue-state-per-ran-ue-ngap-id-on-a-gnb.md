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

**Addendum (2026-12-04): a failed send ends only its own association.** The mastermind-007 run
found a second per-association fault that took down the AMF:

> terminate called after throwing an instance of 'std::runtime_error' what(): sctp_sendmsg() failed: Broken pipe

It happened twice, each time right after a UERANSIM gNB segfaulted. The AMF was answering one of
that gNB's UEs when the gNB died. `SctpSocket::send` throws on the EPIPE, nothing on the
association thread caught it, and the whole AMF terminated, ending every other gNB's N2.

The per-PDU dispatch in `handle_association` is now inside `try`/`catch (const std::exception&)`:

- the failure is logged as a warning;
- the PDU is still freed (the chain has no `continue` or `return`);
- the next `receive()` on the dropped association returns empty, so the existing close path
  unregisters its UEs and gNB.

The fix came from the session driving the load run on mastermind-007. With it, mastermind-007 ran
1,000 UEs over 10 gNBs: 1,000/1,000 registrations and PDU sessions, with the AMF and all gNBs alive.

Disclosed limits:

- **Handlers catch nothing themselves.** A handler that throws midway leaves that UE's state as far
  as it got. For a dead association this does not matter; for another exception, that UE's
  procedure stalls until its next InitialUEMessage.
- **Not yet observed under the fixed AMF.** No gNB had died under the fixed AMF when this was
  written; the next load run will show it.

Test: `AmfMultiUe.AGnbDroppingMidProcedureDoesNotStopTheAmf`:

1. A gNB sends an InitialUEMessage and closes its association while the AMF is calling the AUSF.
2. A second gNB must then complete NG Setup and a full registration.

It compiles syntax-only; CI is its first run. It relies on the AUSF round trip being longer than the
close; if the send happens to succeed, it passes without exercising the fix.

**Update 2026-12-06 (rebase onto v0.3.0).** PR #125 did not reach v0.3.0, and the v0.3.0
qualification run on mastermind-007 (ADR-0744) found the cost: with the released AMF only the first
UE on each gNB registered; every later UE's AuthenticationResponse was dispatched on the first UE's
`Phase::Done` and dropped. The run used this change rebased onto v0.3.0 (88f7fd8d), user-approved as
an unreviewed local patch. The rebase resolved `handle_association` against #148 (ADR-0749,
further PDU sessions) and #144 (ADR-0745 phase 2) as follows:

- #125's per-RAN-UE-NGAP-ID `UeAuthState` map and per-PDU `try`/`catch` are kept.
- #148's `is_additional_pdu_session_request` branch in `Phase::Done` and #144's
  `PDUSessionResourceModifyResponse` dispatch were re-applied, now on the per-UE state.
- `ue_message_key` gains the `PDUSessionResourceModifyResponse` case. Without it the Modify
  Response was not keyed per UE, its UE state stayed null, and the dispatch dereferenced it: a
  crash of the whole AMF on the first phase 2 call. Test:
  `AmfMultiUe.AModifyResponseForTheSecondUeOnAnAssociationIsRoutedToThatUe`.

Known fragility, disclosed: every UE-associated handler in `handle_association` must also have a
case in `ue_message_key`; nothing enforces it. The qualification run does not exercise the Modify
path (its kit has no N5/AF driver).

