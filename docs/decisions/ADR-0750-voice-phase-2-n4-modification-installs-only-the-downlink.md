## ADR-0750: Voice phase 2 N4 modification installs only the downlink SDF PDR; uplink voice stays on the default uplink PDR until Traffic Endpoints

**Date:** 2026-12-06. **Status:** Accepted (user-directed, 2026-12-06: "Downlink PDR now, TE later").

**Context.** The first end-to-end run of ADR-0745 phase 2 (mastermindAI, voice train core, patched
UERANSIM per ADR-0747, AMF per ADR-0749) carried the PDU SESSION MODIFICATION COMMAND to the UE and
its COMPLETE back to the SMF. But the SMF answered the PDU Session Resource Modify Response
(UpdateSMContext PDU_RES_MOD_RSP) with 500, so the voice QoS flow was never installed on the UPF.
The UPF log named the reason: "uplink SDF PDR 11 not installed: only an F-TEID CH request with the
session PDR's CHOOSE ID is supported (TS 29.244 8.2.3)".

ADR-0745 recorded two rules that contradict each other:
- The UPF part: "an uplink SDF PDR in a Session Modification is not supported ... rejected".
- The phase 2 SMF part: "Uplink PDR. It carries the session's own N3 F-TEID (`ulTeid`/`ulIpv4`),
  not CHOOSE".

TS 29.244 V19.6.0 sides with the UPF:
- 5.5.1: "F-TEID shall be only allocated by the UP function"; the UP function "shall reject a
  request to establish a new PDR with an F-TEID allocation in the CP function option, with the
  cause 'Invalid F-TEID allocation option'".
- 5.5.3: the same F-TEID for several PDRs comes from one CHOOSE ID "within one single PFCP Session
  Establishment Request or PFCP Session Modification Request", or from a Traffic Endpoint (PDI
  optimization).

The phase 2 SMF had only been syntax-compiled, never run against the UPF (ADR-0745's own
disclosure).

**Decision:**
- `smf::modification::n4_modification_ies` builds, per accepted flow:
  - the downlink Create PDR only (Source Interface Core, UE address as destination, SDF Filters,
    onto the downlink FAR, the flow's QER, and its URR when the rating group holds a grant);
  - the Create QER;
  - the Create URR (same grant rule as before).
- No uplink SDF PDR and no F-TEID in the modification. Its `ul_teid`/`ul_ipv4` parameters are
  removed, and so is the SMF's "no N3 uplink F-TEID on record" check.
- The SMF now logs the reason when the new flows are not installed, before its 500.

Disclosed (user-accepted, not conformant to the full charging intent):
- Uplink packets of a call added mid-session stay on the session's default uplink PDR. Their octets
  are charged on the session's rating group (RG 1 on the internet session; the IMS session's
  default), not on the voice rating group (RG 2). Downlink voice octets are charged on RG 2.
- The UPF applies no voice QER (GBR/MBR) to uplink packets of such a call.
- Flows installed at establishment (ADR-0745 phase 1, CHOOSE ID shared with the default PDR) are
  unchanged: they keep their uplink SDF PDR.
- Follow-up after v0.3.0: Traffic Endpoints (TS 29.244 5.5.3, PDI optimization). The SMF creates
  one at establishment, every uplink PDR references its Traffic Endpoint ID, and pfcp-core and the
  UPF learn Create/Created Traffic Endpoint. Then a modification can add an uplink SDF PDR on the
  session's F-TEID.

Verified:
- `PduSessionModification.N4IesAddOnlyTheDownlinkSdfPdrAndAUrrOnlyForAGrantedRatingGroup`, which
  replaces `N4IesUseTheSessionsF_TeidAndAddAUrrOnlyForAGrantedRatingGroup`. It fails on the old
  code, which built two Create PDRs, one with an F-TEID.
- conformance_tests `PduSessionModification.*:SmfPccFlows.*:PcfMediaPolicy.*:NasCodec.*`: 40/40
  passed (a targeted filter, not a full ctest).
- End to end on mastermindAI, 2026-12-06 10:43:55, voice train core + ADR-0749 AMF + this SMF + patched
  UERANSIM, AF AUDIO session on the IMS session (10.46.0.1):
  - the AMF forwarded PDU_RES_MOD_RSP to the SMF with 204;
  - the SMF logged "1 new SDF QoS flow(s) installed on the UPF";
  - the UPF logged "SDF PDR 21 (downlink, precedence 20, 1 filter(s), URR -, QER 11) on TEID 0x2";
  - the SMF logged "PDU SESSION MODIFICATION COMPLETE".
- Not covered by that run: no CHF ran, so the rating group had no grant and no URR was created (the
  designed rule). Charging of the voice flow is left to the TESTMASTER qualification run.

**Rejected alternatives.**
- Keep the uplink PDR with the session's explicit F-TEID and make the UPF accept it: TS 29.244 5.5.1
  requires the UPF to reject the CP allocation option.
- Uplink SDF PDR with a new CHOOSE request: the UPF would allocate a second F-TEID, but the gNB keeps
  one NG-U tunnel per PDU session, so uplink voice would never arrive on it.
- Traffic Endpoints now: the spec-complete fix, but it spans pfcp-core, the UPF and the SMF
  establishment. The user chose to do it after v0.3.0.

**Update 2026-12-25 (ADR-0890).** Closed: an added flow has both directions, with a Traffic Endpoint, at a UPF that supports
it (PDIU).
