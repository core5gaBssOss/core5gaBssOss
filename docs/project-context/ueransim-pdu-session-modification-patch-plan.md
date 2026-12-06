# UERANSIM patch plan: network-requested PDU session modification (ADR-0745, phase 2)

**Status: plan only. Not applied. Needs the maintainer's decision** (see "Decision needed" below).

**Update 2026-12-06: decided and applied (ADR-0747).** The maintainer chose option 1 in a public
AGPL-3.0 fork, https://github.com/core5gaBssOss/UERANSIM, branch `voice-phase2-pdu-session-modification`
(pinned `34f8db07`), with the gNB and UE parts below ("Signalling first"; step 4, uplink QFI marking,
deferred). Two points differ from this plan:

- A PSI that is not active gets 5GSM STATUS #43 (TS 24.501 6.3.2.6), not a Command Reject.
- The vendored-revision check is done: the patch is on upstream v3.3.0, not `master`.

Built; not yet run end to end. The text below is the original plan, kept as written.

Phase 2 of ADR-0745 adds a call's voice QoS flow by a network-requested PDU session modification
(TS 23.502 4.3.3.2). The core side is implemented: PCF UpdateNotify, SMF N1N2MessageTransfer, AMF
NGAP PDU SESSION RESOURCE MODIFY REQUEST, and the step 8 N4 Session Modification. Stock UERANSIM
cannot take part on either side, so no end-to-end voice call over this path can be measured until
UERANSIM is patched.

## What stock UERANSIM does today

Source: the public repository aligungr/UERANSIM, branch `master`, read on 2026-12-06 from
raw.githubusercontent.com. The vendored copy under `simulators/ransim/vendor/UERANSIM` was **not**
read. Before patching, confirm that the vendored revision matches.

- **gNB.** `src/gnb/ngap/transport.cpp`, `NgapTask::handleSctpMessage`, handles these
  initiating messages: ErrorIndication, InitialContextSetupRequest, RerouteNASRequest,
  UEContextReleaseCommand, UEContextModificationRequest, PDUSessionResourceSetupRequest,
  DownlinkNASTransport, AMFConfigurationUpdate, OverloadStart, OverloadStop,
  PDUSessionResourceReleaseCommand and Paging.
  - There is **no `PDUSessionResourceModifyRequest` case**. The default branch logs
    `Unhandled NGAP initiating-message received`.
  - So the NAS-PDU inside the request (the Modification Command) **never reaches the UE**, and no
    PDU SESSION RESOURCE MODIFY RESPONSE is sent.
  - `src/gnb/ngap/task.hpp` declares only `receiveSessionResourceSetupRequest`,
    `receiveSessionResourceReleaseCommand` and `setupPduSessionResource` for PDU session
    management.
- **UE.** `src/ue/nas/sm/transport.cpp`, `NasSm::receiveSmMessage`, switches on these SM message
  types: ESTABLISHMENT_ACCEPT, ESTABLISHMENT_REJECT, RELEASE_REJECT, RELEASE_COMMAND and
  FIVEG_SM_STATUS.
  - A PDU SESSION MODIFICATION COMMAND hits the default branch. That branch logs it as
    `Unhandled NAS SM message received` and answers **5GSM STATUS, cause #97** ("message type
    non-existent or not implemented").
- **What already exists.**
  - The NAS message classes, in `src/lib/nas/msg.hpp`:
    - `PduSessionModificationCommand`, including `authorizedQoSRules`,
      `authorizedQoSFlowDescriptions`, `sessionAmbr` and `smCause`;
    - `PduSessionModificationComplete`;
    - `PduSessionModificationCommandReject` (with the mandatory `smCause`).
  - The UE's `PduSession` (`src/ue/types.hpp`) keeps `authorizedQoSRules` and
    `authorizedQoSFlowDescriptions` as raw NAS IEs, deep-copied from the Establishment Accept.
    There is no parsed rule table.
  - `EPsState::MODIFICATION_PENDING` exists, but no code that was read sets it.
- **User plane.** `src/gnb/gtp/proto.cpp` encodes and decodes the PDU Session Container
  extension header, QFI included. Whether the GTP task sets or reads the QFI per packet was
  **not verified** (`src/gnb/gtp/task.cpp` and `utils.cpp` were not read). The gNB keeps one
  downlink TEID per PDU session.

## The patch

The two parts are independent. Each is small, and both stay inside UERANSIM's existing
structure.

### gNB: handle PDUSessionResourceModifyRequest (TS 38.413 8.2.3)

1. `src/gnb/ngap/transport.cpp`: add the dispatch case
   `ASN_NGAP_InitiatingMessage__value_PR_PDUSessionResourceModifyRequest`. It calls the new
   `receiveSessionResourceModifyRequest(amf->ctxId, &value.choice.PDUSessionResourceModifyRequest)`.
2. `src/gnb/ngap/task.hpp`: declare it next to `receiveSessionResourceSetupRequest`.
3. `src/gnb/ngap/session.cpp`, new function, modelled on `receiveSessionResourceSetupRequest`:
   - Find the UE context from the AMF-UE-NGAP-ID / RAN-UE-NGAP-ID.
   - For each `PDUSessionResourceModifyItemModReq`:
     - If the PSI is not in `ue->pduSessions`, list the item in
       `PDUSessionResourceFailedToModifyListModRes`. The cause is a radio-network "unknown
       PDU session ID"; check the exact enum name in the gNB's NGAP ASN.1 before writing it.
     - Otherwise, decode `pDUSessionResourceModifyRequestTransfer` and read
       `QosFlowAddOrModifyRequestList`. Accept every QFI: the simulated radio has no admission
       control, so accepting is the honest simulation. Store the QFIs on the session resource.
     - Deliver the item's optional `nAS-PDU` to the UE with `deliverDownlinkNas`, as the Setup
       path does. TS 38.413 8.2.3.2 says to pass it only if at least one request in the item
       succeeded.
     - Build a `PDUSessionResourceModifyResponseTransfer` with `qosFlowAddOrModifyResponseList`,
       one item per accepted QFI. Leave out the DL tunnel: it does not change, and the IE is
       optional.
   - Send `PDUSessionResourceModifyResponse` with AMF-UE-NGAP-ID, RAN-UE-NGAP-ID, and
     `PDUSessionResourceModifyListModRes` (`pDUSessionID` + the transfer), through
     `sendNgapUeAssociated`. This core's AMF decodes exactly this shape
     (`nfs/amf/src/pdu_session_resource_modify.cpp`, tested against pycrate reference bytes).

### UE: handle PDU SESSION MODIFICATION COMMAND (TS 24.501 6.3.2.3)

1. `src/ue/nas/sm/sm.hpp`: declare `receiveModificationCommand(const nas::PduSessionModificationCommand &msg)`.
2. `src/ue/nas/sm/transport.cpp`: add `case nas::EMessageType::PDU_SESSION_MODIFICATION_COMMAND:`
   to the switch. Check the enum spelling against `src/lib/nas`.
3. New `src/ue/nas/sm/modification.cpp`:
   - Look up the session by PSI. If it is unknown or not active, answer PDU SESSION MODIFICATION
     COMMAND REJECT with cause #43 "invalid PDU session identity". Use the PTI from the command.
   - Merge `authorizedQoSRules` and `authorizedQoSFlowDescriptions` into the session's stored IEs:
     - "create new" (op code 001): append the rule or description;
     - "delete" (010): remove it by rule id / QFI;
     - "modify" (011-101): replace the matching one.
     The IEs are stored raw today. Either decode them into a list (preferred; the codec types in
     `src/lib/nas` already parse them for the Establishment Accept) or keep raw and append. Raw
     append cannot apply delete or modify.
   - Apply `sessionAmbr` if present.
   - Send **PDU SESSION MODIFICATION COMPLETE** (PSI, the same PTI) in an UL NAS TRANSPORT. The
     uplink hint mapping already lists COMPLETE in `MapMsgTypeToHint`. This core's AMF forwards it
     to the SMF as UpdateSMContext `n1SmMsg`, and the SMF records it (ADR-0745 phase 2, step 11).
4. Optional, needed to actually send voice on the new QFI: the UE marks uplink packets that match
   a rule's packet filters with that rule's QFI in the PDU Session Container. Today every packet
   goes out on the default flow; whether the UE's TUN-to-GTP path can set a per-packet QFI was
   not verified. Without this step the signalling completes, but uplink voice is not on QFI 2.
   The UPF still classifies by SDF filter (ADR-0745 part 3).

## Effort and risk

- gNB part: about 120 lines, one new function plus one dispatch case.
- UE part: about 150 lines, plus the rule merge.
- Optional uplink QFI marking: unknown until `src/ue/tun` and `src/gnb/gtp/task.cpp` are read.
- Risk: the patch is a fork delta that every UERANSIM bump must carry, the same as any vendored
  patch.

## Decision needed

1. **Patch the vendored UERANSIM** with the gNB and UE parts above (and optionally the uplink QFI
   marking)?
2. **Or upstream first**, by offering the patch to aligungr/UERANSIM, with phase 2 untested end
   to end until it lands?
3. **Or test phase 2 without UERANSIM**: only the core-side tests in this PR, no air-interface
   run?

Until one is chosen, the phase 2 chain is verified **only up to the gNB**, by unit and conformance
tests of every message. Stock UERANSIM is not exercised by it.
