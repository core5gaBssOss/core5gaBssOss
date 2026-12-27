## ADR-0795: Network slice management (TS 28.531, TS 28.541, TS 28.532) as its own pipeline track

**Date:** 2026-12-13. **Status:** built for the 5G core and the customer's order (ADR-0935, ADR-0936, 2026-12-27); radio and transport open. Until then: in progress, scope recorded.

**Context.** The maintainer asked (2026-12-13) where network slice management (the NSMF/NSSMF
functions) is tracked. It was only inside ADR-0547 (OAM TS 28.xxx and media TS 26.xxx), scheduled
last, and not visible as its own row in the README status table. Related slice functions are
tracked elsewhere: the NSACF is built (ADR-0276, ADR-0277), the NSSF is built, the NSSAAF is in
ADR-0546, and NSCE (TS 29.435, an SA6 application enabler, not slice management) is in ADR-0544.

What the R19 texts say (read from `specs/3gpp/` and `specs/5G_APIs-REL-19/`):
- TS 28.531 V19.2.0 names the roles by management service: the network slice provisioning
  management service producer and consumer (NSMS_P, NSMS_C), and the network slice subnet
  provisioning management service producer, given there "e.g., NSSMF". The R19 text uses the
  service-producer names; "NSMF" is not used in it. This project names the rows by the R19 roles
  and keeps NSMF/NSSMF only as the common names.
- TS 28.531 clause 5.1 use cases: network slice instance (NSI) and subnet instance (NSSI)
  allocation, deallocation, activation, deactivation and modification, obtaining NSSI information,
  feasibility check, and configuration of a 3GPP NF instance.
- Stage-3 YAML in hand: `TS28531_NSProvMnS.yaml` (v18.6.0: POST /ServiceProfiles, DELETE
  /ServiceProfiles/{ServiceProfileId}), `TS28531_NSSProvMnS.yaml` (v18.6.0: POST /SliceProfiles,
  DELETE /SliceProfiles/{SliceProfileId}), `TS28532_ProvMnS.yaml` (v19.2.0: generic
  PUT/GET/PATCH/DELETE on `/{className}={id}` and POST), and `TS28541_SliceNrm.yaml` (v19.4.0, the
  NetworkSlice / NetworkSliceSubnet / ServiceProfile / SliceProfile model) with
  `TS28541_5GcNrm.yaml`. The two TS 28.531 files carry version 18.6.0 on the REL-19 branch; that
  is the version in force, recorded rather than relabelled.
- TS 28.541 V19.8.0 is the slice NRM stage 2/3 text.

**Decision:**
- Slice management is its own pipeline track, split out of ADR-0547's OAM track, with its own
  README status row and component-status row (🕒 Already in Pipeline). ADR-0547 keeps the rest of
  OAM and media.
- Planned order (each step gets its procedure list approved before code, one subsystem per PR):
  1. NSSMS_P (NSSMF role) for the 5GC subnet: `TS28531_NSSProvMnS` SliceProfile create/delete,
     storing a NetworkSliceSubnet with its SliceProfile (TS 28.541 SliceNrm), and applying the
     S-NSSAI to this core's NSSF, NRF and NSACF configuration through their existing interfaces.
  2. NSMS_P (NSMF role): `TS28531_NSProvMnS` ServiceProfile create/delete, deriving the
     SliceProfile for the 5GC subnet and calling step 1 as NSSMS_C.
  3. TS 28.532 generic provisioning (read/modify of the NetworkSlice and NetworkSliceSubnet MOIs)
     and the notifications TS 28.531 uses (notifyMOICreation and related).
  4. Feasibility check, activation/deactivation and modification use cases.
- Order relative to other tracks: after the wave-1 tracks now in work (CAPIF, HSS, UAS, Ambient
  IoT). The maintainer may move it earlier.

**Disclosed now.** Nothing in this track is implemented. The RAN and transport subnets have no
management target in this project (the RAN is a simulator), so a real end-to-end slice can only
cover the 5GC subnet; that limit will be stated in step 1. The stage-2 specs are fetched with
`tools/specs/fetch_3gpp_specs.py` (TS 28.531 j20, TS 28.541 j80 now in `specs/3gpp/MANIFEST.tsv`).

**Rejected alternatives.**
- *Leave it inside ADR-0547.* Rejected: the maintainer asked for it to be visible, and slice
  management changes core configuration (NSSF/NRF/NSACF), unlike most of the OAM track.
- *Call the new components NSMF/NSSMF in code.* Rejected: the R19 text names service producers;
  NSSMF appears only as an example. The common names stay in the README for readability.
- *Hand-writing DTOs or paths ahead of the YAML.* Rejected: CLAUDE.md source-of-truth rule.

**Update 2026-12-27.** Steps 1, 3 and 4 are built for the slice subnets of the 5G core (ADR-0935): `nfs/nssms`. Step 2 is built too, with the customer's order as a TMF640 service (ADR-0936): `nfs/nsms`. Open: the radio and the transport network.
