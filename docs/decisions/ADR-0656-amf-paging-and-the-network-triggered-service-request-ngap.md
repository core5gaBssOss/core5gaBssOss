## ADR-0656: AMF paging and the network triggered service request: NGAP Paging, 202 ATTEMPTING_TO_REACH_UE, stored N1/N2 delivery on Service Request

**Date:** 2026-12-02. **Status:** Proposed.

**Context.** ADR-0572 v0.3.0 item 3 asks for paging and the Network Triggered Service Request (TS
23.502 4.2.3.3). The AMF never paged. An N1N2MessageTransfer for a CM-IDLE UE without `skipInd`
got 404, a gap ADR-0523 disclosed.

The user approved this track on 2026-12-02 with this scope:
- N1N2MessageTransfer for a CM-IDLE UE answers 202 ATTEMPTING_TO_REACH_UE;
- the AMF sends NGAP Paging (TS 38.413);
- the UE's Service Request re-establishes N2;
- the AN Release into CM-IDLE is added if missing. It is not missing: UEContextRelease
  Request/Command/Complete already take a UE to CM-IDLE (ADR-0078).

Specs read:
- TS 23.502 V19.9.0 4.2.3.3;
- TS 29.518 (`specs/3gpp`) 5.2.2.3.1.2 and 5.2.2.3.2, and `TS29518_Namf_Communication.yaml`
  (REL-19);
- TS 38.413 V19.4.0 8.5.1 and 9.2.4.1, and `specs/NGAP/ngap-17.9.asn`;
- TS 24.501 V19.8.0 5.6.2.2 and table 10.3.1 (T3513);
- TS 23.003 V19.8.0 2.11 (5G-S-TMSI).

**Decision:** the AMF part of 4.2.3.3, steps 3a-3b, 4b, 5 and 6.

- **NGAP PAGING** (`nfs/amf/src/paging.cpp`, procedure code 24, `ngap-17.9.asn` line 11303). It
  carries the two mandatory IEs of `PagingIEs`, both CRITICALITY ignore:
  - UE Paging Identity (id 115): the 5G-S-TMSI of the 5G-GUTI the AMF assigned, i.e. AMF Set ID,
    AMF Pointer and 5G-TMSI;
  - TAI List for Paging (id 103): the TAI of the last NR User Location Information the UE sent, at
    registration, path switch or handover.

  No optional IE is sent.
- **ASN.1 patch.** `Paging` was not one of the patched messages, so it generated as
  `ProtocolIE_Container_11963P0`. Its `protocolIEs` is now `ConcreteProtocolIE-Container`, the
  ADR-0031 convention. This changes no wire encoding: per X.691 clause 10.9 an open type's PER
  encoding is the octet-string-wrapped value these helpers already produce. Regenerating with
  asn1c 0.9.29 changes only `Paging.c` and `Paging.h`; every other generated file is identical
  apart from the path in its header comment.
- **N1N2MessageTransfer** (TS 29.518 5.2.2.3.1.2 Case A). A UE is CM-IDLE when it has no live NGAP
  association; then:
  - With `skipInd`: 200 N1_MSG_NOT_TRANSFERRED, as before (ADR-0523).
  - Registered through this AMF's N2: the AMF stores the N1 message and, when given, the PDU
    Session Resource Setup Request Transfer with its S-NSSAI. It then sends PAGING and answers
    **202** with cause ATTEMPTING_TO_REACH_UE and a `Location` header
    `{apiRoot}/namf-comm/v1/ue-contexts/{ueContextId}/n1-n2-messages/{n1N2MessageId}` (absolute).
    The YAML marks it required.
  - Paging already ongoing: **409** HIGHER_PRIORITY_REQUEST_ONGOING (4.2.3.3 step 3b, "the same
    or a lower priority").
  - No NR TAI known, or no gNB connected to page through: **504** UE_NOT_REACHABLE.
  - More than 4096 UEs paged at once: **503** NF_CONGESTION.
  - A UE context this AMF never registered over N2 keeps the earlier 404.
- **T3513.** TS 24.501 table 10.3.1 gives its value as "Network dependent". It is the optional
  config key `paging_t3513_seconds` (`AMF_PAGING_T3513_SECONDS`), 1..600, 5 s when absent.
  `config/amf.json` is not changed, so the PR stays in one area.
- **Service Request** (step 6). After the Service Accept, the AMF sends the stored information on
  the UE's new association:
  - with an N2 transfer: an NGAP PDU SESSION RESOURCE SETUP REQUEST (ADR-0643);
  - otherwise: a DL NAS TRANSPORT.

  The transfer is removed when it is sent, which stops T3513 (TS 24.501 5.6.2.2.1).
- **Failure notification** (step 5, TS 29.518 5.2.2.3.2). A supervisor thread checks every 200 ms.
  On T3513 expiry it POSTs `N1N2MsgTxfrFailureNotification` to `n1n2FailureTxfNotifURI`, when the
  consumer gave one, with:
  - `cause` UE_NOT_RESPONDING;
  - `n1n2MsgDataUri` the 202's Location.

  The notification carries no access token (TS 33.501 13.4.1.0).
- **Deregistration** removes the UE's paging target. A transfer already waiting stays until T3513,
  so its consumer still gets the failure notification.

**Verification.**

- `tests/integration/test_amf_paging.cpp` has six `AmfPaging.*` tests:
  - the PAGING PDU's procedure code and criticality;
  - the 5G-S-TMSI BIT STRING octets, checked directly on the decoded ASN.1 structure (AMF Set ID
    0x3FF → `FF C0`, 6 unused bits; AMF Pointer 0x2A → `A8`, 2 unused bits);
  - a round trip of two TAIs;
  - no PAGING without a TAI;
  - the TAI taken from an NR User Location Information;
  - the store: one transfer per UE, the bound, T3513 expiry, single delivery, and deregistration
    keeping the failure notification.

  All six passed locally. They were built with `-Wall -Wextra -Wconversion` and no warnings,
  against an asn1c regeneration of the patched `ngap-17.9.asn`.
- `nfs/amf/src/main.cpp`, `ngap_task.cpp`, `ngap_handover.cpp` and `gnb_association_registry.cpp`
  were syntax-checked against the build's compile database, with the regenerated NGAP headers.
- **No end-to-end paging run.** Driving it needs a UE registered to completion, released to
  CM-IDLE, then paged and answering. The test gNB (`ngap_test_gnb`) and UE driver
  (`ue_nas_driver`) stop at SecurityModeCommand. UERANSIM's gNB handles PAGING, but that lab run
  has not been done.

**Disclosed, not implemented.**

- **Not the whole of 4.2.3.3.**
  - The trigger is not built. Steps 1-2c (UPF downlink buffering, the N4 Data Notification, the
    SMF's own N1N2MessageTransfer on downlink data) are SMF/UPF work. Today only a consumer that
    calls N1N2MessageTransfer for an idle UE gets paging.
  - Step 7 is not built: no UE Configuration Update assigns a new 5G-GUTI after a paged Service
    Request.
- **Paging area.** The AMF pages in the last known TAI, not the UE's registration area. The
  Registration Accept carries no TAI list that it could page in.
  - Every connected gNB is sent the PAGING. The AMF does not keep each gNB's Supported TA List; a
    gNB pages only cells in the listed TAs (TS 38.413 8.5.1.2).
  - Only the NR branch of User Location Information gives a TAI.
- **One attempt.** There is no paging retransmission, paging strategy, Paging Priority, Paging
  DRX, Paging Policy Indicator or ARP comparison. Every request has the same priority. There is
  also no 409 TEMPORARY_REJECT_REGISTRATION_ONGOING or _HANDOVER_ONGOING, and no Paging
  Restriction.
- **Only the 3GPP PDU-session path.** The following are not paged and keep their earlier
  behaviour:
  - SMS-class N1 messages (ADR-0486);
  - N2-only and non-PDU_RES_SETUP_REQ transfers;
  - Namf_MT_EnableUEReachability;
  - non-3GPP access, NAS Notification (Case B), MICO and eDRX.
- **Service Accept on DL NAS TRANSPORT.** As before ADR-0656, the Service Accept goes out in a DL
  NAS TRANSPORT, not in an INITIAL CONTEXT SETUP REQUEST carrying the PDU session list. The stored
  transfer follows in its own NGAP message.
- **Delivery after a paged Service Request.** If it fails, it is logged; no failure notification is
  sent.
- **In memory.** Paging state lives in memory, so an AMF restart drops it.

**Rejected alternatives.**

- *Keep answering 404 for a CM-IDLE UE.* TS 29.518 Case A c) requires 202 and paging. The 404 was
  the disclosed gap this ADR closes.
- *Answer 200 and deliver silently on the next Service Request.* That is Case A b), asynchronous
  type communication, with cause WAITING_FOR_ASYNCHRONOUS_TRANSFER. The SMF did not ask for it,
  and the UE would never be paged.
- *Track every gNB's Supported TA List and page only matching gNBs.* That is better targeting. It
  needs the NG Setup decode to keep the list per association, and the RAN filters by TAI anyway.
  It is left for a follow-up.
- *Synchronous paging inside the HTTP handler* (block until the Service Request or T3513). That
  would hold an SBI worker for seconds per idle UE. TS 29.518 makes the transfer asynchronous: 202
  now, a failure notification later.
- *Hand-patching the generated `Paging.h`/`Paging.c`.* Generated code is never edited. The ASN.1
  module is the source, as for every earlier patched message.
