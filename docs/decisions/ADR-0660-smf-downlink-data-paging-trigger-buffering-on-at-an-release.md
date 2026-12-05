## ADR-0660: SMF downlink data paging trigger: buffering on at AN release, Downlink Data Report to N1N2MessageTransfer, re-activation on Service Request

**Date:** 2026-12-03. **Status:** Proposed.

**Context.** ADR-0656 built the AMF part of the network triggered service request (TS 23.502
V19.9.0 4.2.3.3): an N1N2MessageTransfer for a CM-IDLE UE is answered 202 ATTEMPTING_TO_REACH_UE,
the AMF pages, and T3513 expiry sends N1N2MsgTxfrFailureNotification UE_NOT_RESPONDING. Nothing
called it for downlink data: the SMF never asked the UPF to buffer, never handled a Downlink Data
Report, and did not handle `upCnxState` in UpdateSMContext at all.

Two gaps outside the SMF were found while preparing this and decide its scope (user decision,
2026-12-03: build the SMF side now, the other two as their own PRs):

- The UPF's userspace downlink (ADR-0645, `nfs/upf/src/downlink.hpp`) forwards N6 packets to the
  gNB's tunnel but does not buffer ("no buffering (a session without a downlink target drops)") and
  sends no Downlink Data Report. Its Session Modification handler accepts an Update FAR without
  acting on it. (Correction, same day: the scope question to the user first said the UPF had no
  downlink datapath at all; that came from a stale checkout and was wrong. The missing UPF piece
  is buffering and the report, not the downlink path.)
- The AMF's AN release (TS 23.502 4.2.6) does not send Nsmf_PDUSession_UpdateSMContext with
  `upCnxState` DEACTIVATED, and its Service Request does not send ACTIVATING.

**Decision:** The SMF implements its steps of three call flows. Logic that can be tested alone is
in `nfs/smf/src/dl_data_paging.{hpp,cpp}`; the routes and the PFCP handler are in `main.cpp`.

1. AN release, 4.2.6 steps 5-7. UpdateSMContext with `upCnxState` DEACTIVATED: N4 Session
   Modification Request with Update FAR (TS 29.244 V19.6.0 Table 7.5.4.3-1) for the downlink FAR
   (FAR ID 2), Apply Action BUFF + NOCP (8.2.26: "The NOCP flag ... may only be set if the BUFF
   flag is set"). Answer 200 with SmContextUpdatedData `upCnxState` DEACTIVATED. If the UPF does
   not accept, 500 SYSTEM_FAILURE (fail closed).
2. Downlink data, 4.2.3.3 steps 2a-3a. A PFCP Session Report Request whose Report Type has DLDR
   (8.2.21, bit 1) and whose Downlink Data Report (type 83, Table 7.5.8.2-1) carries a PDR ID is
   acknowledged (step 2b, Session Report Response, as before). Then, on a thread of its own (the
   receive-thread deadlock rule of ADR-0050 Stage 5), the SMF finds the SM context by the header
   SEID. It calls Namf_Communication_N1N2MessageTransfer only if the user plane is DEACTIVATED, no
   transfer is pending and the UE was not reported unreachable (step 3a's "The SMF does not contact
   the AMF: if the SMF had previously been notified that the UE is unreachable"). The request
   carries `pduSessionId`, `n2InfoContainer` (SM, `smInfo` with the PDU Session ID, the S-NSSAI
   stored at establishment and N2InfoContent PDU_RES_SETUP_REQ) with the PDU Session Resource
   Setup Request Transfer (TS 38.413 9.3.4.1, the same builder as establishment and handover), no
   N1 SM container, and `n1n2FailureTxfNotifURI`.
3. The AMF's answer, step 3b (TS 29.518 V19.8.0 5.2.2.3.1 and Table 6.1.7.3-1):
   - 200 N1_N2_TRANSFER_INITIATED or 202 ATTEMPTING_TO_REACH_UE: the transfer stays pending, and
     further reports send nothing.
   - 504 UE_NOT_REACHABLE / UE_NOT_RESPONDING, or 403 UE_IN_NON_ALLOWED_AREA: step 3c, "stop
     buffering DL data and discard the buffered data": Update FAR with Apply Action DROP. The UE is
     marked unreachable for downlink data.
   - 409 HIGHER_PRIORITY_REQUEST_ONGOING / TEMPORARY_REJECT_*, and anything else: buffering stays
     on, nothing is pending, and the next Downlink Data Report tries again.
4. N1N2TransferFailure notification (TS29518 callback `onN1N2TransferFailure`, POST to
   `{n1n2FailureTxfNotifURI}`, body N1N2MsgTxfrFailureNotification): the same step 3c, then 204.
   The URI is `{apiRoot}/nsmf-pdusession/v1/sm-contexts/{smContextRef}/n1n2-failure`. The consumer
   chooses this URI; it is not an Nsmf_PDUSession resource. Like pcf-notify, it carries no bearer
   check (TS 33.501 13.4.1.0 exempts notifications).
5. Service Request, 4.2.3.2. UpdateSMContext with `upCnxState` ACTIVATING: 200 multipart with
   `upCnxState` ACTIVATING, `n2SmInfoType` PDU_RES_SETUP_REQ and the transfer. The gNB's
   PDU_RES_SETUP_RSP then goes through the existing path (ADR-0643) that installs the downlink FAR
   with forwarding to the gNB's tunnel, and the context is marked ACTIVATED. ACTIVATING also clears
   the unreachable mark.

The PFCP pieces go in `libs/pfcp-core`: IeType DownlinkDataReport = 83; Apply Action BUFF+NOCP
(0x0C) and DROP (0x01); Report Type DLDR encode/decode; and the Downlink Data Report's PDR IDs.
A new `cp_seid -> smContextRef` map covers every N4 session. The old charged-only
`cp_seid_sessions` was not enough, because an uncharged session can also receive downlink data.
The map entry is removed at release.

Disclosed simplifications, stubs and non-conformance:

- **Not reachable end to end yet.** No UPF in this build sends a Downlink Data Report, and the AMF
  sends neither DEACTIVATED nor ACTIVATING. The flow is exercised only by the test below, with a
  scripted UPF and an AMF stand-in. Its two prerequisites (UPF buffering with the Downlink Data
  Report, and the AMF's AN release / Service Request calls) are follow-up PRs.
- Buffering is in the UPF only (TS 23.501 5.8.3.2). No SMF buffering, no Extended Buffering, no
  BAR (so no DL Buffering Duration or Suggested Packet Count), and no Paging Policy
  Differentiation (no DSCP, no Paging Policy Indicator). No ARP-based re-invocation for a
  higher-priority flow.
- The "temporarily rejected" guard timer of step 3b is not run. A temporary reject leaves
  buffering on and waits for the next report. The UE reachability event subscription that step 3c
  ends with is not made.
- On reactivation the downlink FAR is re-sent as Create PDR 2 / Create FAR 2, the disclosed
  behaviour of `install_downlink_far` (ADR-0642), and not as an Update FAR with FORW.
- The 200 body for DEACTIVATED carries only `upCnxState`. TS 29.502's text is not in `specs/` (only
  its YAML), so the exact response content of its deactivation clause was not checked.
- Read and write of the session flags across the PFCP thread and the HTTP/2 thread are separate
  SmContextStore operations, not one transaction. Two reports arriving together for one session
  could both send a transfer. This build has one downlink PDR per session.

**Rejected alternatives.**

- *Build UPF buffering first.* The user chose the SMF side now, with the UPF and AMF prerequisites
  as their own PRs.
- *Make the UPF acknowledge Update FAR explicitly in this PR.* That is a UPF change, and acting on BUFF
  is the UPF buffering work. It belongs to that PR.
- *Reuse `cp_seid_sessions` to find the session.* It only holds sessions with a granted quota.
- *Put the Apply Action and Report Type bits in the SMF.* They are PFCP encoding, already
  partly in `libs/pfcp-core` (FORW, USAR). `libs/pfcp-core` has no area label, so the PR stays in
  one area.

**Verified** (2026-12-03, this branch):

- `SmfDlDataPaging.*` in `tests/conformance/test_smf_dl_data_paging.cpp`, 6 tests, passed locally
  (built standalone against `libs/pfcp-core`). They cover the Apply Action bits, the Update FAR
  IEs, the Downlink Data Report decoding, the step 3a decision, the AMF answer classification and
  the SEID map.
- `SmfDlDataPaging.AnReleaseBuffersAndADownlinkDataReportPagesTheUe` in
  `tests/integration/test_smf_dl_data_paging.cpp` runs the real NRF, SMF and PCF with a scripted
  UPF and an AMF stand-in. It walks DEACTIVATED, report, transfer, second report, failure
  notification and ACTIVATING. It compiles (syntax-only, locally) but was not run locally (no
  full build here). CI is its first run.
  Its first CI run (2026-12-04, run 47255746972) failed, and found two defects:
  - the SMF answered the failure notification 401, because the route was registered without
    `RouteAuth::None`. It now carries it, as pcf-notify does (TS 33.501 13.4.1.0). This was a real
    SMF bug: an AMF sends that notification without a token;
  - the scripted UPF's thread blocked forever in Asio's synchronous `receive_from`, which
    ignores `SO_RCVTIMEO` (it polls with no timeout on a would-block). The test then timed out in
    teardown. The destructor now wakes it with a datagram to its own port.
  The second CI run is the test's first pass or fail with both fixes.
- The changed SMF and pfcp-core sources compile syntax-only against the local build's generated
  headers. The full ctest suite was not run locally.
