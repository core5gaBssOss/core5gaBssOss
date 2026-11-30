## ADR-0648: Architecture diagram refresh: NWDAF MTLF, PCF V2X and BSS provisioning solid; wired reference points without a clear route listed in a note

**Date:** 2026-11-30. **Status:** Proposed.

**Context.** The user asked on 2026-11-30 for every doc and the architecture documentation,
"especially the diagram in README", to be brought up to the repository's current state. The
diagram (`docs/diagrams/architecture.json`, ADR-0361) was last regenerated at ADR-0553 (#82).
`tools/diagrams/check_readme_sync.py` passed, but that check only compares the SVGs with the JSON and the
tile `source` paths with the tree. It cannot see a tile that should have turned solid, or a
reference point that was wired after the JSON was written. An audit of `main` (344dea81) against
the code found:

- **Tiles out of date.**
  - *NWDAF · MTLF* was dashed, but `nfs/nwdaf/src/mtlf.cpp` serves Nnwdaf_MLModelProvision,
    MLModelTraining and MLModelMonitor (ADR-0369). It is one binary with `role = anlf | mtlf |
    both`, deployed through its own compose service and Helm chart (`nwdaf-mtlf`). The AnLF
    consumes it over SBI (`ml_consumer.cpp`).
  - *PCF V2X* was dashed, but V2X/A2X UE policy provisioning has merged (ADR-0551, ADR-0555,
    ADR-0563, tests in `test_pcf_v2x_provisioning.cpp`). The README area row said
    "🚧 In progress (PCF V2X, PR #80)", a PR number that now belongs to another PR.
  - *bss/provisioning* (TMF640 order-to-activation saga, ADR-0382) had no tile.
  - *LI* still said "UPF capture pending". `nfs/upf/src/li_poi.cpp` exists, and 8 NFs link the
    LI POI library. LI is still partial and a deployment blocker (README Security section).
- **Reference points wired but not drawn.** The code makes these outbound SBI calls:
  - N20 AMF→SMSF (Nsmsf_SMService), and SMSF→AMF (Namf_MT, Namf_Communication).
  - N84 TSCTSF→PCF, N85 NEF→TSCTSF and N87 TSCTSF→UDM.
  - Nbsf_Management, from the PCF and from the TSCTSF to the BSF.
  - Naanf_AKMA, from the AUSF and from the NEF to the AAnF.
  - Nudm_SDM and Nudm_EE, from the AAnF to the UDM.
  - Nsmf_EventExposure, NWDAF→SMF.
  - Ndccf_DataManagement, NWDAF→DCCF.
  - Nadrf_*, MTLF→ADRF.
  - The DCCF's own collection: Namf_EventExposure, Nnsacf_SliceEventExposure and
    Nnwdaf_EventsSubscription.

  The numbered ones (N20, N84, N85, N87) are taken from the local TS 23.501 V19.8.0 clause 4.2.7
  list. TS 23.501 numbers no reference point for the others, so they are named by service only.
- **Status text out of date.** README rows 0 and 3, COMPONENT_STATUS (AMF, SMF, PCF, NSSF) and
  TRACEABILITY (ADR-0642, ADR-0643) still called merged work "open PR". The merged work is #70-#83,
  #91, #92, #93 and #95.

**Decision:**

- MTLF, PCF V2X and Provisioning become solid tiles with a `source` that CI resolves. The NWDAF
  tile becomes "NWDAF · AnLF" and carries the AnLF's five services: AnalyticsInfo,
  EventsSubscription, DataManagement, VFLTraining and VFLInference. LI shows what is built and
  keeps its "deployment blocker" note.
- Four new edges are drawn: N20 AMF→SMSF, N84 TSCTSF→PCF, AnLF→MTLF and MTLF→ADRF.
- A wired call that has no clean route in the fixed layout is **listed in a note** in the SBI area,
  "Also wired in code, not drawn". It carries the same naming as an edge label (reference point if
  TS 23.501 numbers one, service otherwise). This extends the datastore rule of
  `docs/ARCHITECTURE.md` ("tiles list their clients instead of receiving a line from each"). With
  it, every wired call is either drawn or listed, and a reader can tell the two apart.
- The README "R19 at a glance" table is regenerated: 49 built tiles, 44 in pipeline, from 46 and 46.
  The V2X status override in `tools/diagrams/gen_readme_areas.py` now names the merged ADRs and the
  deferred P6b and P7 branches (ADR-0563).
- Status text is updated in place, with a dated sentence and nothing removed (README append-only,
  ADR-0511).

**Verification.** `python3 tools/diagrams/check_readme_sync.py` reports "49 built tiles resolve to
sources, 44 planned". `gen_readme_areas.py --check` passes. The new and changed areas were rendered
with headless Chrome at 2x and read back for overlaps. The outbound calls listed above were found by
`grep` of the URI roots each NF builds (for example `nfs/pcf/src/main.cpp:857`,
`nfs/tsctsf/src/main.cpp:459`, `nfs/nwdaf/src/ml_consumer.cpp:52`). They were not exercised by a
test in this PR.

**Rejected alternatives.**

- *Draw every wired call.* The control-plane area is a fixed grid already carrying 20 edges. BSF and
  AAnF sit in the SBI column on the far right, so their lines would cross most of the control plane
  and make the drawn reference points unreadable.
- *Re-lay out the whole grid.* That would be a large visual change with no new information, in a
  PR the user asked to be a status refresh.
- *Leave the dashed MTLF tile and fold MTLF into the NWDAF tile.* The two roles are deployed as
  separate services, and the AnLF↔MTLF interface is a real SBI call that deserves its own edge.

**Disclosed.**

- The hero image (`docs/assets/hero-diagram.svg`) was checked, not redrawn. Its numbers still hold:
  29 NFs under `nfs/` excluding `hello-nf`, and 472 REL-19 YAML files.
- Not drawn and not listed: calls to the NRF (covered by the existing "every NF" note), and SBI
  callbacks and notifications (consumer to producer only).
- Update 2026-11-30: the UPF PRs #98-#101 merged before this PR, so the UPF tile now reads "XDP +
  userspace GTP-U · UL and DL" (ADR-0645, ADR-0647). The lab N6 route and NAT (ADR-0650) are not
  drawn, because they are deployment, not the NF.
