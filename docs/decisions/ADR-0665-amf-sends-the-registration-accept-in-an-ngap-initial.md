## ADR-0665: AMF sends the Registration Accept in an NGAP Initial Context Setup Request with KgNB, so the gNB holds the UE context a PDU session's user plane needs

**Date:** 2026-12-04. **Status:** Proposed.

**Context.** The UERANSIM E2E pilot on mastermind-007 (2026-12-04, build caf973d4) registered one
UE and established its PDU session, but no user-plane traffic could flow. The gNB logged
`[gtp] PDU session resource could not be created, UE context with ID[1] not found`.

The AMF had never sent INITIAL CONTEXT SETUP REQUEST. It sent the Registration Accept in a
DOWNLINK NAS TRANSPORT. UERANSIM's gNB creates its GTP UE context only on Initial Context Setup
(or UE Context Modification), so the later PDU Session Resource Setup found no context.

The procedure is a standard one:
- TS 23.502 V19.9.0 4.2.2.2.2 step 21: the Registration Accept goes to the NG-RAN in the N2 message
  that establishes the UE context.
- TS 38.413 V19.4.0 8.3.1 is that procedure, with the NAS-PDU passed transparently to the UE
  (8.3.1.2).

The user approved the procedure list on 2026-12-04.

**Decision.** At the end of an initial registration the AMF sends INITIAL CONTEXT SETUP REQUEST
(procedure code 14) carrying the Registration Accept. The codec is in
`nfs/amf/src/initial_context_setup.{hpp,cpp}`.

1. **Request IEs** (`InitialContextSetupRequestIEs`, `specs/NGAP/ngap-17.9.asn`):
   - **AMF and RAN UE NGAP IDs.**
   - **GUAMI:** PLMN 999/70, and the configured `amf_region_id`, `amf_set_id` and `amf_pointer`.
     These are the same values as the 5G-GUTI in the Registration Accept.
   - **Allowed NSSAI:** this AMF's one S-NSSAI.
   - **UE Security Capabilities:** see item 3.
   - **Security Key:** KgNB, see item 2.
   - **NAS-PDU:** the Registration Accept.

   UE-AMBR is conditional on a PDU Session Resource Setup List (9.2.2.1
   "C-ifPDUsessionResourceSetup"). No list is sent, so neither is the UE-AMBR. PDU sessions keep
   using PDU Session Resource Setup (8.2.1).
2. **KgNB.** Derived per TS 33.501 V19.7.0 Annex A.9 (`aka_crypto::derive_kgnb`, access type 3GPP)
   from the fresh KAMF. The uplink NAS COUNT is that of the most recent NAS Security Mode
   Complete, per 6.8.1.2.2 and 6.8.1.3: "the value of the uplink NAS COUNT corresponding to the
   most recent NAS Security Mode Complete shall be used as freshness parameter". That COUNT is 0,
   the value the AMF verifies the Security Mode Complete against.
3. **UE Security Capabilities.** Mapped from the TS 24.501 9.11.3.54 octets to the TS 38.413
   9.3.1.86 bitmaps.
   - Each NGAP octet is the NAS octet shifted left by one bit. NGAP's first bit is algorithm 1, and
     its fourth to seventh bits "are mapped from bit 4 to bit 1" of the NAS octet. Algorithm 0 (NAS
     bit 8) has no NGAP position.
   - E-UTRA comes from NAS octets 5-6 when the UE sent them, and is all zero otherwise.
4. **Outcomes.**
   - INITIAL CONTEXT SETUP RESPONSE is logged.
   - INITIAL CONTEXT SETUP FAILURE is logged with its cause. The UE stays registered.
   - Both are counted in `amf_ngap_initial_context_setup_total{result="response"|"failure"}`.
5. **Fallback.** Two cases make the AMF send the Accept in DOWNLINK NAS TRANSPORT as before, with
   an error log: a UE security capability shorter than its two mandatory octets, or a PER encoding
   failure.
6. **Handover fix.** HandoverRequest (`ngap_handover.cpp`) built its UE Security Capabilities by
   copying the NAS bytes:
   - a 2-octet NAS value claimed one algorithm too many;
   - E-UTRA was copied from NR;
   - the IE was left out altogether for a UE whose NAS value is 2 octets, which UERANSIM and the
     test UE send, although it is mandatory there.

   HandoverRequest now uses the same mapping.

The three InitialContextSetup messages get the `ConcreteProtocolIE-Container` patch of ADR-0031,
as every NGAP message this build handles has. Their wire encoding does not change (X.691 10.9).

Disclosed simplifications and non-conformance:

- **Initial registration only.** A Service Request from CM-IDLE (TS 23.502 4.2.3.2) still gets no
  Initial Context Setup. The KgNB for that case would come from the Service Request's uplink NAS
  COUNT (TS 33.501 6.8.1.2.2). A UE that went idle has no gNB UE context after its Service Request
  until that is built.
- **Optional IEs.** None but the NAS-PDU is sent: no PDU Session Resource Setup List, UE-AMBR,
  Mobility Restriction List, UE Radio Capability, Index to RFSP, Masked IMEISV or Trace Activation.
- **The handover key chain is not aligned** with the AS context this ADR now establishes:
  - HandoverRequest still derives KgNB from the stored uplink COUNT (1 after registration, not 0);
  - it sends NH with NCC 0, while after an initial setup the first NH belongs to NCC 1 (TS 33.501
    6.9.2.1.1).

  UERANSIM implements no handover, so no lab run reaches this. It is left as a follow-up item.
- **NG Setup's ServedGUAMIList** advertises an all-zero AMF Identifier, while this GUAMI uses the
  configured values. They agree with the shipped config (all 0) and differ if an operator changes
  it. This inconsistency existed before this ADR.
- **The counter is a project metric,** not a TS 28.552 measurement.

**Rejected alternatives.**

- *Send InitialContextSetup only when a PDU session is pending.* UERANSIM, like a real gNB, needs
  the UE context (and AS security) before any PDU Session Resource Setup. TS 23.502 sends it with
  the Registration Accept.
- *Carry the PDU session in the Initial Context Setup.* The session is requested after
  registration; at Accept time there is none.
- *Use the stored next uplink COUNT (1) for KgNB.* TS 33.501 6.8.1.2.2 names the Security Mode
  Complete's COUNT, and the UE derives with that.

**Verified** (2026-12-04, this branch):

- **Codec unit tests, built standalone and passing locally:** `AmfInitialContextSetup.*` in
  `tests/integration/test_amf_initial_context_setup.cpp`, 3 tests. The build used NGAP sources
  generated from this branch's `ngap-17.9.asn` by the pinned mouse07410 asn1c. The tests cover:
  - the capability mapping, which fails with a byte copy;
  - the request against the test gNB's independent parser;
  - the RESPONSE and FAILURE decode.
- **Independent decoder (pycrate `pycrate_asn1dir.NGAP`, the decoder ADR-0659 used):**
  - our request decodes with every IE value as intended (GUAMI region 202, set 1023, pointer 33;
    NR algorithm bitmaps 0xC000; the 256-bit key; the NAS-PDU), and re-encodes byte-identical;
  - pycrate's RESPONSE, and its FAILURE with `radio-connection-with-ue-lost`, decode in our
    decoder (cause value 21, its position in the ASN.1 enumeration).
- **`AmfInitialContextSetup.RegistrationAcceptComesInInitialContextSetupWithTheUesKgnb`** in
  `tests/integration/test_amf_deregistration.cpp` registers a UE through the real AMF, AUSF, UDM
  and UDR. It checks:
  - the Security Key against the KgNB the test UE derives from its own KAMF;
  - the bitmaps, GUAMI and slice;
  - that a PDU session still follows the gNB's RESPONSE.

  It compiles syntax-only; CI is its first run. The other registration tests read the Accept
  through `NgapTestGnb::extract_downlink_nas`, which now also takes it from an Initial Context
  Setup.
- The changed AMF sources compile syntax-only against the regenerated headers.
- Re-running the mastermind-007 UERANSIM pilot with a ping through `uesimtun0` is the real check
  that the gNB now creates its tunnel. It has not been run yet.
